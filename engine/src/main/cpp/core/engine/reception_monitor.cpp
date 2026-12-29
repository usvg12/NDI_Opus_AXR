#include "core/engine/reception_monitor.h"

#include <algorithm>

#include "core/base/clock.h"

namespace lp {
namespace {
constexpr int64_t kWindowNs = 4 * kNsPerSec;
constexpr int64_t kMinimumNs = 3 * kNsPerSec;  // Judge nothing on less: connections often start untidily.
constexpr double kTooMuchLoss = 0.05;
constexpr int64_t kMinimumLost = 5;
constexpr int kDeepQueue = 3;
}  // namespace

ReceptionMonitor::Verdict ReceptionMonitor::add(int64_t nowNs, int64_t total, int64_t dropped, int queued) {
    if (!samples_.empty() && (total < samples_.back().total || dropped < samples_.back().dropped)) samples_.clear();
    samples_.push_back({nowNs, total, dropped, queued});
    while (samples_.size() > 2 && nowNs - samples_[1].timeNs >= kWindowNs) samples_.pop_front();
    const Sample& oldest = samples_.front();
    const int64_t lost = dropped - oldest.dropped, seen = total - oldest.total;
    lossRatio_ = seen > 0 ? std::min(1.0, static_cast<double>(lost) / static_cast<double>(seen)) : 0;
    if (nowNs - oldest.timeNs < kMinimumNs) return Verdict::Good;

    const auto deep = std::count_if(samples_.begin(), samples_.end(), [](const Sample& s) { return s.queued >= kDeepQueue; });
    const bool alwaysBehind = static_cast<std::size_t>(deep) * 4 >= samples_.size() * 3;
    const bool losing = lost >= kMinimumLost && lossRatio_ > kTooMuchLoss;
    if (alwaysBehind || (losing && static_cast<std::size_t>(deep) * 4 >= samples_.size())) return Verdict::SlowDevice;
    return losing ? Verdict::SlowNetwork : Verdict::Good;
}

const char* toString(ReceptionMonitor::Verdict verdict) {
    switch (verdict) {
        case ReceptionMonitor::Verdict::Good: return "good";
        case ReceptionMonitor::Verdict::SlowDevice: return "slowDevice";
        case ReceptionMonitor::Verdict::SlowNetwork: return "slowNetwork";
    }
    return "?";
}

}  // namespace lp
