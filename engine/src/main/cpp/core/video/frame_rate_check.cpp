#include "core/video/frame_rate_check.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lp {
namespace {

constexpr int64_t kUnitsPerSec = 10'000'000;
constexpr std::size_t kEnough = 24;
constexpr int kEvery = 8;
constexpr int kCommonRates[] = {10, 12, 15, 20, 24, 25, 30, 48, 50, 60, 72, 75, 90, 100, 120, 144, 240};

// Frames that are sent up to a quarter of the interval early or late, which is a lot, still agree by 0.64.
constexpr double kAgrees = 0.6;
constexpr double kStillAgrees = 0.4;
constexpr double kContradicts = 0.3;

}  // namespace

const FrameRateCheck::Result& FrameRateCheck::add(const VideoFrame& frame) {
    if (frame.rate != declared_) {
        reset();
        declared_ = result_.rate = candidate_.rate = frame.rate;
    }
    // Second fields have no time of their own, see FramePacer.
    const int64_t stamp = frame.timestamp100ns;
    if (frame.format.field == FieldMode::Field1 || stamp == kTimestampUndefined || stamp <= 0) return result_;
    // After a pause, or when somebody has set the clock, begin again, but do not forget the result.
    if (count_ > 0 && (stamp <= newest_ || stamp - newest_ > kUnitsPerSec)) next_ = count_ = 0;
    oldest_ = count_ == 0 ? stamp : count_ == kCapacity ? stamps_[(next_ + 1) % kCapacity] : oldest_;
    newest_ = stamps_[next_] = stamp;
    next_ = (next_ + 1) % kCapacity;
    count_ = std::min(count_ + 1, kCapacity);
    ++fresh_;
    return result_;
}

void FrameRateCheck::evaluate() {
    if (count_ < kEnough || fresh_ < kEvery) return;
    fresh_ = 0;
    // Do not change anything for a single odd stretch.
    const Result found = judge();
    if (found == candidate_) result_ = found;
    candidate_ = found;
}

FrameRateCheck::Result FrameRateCheck::judge() const {
    const bool trusted = result_.steady && result_.rate == declared_;
    if (agreement(declared_.hz()) > (trusted ? kContradicts : kStillAgrees)) return {declared_, true};
    if (result_.steady && !trusted && agreement(result_.rate.hz()) > kStillAgrees) return result_;
    // From below, because frames that keep to 30 per second also keep to 60, with every other one missing.
    for (const int hz : kCommonRates) {
        if (agreement(hz) > kAgrees) return {{hz, 1}, true};
    }
    return {declared_, false};
}

/// 1 if every frame was sent exactly on a beat of this rate, no matter how many beats went by without one. About
/// 0 if the frames have nothing to do with it.
double FrameRateCheck::agreement(double hz) const {
    const auto seconds = [](int64_t units) { return static_cast<double>(units) / static_cast<double>(kUnitsPerSec); };
    const auto count = static_cast<double>(count_);
    if (hz <= 0 || seconds(newest_ - oldest_) * hz < 0.9 * (count - 1)) return 0;  // More frames than beats.
    double x = 0, y = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const double angle = 2 * std::numbers::pi * hz * seconds(stamps_[i] - oldest_);
        x += std::cos(angle);
        y += std::sin(angle);
    }
    return std::hypot(x, y) / count;
}

}  // namespace lp
