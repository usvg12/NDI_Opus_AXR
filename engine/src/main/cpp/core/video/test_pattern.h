#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/base/worker.h"
#include "core/video/frame_pool.h"
#include "core/video/stream_source.h"

namespace lp {

/// Built-in sources, so that everything downstream of the network can be seen working (and judged by eye)
/// without an NDI runtime or a sender.
enum class TestPattern {
    Motion,   ///< 1080p60 colour bars, a sweeping line, a frame counter, and a flash with a matching beep.
    Stereo,   ///< Two full eyes side by side, with shapes in front of and behind the screen.
    Cutout,   ///< Straight alpha with soft edges: should float with nothing behind it.
    Hdr,      ///< PQ steps from black to 4000 nits, BT.2020 colours.
};

/// "test:motion" and so on. These stand in for an NDI source name.
std::optional<TestPattern> testPatternFromUrl(std::string_view url);
std::string testPatternUrl(TestPattern pattern);
VideoFormat testPatternFormat(TestPattern pattern);

/// Draws one frame. `buffer` must hold testPatternBytes(pattern). Exposed so tests can use known pictures.
std::size_t testPatternBytes(TestPattern pattern);
void drawTestPattern(TestPattern pattern, uint64_t frameIndex, uint8_t* buffer);

class TestPatternSource final : public StreamSource {
public:
    TestPatternSource(TestPattern pattern, StreamListener& listener);
    ~TestPatternSource() override;

    StreamHealth health() override;
    bool setTally(bool, bool) override { return true; }
    bool sendPtz(const PtzCommand&) override { return false; }

private:
    void runVideo();
    void runAudio();

    const TestPattern pattern_;
    StreamListener& listener_;
    const int64_t startNs_;
    std::atomic<int64_t> videoFrames_{0};
    std::atomic<int64_t> audioFrames_{0};
    Worker videoWorker_;
    Worker audioWorker_;
};

}  // namespace lp
