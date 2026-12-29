#include "core/video/frame_pacer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "core/base/clock.h"
#include "core/video/video_frame.h"

namespace lp {
namespace {
constexpr int64_t kBucketNs = 4 * kNsPerSec;
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kDiscontinuityNs = 1e9;       // The sender's clock was stepped, or the stream restarted.
constexpr double kMarginNs = 1e6;
constexpr double kRiseNsPerFrame = 2e6;        // React to jitter within a few frames...
constexpr double kFallNsPerFrame = 0.02e6;     // ...but give the delay back too gradually to notice.
constexpr double kCadenceGain = 0.1;
}  // namespace

void FramePacer::reset() {
    started_ = false;
    delayNs_ = 0;
    jitterTargetNs_ = 0;
    framesSinceUpdate_ = 0;
    lastDueNs_ = 0;
    jitter_.clear();
    firstFieldDueNs_ = 0;
}

int64_t FramePacer::schedule(const VideoFrame& frame) {
    const int64_t interval = frame.intervalNs();
    // The runtime takes interlaced frames apart and delivers both fields together, and stamps them a whole
    // frame apart instead of half of one (measured with 6.3.2). So the second field's own times mean nothing:
    // place it relative to the first.
    const bool second = frame.format.field == FieldMode::Field1 && firstFieldDueNs_ != 0 &&
                        frame.arrivalNs - firstFieldArrivalNs_ < interval / 2;
    if (second) return std::max(std::exchange(firstFieldDueNs_, 0) + interval, frame.arrivalNs);
    const int64_t due = schedule(frame.timestamp100ns, frame.arrivalNs, frame.steady || frame.format.isField() ? interval : 0);
    firstFieldDueNs_ = frame.format.field == FieldMode::Field0 ? due : 0;
    firstFieldArrivalNs_ = frame.arrivalNs;
    return due;
}

int64_t FramePacer::schedule(int64_t timestamp100ns, int64_t arrivalNs, int64_t intervalNs) {
    // Without a usable sender clock there is nothing to pace against.
    if (timestamp100ns == kTimestampUndefined || timestamp100ns <= 0 ||
        timestamp100ns > std::numeric_limits<int64_t>::max() / 100) {
        return arrivalNs;
    }
    const int64_t senderNs = timestamp100ns * 100;
    const auto interval = static_cast<double>(intervalNs);

    if (std::exchange(intervalNs_, intervalNs) != intervalNs) reset();
    if (started_) {
        const double raw = static_cast<double>(senderNs - epochNs_);
        const double offset = static_cast<double>(arrivalNs - epochNs_) - raw;
        const double base = std::min(bucketMin_[0], bucketMin_[1]);
        if (raw <= lastSenderNs_ || std::abs(offset - base) > kDiscontinuityNs) reset();
    }
    if (!started_) {
        started_ = true;
        epochNs_ = senderNs;
        lastSenderNs_ = cadenceNs_ = 0;
        bucketMin_[0] = kInfinity;
        bucketMin_[1] = static_cast<double>(arrivalNs - epochNs_);
        bucketStartNs_ = arrivalNs;
        lastDueNs_ = arrivalNs;
        return arrivalNs;
    }

    // Senders stamp frames when their own code gets round to it, so the stamps jitter too. Follow the nominal
    // cadence, corrected gently, unless the frame is clearly not part of it.
    const double raw = static_cast<double>(senderNs - epochNs_);
    if (interval > 0) {
        const double steps = std::max(1.0, std::round((raw - lastSenderNs_) / interval));
        const double predicted = cadenceNs_ + steps * interval;
        const double error = raw - predicted;
        cadenceNs_ = std::abs(error) < interval * 0.5 ? predicted + kCadenceGain * error : raw;
    } else {
        cadenceNs_ = raw;
    }
    lastSenderNs_ = raw;

    const double offset = static_cast<double>(arrivalNs - epochNs_) - cadenceNs_;
    if (arrivalNs - bucketStartNs_ > kBucketNs) {
        bucketMin_[0] = bucketMin_[1];
        bucketMin_[1] = kInfinity;
        bucketStartNs_ = arrivalNs;
    }
    bucketMin_[1] = std::min(bucketMin_[1], offset);
    const double base = std::min(bucketMin_[0], bucketMin_[1]);

    jitter_.add(offset - base);
    if (++framesSinceUpdate_ >= 8) {
        framesSinceUpdate_ = 0;
        jitterTargetNs_ = jitter_.summarize().p95 + kMarginNs;
    }
    const double target = std::clamp(jitterTargetNs_, 0.0, maxDelayNs_);
    delayNs_ += std::clamp(target - delayNs_, -kFallNsPerFrame, kRiseNsPerFrame);

    const auto due = epochNs_ + static_cast<int64_t>(cadenceNs_ + base + delayNs_);
    lastDueNs_ = std::max({due, arrivalNs, lastDueNs_ + 1});
    return lastDueNs_;
}

}  // namespace lp
