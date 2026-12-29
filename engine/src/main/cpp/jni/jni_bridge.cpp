// The Java-facing side of the engine: io.github.usvg12.lumaport.engine.Native.
//
// Engines and viewers are referred to by number rather than by address. A number is never used twice, so a call
// that arrives after its object is gone finds nothing and does nothing, whatever thread it comes from.

#include <jni.h>

#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/base/log.h"
#include "core/base/unicode.h"
#include "core/engine/engine.h"
#include "jni/platform.h"

using namespace lp;

namespace {

constexpr const char* kTag = "Jni";

template <class T>
class Handles {
public:
    jlong add(std::shared_ptr<T> object) {
        std::lock_guard lock(mutex_);
        objects_.emplace(++last_, std::move(object));
        return last_;
    }
    std::shared_ptr<T> get(jlong handle) const {
        std::lock_guard lock(mutex_);
        const auto it = objects_.find(handle);
        return it == objects_.end() ? nullptr : it->second;
    }
    std::shared_ptr<T> take(jlong handle) {
        std::lock_guard lock(mutex_);
        const auto it = objects_.find(handle);
        if (it == objects_.end()) return nullptr;
        std::shared_ptr<T> object = std::move(it->second);
        objects_.erase(it);
        return object;
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<jlong, std::shared_ptr<T>> objects_;
    jlong last_ = 0;
};

// Never destroyed: other threads may still be calling when the process winds down.
Handles<Engine>& engines() {
    static auto* handles = new Handles<Engine>;
    return *handles;
}
Handles<Viewer>& viewers() {
    static auto* handles = new Handles<Viewer>;
    return *handles;
}

std::string toUtf8(JNIEnv* env, jstring text) {
    if (!text) return {};
    std::u16string units(static_cast<std::size_t>(env->GetStringLength(text)), u'\0');
    env->GetStringRegion(text, 0, static_cast<jsize>(units.size()), reinterpret_cast<jchar*>(units.data()));
    return utf16ToUtf8(units);
}

jstring toJava(JNIEnv* env, std::string_view text) {
    const std::u16string units = utf8ToUtf16(text);
    return env->NewString(reinterpret_cast<const jchar*>(units.data()), static_cast<jsize>(units.size()));
}

/// Runs `body` and turns a C++ exception into a Java one. Letting one escape would end the process.
template <class Body>
auto guarded(JNIEnv* env, Body&& body) -> decltype(body()) {
    try {
        return body();
    } catch (const std::exception& e) {
        LP_LOGE(kTag, "%s", e.what());
        if (!env->ExceptionCheck()) {
            const jclass type = env->FindClass("java/lang/IllegalStateException");
            if (type) env->ThrowNew(type, e.what());
        }
    }
    return decltype(body())();
}

template <class Body>
void withViewer(JNIEnv* env, jlong handle, Body&& body) {
    guarded(env, [&] {
        if (const auto viewer = viewers().get(handle)) body(*viewer);
    });
}

// ---------------------------------------------------------------------------------------------------------
// The engine

jlong createEngine(JNIEnv* env, jclass, jstring filesDir, jstring cacheDir, jstring receiverName, jstring version, jint audioRate) {
    return guarded(env, [&] {
        Engine::Config config;
        config.filesDir = toUtf8(env, filesDir);
        config.cacheDir = toUtf8(env, cacheDir);
        config.receiverName = toUtf8(env, receiverName);
        config.productVersion = toUtf8(env, version);
        config.audioRate = audioRate;
        config.onRenderWork = platform::reportWork;
        return engines().add(Engine::create(std::move(config)));
    });
}

void destroyEngine(JNIEnv* env, jclass, jlong handle) {
    guarded(env, [&] {
        if (const auto engine = engines().take(handle)) engine->shutDown();
    });
}

jstring start(JNIEnv* env, jclass, jlong handle, jobjectArray candidates, jstring extraIps, jstring discoveryServers,
              jstring groups, jboolean allowMulticast, jboolean showLocalSources) {
    return guarded(env, [&]() -> jstring {
        const auto engine = engines().get(handle);
        if (!engine) return nullptr;
        std::vector<std::string> paths;
        for (jsize i = 0; i < env->GetArrayLength(candidates); ++i) {
            const auto path = static_cast<jstring>(env->GetObjectArrayElement(candidates, i));
            paths.push_back(toUtf8(env, path));
            env->DeleteLocalRef(path);
        }
        Engine::Network network;
        network.ndi.extraIps = toUtf8(env, extraIps);
        network.ndi.discoveryServers = toUtf8(env, discoveryServers);
        network.ndi.groups = toUtf8(env, groups);
        network.ndi.allowMulticast = allowMulticast;
        network.showLocalSources = showLocalSources;
        return toJava(env, toString(engine->start(paths, network)));
    });
}

void setDiscovering(JNIEnv* env, jclass, jlong handle, jboolean discovering) {
    guarded(env, [&] {
        if (const auto engine = engines().get(handle)) engine->setDiscovering(discovering);
    });
}

jstring waitForChange(JNIEnv* env, jclass, jlong handle, jlong version, jint timeoutMs) {
    return guarded(env, [&]() -> jstring {
        const auto engine = engines().get(handle);
        if (!engine) return nullptr;
        const std::string state = engine->waitForChange(static_cast<uint64_t>(version), timeoutMs);
        return state.empty() ? nullptr : toJava(env, state);
    });
}

// ---------------------------------------------------------------------------------------------------------
// Viewers

jlong createViewer(JNIEnv* env, jclass, jlong handle) {
    return guarded(env, [&]() -> jlong {
        const auto engine = engines().get(handle);
        return engine ? viewers().add(engine->createViewer()) : 0;
    });
}

void destroyViewer(JNIEnv* env, jclass, jlong handle) {
    guarded(env, [&] {
        const auto viewer = viewers().take(handle);
        if (!viewer) return;
        // Someone may hold on to it for another moment. The caller is about to destroy the surface, so be sure
        // that at least the window and the speakers are no longer in use when this returns.
        viewer->setAudioSink(nullptr);
        viewer->renderer().setWindow(nullptr);
    });
}

jint viewerId(JNIEnv* env, jclass, jlong handle) {
    return guarded(env, [&]() -> jint {
        const auto viewer = viewers().get(handle);
        return viewer ? viewer->id() : 0;
    });
}

void setSurface(JNIEnv* env, jclass, jlong handle, jobject surface) {
    withViewer(env, handle, [&](Viewer& v) { v.renderer().setWindow(surface ? platform::windowFrom(env, surface) : nullptr); });
}

void setViewSize(JNIEnv* env, jclass, jlong handle, jint width, jint height) {
    withViewer(env, handle, [&](Viewer& v) { v.renderer().setViewSize({width, height}); });
}

void open(JNIEnv* env, jclass, jlong handle, jstring name, jstring url) {
    withViewer(env, handle, [&](Viewer& v) { v.player().open({toUtf8(env, name), toUtf8(env, url)}); });
}

void close(JNIEnv* env, jclass, jlong handle) {
    withViewer(env, handle, [&](Viewer& v) { v.player().close(); });
}

void setActive(JNIEnv* env, jclass, jlong handle, jboolean active) {
    withViewer(env, handle, [&](Viewer& v) { v.player().setActive(active); });
}

void retry(JNIEnv* env, jclass, jlong handle) {
    withViewer(env, handle, [&](Viewer& v) { v.player().retry(); });
}

void setPlayback(JNIEnv* env, jclass, jlong handle, jint precision, jboolean preview, jboolean audio, jboolean smooth,
                 jdouble audioDelayMs, jboolean tallyProgram, jboolean tallyPreview) {
    withViewer(env, handle, [&](Viewer& v) {
        PlaybackOptions o;
        o.precision = static_cast<PlaybackOptions::Precision>(precision);
        o.preview = preview;
        o.audio = audio;
        o.smooth = smooth;
        o.audioDelayMs = audioDelayMs;
        o.tallyProgram = tallyProgram;
        o.tallyPreview = tallyPreview;
        v.player().setOptions(o);
    });
}

void setPicture(JNIEnv* env, jclass, jlong handle, jint matrix, jboolean fullRange, jfloat brightness, jfloat contrast,
                jfloat saturation, jfloat gamma, jfloat sharpness, jboolean deinterlace, jboolean allowHdr, jfloat hdrPeakNits,
                jint layout, jboolean swapEyes, jboolean flatDisplay) {
    withViewer(env, handle, [&](Viewer& v) {
        v.renderer().changeOptions([&](RenderOptions& o) {
            o.picture.matrix = matrix < 0 ? std::nullopt : std::optional(static_cast<Matrix>(matrix));
            o.picture.fullRange = fullRange;
            o.picture.brightness = brightness;
            o.picture.contrast = contrast;
            o.picture.saturation = saturation;
            o.picture.gamma = gamma;
            o.picture.sharpness = sharpness;
            o.picture.deinterlace = deinterlace;
            o.allowHdr = allowHdr;
            o.picture.hdrPeakNits = hdrPeakNits;
            o.picture.layout = static_cast<StereoLayout>(layout);
            o.picture.swapEyes = swapEyes;
            o.picture.singleEye = flatDisplay;
            o.picture.opaque = flatDisplay;
            o.picture.exactSize = flatDisplay;
        });
    });
}

void setCutout(JNIEnv* env, jclass, jlong handle, jboolean useAlpha, jboolean key, jfloat red, jfloat green, jfloat blue,
               jfloat similarity, jfloat smoothness, jfloat spill) {
    withViewer(env, handle, [&](Viewer& v) {
        v.renderer().changeOptions([&](RenderOptions& o) {
            o.picture.useAlpha = useAlpha;
            o.picture.key = key;
            o.picture.keyColor = {red, green, blue};
            o.picture.keySimilarity = similarity;
            o.picture.keySmoothness = smoothness;
            o.picture.keySpill = spill;
        });
    });
}

void setSound(JNIEnv* env, jclass, jlong handle, jfloat volume, jboolean muted, jint channelMode, jint firstChannel, jint reference) {
    withViewer(env, handle, [&](Viewer& v) {
        v.audio().setVolume(volume);
        v.audio().setMuted(muted);
        v.audio().setChannels({static_cast<ChannelSelection::Mode>(channelMode), firstChannel});
        v.audio().setLevelReference(static_cast<LevelReference>(reference));
    });
}

void setDirectAudio(JNIEnv* env, jclass, jlong handle, jboolean enabled) {
    withViewer(env, handle, [&](Viewer& v) {
        v.setAudioSink(nullptr);
        // The viewer owns the sink and stops it before anything else, so a plain reference is enough.
        if (enabled) v.setAudioSink(platform::openDirectAudio([&v](float* out, int frames) { v.renderAudio(out, frames); }, v.audio().outputRate()));
    });
}

/// Fills a direct buffer with interleaved stereo floats. Returns the frames written; 0 once the viewer is gone.
jint renderAudio(JNIEnv* env, jclass, jlong handle, jobject buffer, jint frames) {
    auto* out = static_cast<float*>(env->GetDirectBufferAddress(buffer));
    const jlong capacity = env->GetDirectBufferCapacity(buffer);  // In bytes.
    const auto frameBytes = static_cast<jlong>(sizeof(float) * AudioPipeline::kOutputChannels);
    if (!out || frames <= 0 || capacity < frames * frameBytes) return 0;
    const auto viewer = viewers().get(handle);
    if (!viewer) return 0;
    viewer->renderAudio(out, frames);
    return frames;
}

void sendPtz(JNIEnv* env, jclass, jlong handle, jint kind, jfloat x, jfloat y, jint preset) {
    withViewer(env, handle, [&](Viewer& v) { v.player().sendPtz({static_cast<PtzCommand::Kind>(kind), x, y, preset}); });
}

jstring stats(JNIEnv* env, jclass, jlong handle) {
    return guarded(env, [&]() -> jstring {
        const auto viewer = viewers().get(handle);
        return viewer ? toJava(env, viewer->statsJson()) : nullptr;
    });
}

jstring settings(JNIEnv* env, jclass, jlong handle) {
    return guarded(env, [&]() -> jstring {
        const auto viewer = viewers().get(handle);
        return viewer ? toJava(env, viewer->settingsJson()) : nullptr;
    });
}

#define LP_STRING "Ljava/lang/String;"
#define LP_METHOD(name, signature) {const_cast<char*>(#name), const_cast<char*>(signature), reinterpret_cast<void*>(name)}
const JNINativeMethod kMethods[] = {
    LP_METHOD(createEngine, "(" LP_STRING LP_STRING LP_STRING LP_STRING "I)J"),
    LP_METHOD(destroyEngine, "(J)V"),
    LP_METHOD(start, "(J[" LP_STRING LP_STRING LP_STRING LP_STRING "ZZ)" LP_STRING),
    LP_METHOD(setDiscovering, "(JZ)V"),
    LP_METHOD(waitForChange, "(JJI)" LP_STRING),
    LP_METHOD(createViewer, "(J)J"),
    LP_METHOD(destroyViewer, "(J)V"),
    LP_METHOD(viewerId, "(J)I"),
    LP_METHOD(setSurface, "(JLandroid/view/Surface;)V"),
    LP_METHOD(setViewSize, "(JII)V"),
    LP_METHOD(open, "(J" LP_STRING LP_STRING ")V"),
    LP_METHOD(close, "(J)V"),
    LP_METHOD(setActive, "(JZ)V"),
    LP_METHOD(retry, "(J)V"),
    LP_METHOD(setPlayback, "(JIZZZDZZ)V"),
    LP_METHOD(setPicture, "(JIZFFFFFZZFIZZ)V"),
    LP_METHOD(setCutout, "(JZZFFFFFF)V"),
    LP_METHOD(setSound, "(JFZIII)V"),
    LP_METHOD(setDirectAudio, "(JZ)V"),
    LP_METHOD(renderAudio, "(JLjava/nio/ByteBuffer;I)I"),
    LP_METHOD(sendPtz, "(JIFFI)V"),
    LP_METHOD(stats, "(J)" LP_STRING),
    LP_METHOD(settings, "(J)" LP_STRING),
};
#undef LP_METHOD
#undef LP_STRING

}  // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    const jclass type = env->FindClass("io/github/usvg12/lumaport/engine/Native");
    if (!type) return JNI_ERR;  // With the exception that says why.
    // Checks every name and signature against the Kotlin side here and now, rather than at first use.
    if (env->RegisterNatives(type, kMethods, static_cast<jint>(std::size(kMethods))) != JNI_OK) return JNI_ERR;
    return JNI_VERSION_1_6;
}
