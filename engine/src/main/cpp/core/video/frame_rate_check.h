#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/video/video_frame.h"

namespace lp {

/// Checks the frame rate that a sender declares against the times at which it has sent its frames.
///
/// The NDI library presets 29.97 frames per second, and programs that do not care send whatever they have under
/// this label. To play 60 frames per second smoothly as if they were 29.97 is worse than not to try.
class FrameRateCheck {
public:
    struct Result {
        FrameRate rate;      ///< The declared one, unless the frames have been keeping to another.
        bool steady = true;  ///< False if they keep to no rate at all, or to a peculiar one.
        bool operator==(const Result&) const = default;
    };

    /// To be told about every frame of a stream. Returns what is known so far.
    const Result& add(const VideoFrame& frame);
    /// Looks at the frames so far, now and then. To be called when there is time. Takes effect with the next frame,
    /// at the earliest about half a second after the first.
    void evaluate();

    /// For a new connection to the same source: what is known about it still holds, but the times do not go on.
    void interrupt() { next_ = count_ = 0; }
    /// For another source.
    void reset() { *this = {}; }

private:
    static constexpr std::size_t kCapacity = 128;

    Result judge() const;
    double agreement(double hz) const;

    FrameRate declared_;
    Result result_, candidate_;
    std::array<int64_t, kCapacity> stamps_{};  ///< When the latest frames were sent, in units of 100 ns.
    std::size_t next_ = 0, count_ = 0;
    int64_t oldest_ = 0, newest_ = 0;
    int fresh_ = 0;  ///< Frames since the last evaluation.
};

}  // namespace lp
