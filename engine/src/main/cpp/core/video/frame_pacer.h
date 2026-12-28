#pragma once

#include <cstdint>

#include "core/base/stats.h"
#include "core/video/video_frame.h"

namespace lp {

/// Decides when each frame should be shown in "smooth" mode.
///
/// Frames leave the sender evenly spaced but arrive unevenly. This recovers the sender's cadence from its
/// timestamps and plays frames back at a constant delay, chosen as the smallest that absorbs the jitter
/// actually being seen. The two machines' clocks are never assumed to agree: only the least-delayed frames
/// define their relationship, and that is re-measured continuously, which also cancels drift.
///
/// Not thread-safe: call from the thread that receives frames.
class FramePacer {
public:
    explicit FramePacer(double maxDelayMs = 80) : maxDelayNs_(maxDelayMs * 1e6) {}

    /// As below, and also gives the two fields of an interlaced frame their proper spacing.
    int64_t schedule(const VideoFrame& frame);

    /// Returns the local monotonic time at which to show the frame; never earlier than `arrivalNs`.
    /// `intervalNs` is the nominal spacing, or 0 if there is none. Starts anew when that changes.
    int64_t schedule(int64_t timestamp100ns, int64_t arrivalNs, int64_t intervalNs);

    void reset();

    /// The delay currently being added to the least-delayed frames.
    double delayMs() const { return delayNs_ / 1e6; }
    void setMaxDelayMs(double ms) { maxDelayNs_ = ms * 1e6; }

private:
    double maxDelayNs_;
    bool started_ = false;
    int64_t intervalNs_ = 0;
    int64_t epochNs_ = 0;           ///< Sender time of the first frame; keeps the doubles below small.
    double lastSenderNs_ = 0;       ///< Raw sender time of the previous frame, relative to the epoch.
    double cadenceNs_ = 0;          ///< The same after smoothing.
    double bucketMin_[2] = {0, 0};  ///< Smallest (arrival - sender) in the previous and current window.
    int64_t bucketStartNs_ = 0;
    double delayNs_ = 0;
    int64_t lastDueNs_ = 0;
    int framesSinceUpdate_ = 0;
    double jitterTargetNs_ = 0;
    SampleWindow jitter_;
    int64_t firstFieldDueNs_ = 0;   ///< Of a field still waiting for its partner, or 0.
    int64_t firstFieldArrivalNs_ = 0;
};

}  // namespace lp
