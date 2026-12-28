// What the engine needs from Android itself: a window to draw into, the fast audio path, performance hints.

#include "jni/platform.h"

#include <aaudio/AAudio.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/performance_hint.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "core/base/clock.h"
#include "core/base/log.h"
#include "core/base/worker.h"

namespace lp::platform {
namespace {

// ---------------------------------------------------------------------------------------------------------
// Window

class AndroidWindow final : public PresentationWindow {
public:
    explicit AndroidWindow(ANativeWindow* window) : window_(window) {}
    ~AndroidWindow() override { ANativeWindow_release(window_); }
    AndroidWindow(const AndroidWindow&) = delete;
    AndroidWindow& operator=(const AndroidWindow&) = delete;

    VkSurfaceKHR createSurface(const Gpu& gpu) override {
        VkAndroidSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        info.window = window_;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        vkCheck(gpu.vk.CreateAndroidSurfaceKHR(gpu.instance, &info, nullptr, &surface), "vkCreateAndroidSurfaceKHR");
        return surface;
    }

    bool ignoresReportedSizeLimit() const override { return true; }

    void setFrameRate(float hz) override {
        // Lets a display that can choose its refresh rate pick a multiple of the video's.
        ANativeWindow_setFrameRate(window_, hz, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
    }

private:
    ANativeWindow* const window_;
};

// ---------------------------------------------------------------------------------------------------------
// Audio

/// Plays through AAudio, exclusively and memory-mapped where the device allows it.
class AAudioSink final : public AudioSink {
public:
    AAudioSink(std::function<void(float*, int)> render, int sampleRate) : render_(std::move(render)), sampleRate_(sampleRate) {
        {
            std::lock_guard lock(registry().mutex);
            registry().sinks.emplace(id_, this);
        }
        worker_.start("lp-aaudio", ThreadRole::Normal, [this] { run(); });
    }

    ~AAudioSink() override {
        {
            std::lock_guard lock(registry().mutex);
            registry().sinks.erase(id_);
        }
        worker_.requestStop();
        {
            std::lock_guard lock(lossMutex_);
        }
        wake_.notify_all();
        worker_.stop();
    }

    Stats stats() override {
        Stats s;
        std::lock_guard lock(streamMutex_);
        if (!stream_) return s;
        s.running = true;
        s.underruns = AAudioStream_getXRunCount(stream_);
        const bool exclusive = AAudioStream_getSharingMode(stream_) == AAUDIO_SHARING_MODE_EXCLUSIVE;
        const bool fast = AAudioStream_getPerformanceMode(stream_) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
        s.path = std::string("AAudio, ") + (exclusive ? "exclusive" : "shared") + (fast ? ", low latency" : "");
        int64_t frame = 0, time = 0;
        if (AAudioStream_getTimestamp(stream_, CLOCK_MONOTONIC, &frame, &time) == AAUDIO_OK) {
            // Frame `frame` was heard at `time`. The one written last will be heard this much after that.
            const int64_t written = AAudioStream_getFramesWritten(stream_);
            const double ahead = static_cast<double>(written - frame) * 1000.0 / AAudioStream_getSampleRate(stream_);
            s.latencyMs = std::max(0.0, ahead - nsToMs(nowNs() - time));
        }
        return s;
    }

private:
    /// AAudio may report a lost stream from a thread of its own while that stream is being closed, and closing
    /// does not wait for it. So it is not given an address but a number, which it can only look up here.
    struct Registry {
        std::mutex mutex;  // Held while a sink is told, so that it cannot be destroyed meanwhile.
        std::unordered_map<std::uintptr_t, AAudioSink*> sinks;
        std::uintptr_t last = 0;
    };
    static Registry& registry() {
        static auto* instance = new Registry;  // Never destroyed, for the same reason.
        return *instance;
    }
    static std::uintptr_t newId() {
        std::lock_guard lock(registry().mutex);
        return ++registry().last;
    }

