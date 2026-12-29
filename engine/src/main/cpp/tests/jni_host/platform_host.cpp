// The JNI layer's platform on a development machine: windows without a screen, and an output that nobody hears.

#include "jni/platform.h"

#include <chrono>
#include <utility>
#include <vector>

#include "core/base/worker.h"
#include "tests/headless_window.h"

namespace lp::platform {
namespace {

class SilentSink final : public AudioSink {
public:
    SilentSink(std::function<void(float*, int)> render, int sampleRate) : render_(std::move(render)) {
        worker_.start("lp-silent", ThreadRole::Audio, [this, frames = sampleRate / 200] {
            std::vector<float> buffer(static_cast<std::size_t>(frames) * 2);
            while (worker_.sleepFor(std::chrono::milliseconds(5))) render_(buffer.data(), frames);
        });
    }
    ~SilentSink() override { worker_.stop(); }
    Stats stats() override { return {true, 5, 0, "host"}; }

private:
    const std::function<void(float*, int)> render_;
    Worker worker_;
};

}  // namespace

std::shared_ptr<PresentationWindow> windowFrom(JNIEnv*, jobject) { return std::make_shared<lptest::HeadlessWindow>(); }

std::unique_ptr<AudioSink> openDirectAudio(std::function<void(float*, int)> render, int sampleRate) {
    return std::make_unique<SilentSink>(std::move(render), sampleRate);
}

void reportWork(int64_t, int64_t) {}

}  // namespace lp::platform