    static aaudio_data_callback_result_t onData(AAudioStream* stream, void* self, void* data, int32_t frames) {
        auto& sink = *static_cast<AAudioSink*>(self);
        sink.render_(static_cast<float*>(data), frames);
        // Start with the smallest buffer and grow it only if this device turns out to need more.
        const int32_t underruns = AAudioStream_getXRunCount(stream);
        if (underruns > sink.knownUnderruns_) {
            sink.knownUnderruns_ = underruns;
            AAudioStream_setBufferSizeInFrames(stream, AAudioStream_getBufferSizeInFrames(stream) + AAudioStream_getFramesPerBurst(stream));
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    /// Headphones were unplugged, or the audio system restarted. The stream is finished, but must not be closed
    /// from here.
    static void onError(AAudioStream*, void* id, aaudio_result_t error) {
        LP_LOGW("AAudio", "Stream lost: %s", AAudio_convertResultToText(error));
        std::lock_guard registryLock(registry().mutex);
        const auto found = registry().sinks.find(reinterpret_cast<std::uintptr_t>(id));
        if (found == registry().sinks.end()) return;
        AAudioSink& sink = *found->second;
        std::lock_guard lock(sink.lossMutex_);
        sink.lost_ = true;  // Late news of a stream that has been replaced only makes us open another.
        sink.wake_.notify_all();
    }

    void setStream(AAudioStream* stream) {
        std::lock_guard lock(streamMutex_);
        stream_ = stream;
    }

    void run() {
        while (!worker_.stopping()) {
            AAudioStream* stream = open();
            if (!stream) {
                worker_.sleepFor(std::chrono::seconds(1));
                continue;
            }
            setStream(stream);
            {
                std::unique_lock lock(lossMutex_);
                wake_.wait(lock, [&] { return lost_ || worker_.stopping(); });
            }
            setStream(nullptr);
            AAudioStream_requestStop(stream);
            AAudioStream_close(stream);  // Returns when the last data callback has.
        }
    }

    AAudioStream* open() {
        {
            std::lock_guard lock(lossMutex_);
            lost_ = false;
        }
        knownUnderruns_ = 0;
        AAudioStreamBuilder* builder = nullptr;
        if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;
        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_EXCLUSIVE);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(builder, AudioChannels);
        AAudioStreamBuilder_setSampleRate(builder, sampleRate_);
        AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MOVIE);
        // Spatial sound takes the other route; this one is for the least delay and an untouched mix.
        AAudioStreamBuilder_setSpatializationBehavior(builder, AAUDIO_SPATIALIZATION_BEHAVIOR_NEVER);
        AAudioStreamBuilder_setDataCallback(builder, onData, this);
        AAudioStreamBuilder_setErrorCallback(builder, onError, reinterpret_cast<void*>(id_));
        AAudioStream* stream = nullptr;
        aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
        AAudioStreamBuilder_delete(builder);
        if (result != AAUDIO_OK) {
            LP_LOGW("AAudio", "Cannot open a stream: %s", AAudio_convertResultToText(result));
            return nullptr;
        }
        AAudioStream_setBufferSizeInFrames(stream, 2 * AAudioStream_getFramesPerBurst(stream));
        result = AAudioStream_requestStart(stream);
        if (result != AAUDIO_OK) {
            LP_LOGW("AAudio", "Cannot start the stream: %s", AAudio_convertResultToText(result));
            AAudioStream_close(stream);
            return nullptr;
        }
        return stream;
    }

    static constexpr int32_t AudioChannels = 2;

    const std::uintptr_t id_ = newId();
    const std::function<void(float*, int)> render_;
    const int sampleRate_;
    int32_t knownUnderruns_ = 0;  // Callback only, once the stream runs.
    // Neither is taken by the data callback, which must not wait. They are separate because AAudio may hold a lock
    // of its own while it reports a loss, and calls such as those in stats() may need that same lock.
    std::mutex streamMutex_;
    AAudioStream* stream_ = nullptr;
    std::mutex lossMutex_;
    std::condition_variable wake_;
    bool lost_ = false;
    Worker worker_;
};

// ---------------------------------------------------------------------------------------------------------
// Performance hints

/// One thread's hint session: the system adjusts clock speeds so that the reported work meets the target.
class HintSession {
public:
    HintSession() {
        if (APerformanceHintManager* manager = APerformanceHint_getManager()) {
            const auto thread = static_cast<int32_t>(gettid());
            session_ = APerformanceHint_createSession(manager, &thread, 1, target_);
        }
    }
    ~HintSession() {
        if (session_) APerformanceHint_closeSession(session_);
    }
    HintSession(const HintSession&) = delete;
    HintSession& operator=(const HintSession&) = delete;

    void report(int64_t workNs, int64_t intervalNs) {
        if (!session_ || workNs <= 0) return;
        // Aim to be done early, not merely before the next frame: whatever this takes is added to the delay.
        const int64_t target = std::clamp(intervalNs / 3, 2 * kNsPerMs, 6 * kNsPerMs);
        if (target != target_) {
            target_ = target;
            APerformanceHint_updateTargetWorkDuration(session_, target);
        }
        APerformanceHint_reportActualWorkDuration(session_, workNs);
    }

private:
    int64_t target_ = 5 * kNsPerMs;
    APerformanceHintSession* session_ = nullptr;
};

}  // namespace

std::shared_ptr<PresentationWindow> windowFrom(JNIEnv* env, jobject surface) {
    ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
    if (!window) {
        LP_LOGE("Jni", "The surface has no window; it has probably been released");
        return nullptr;
    }
    return std::make_shared<AndroidWindow>(window);
}

std::unique_ptr<AudioSink> openDirectAudio(std::function<void(float*, int)> render, int sampleRate) {
    return std::make_unique<AAudioSink>(std::move(render), sampleRate);
}

void reportWork(int64_t workNs, int64_t intervalNs) {
    thread_local HintSession session;
    session.report(workNs, intervalNs);
}

}  // namespace lp::platform
