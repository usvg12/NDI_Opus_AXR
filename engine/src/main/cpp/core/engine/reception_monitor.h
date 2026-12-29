#pragma once

#include <cstdint>
#include <deque>

namespace lp {

/// Watches the runtime's frame counters and says whether frames are being lost, and to what.
class ReceptionMonitor {
public:
    enum class Verdict {
        Good,
        SlowDevice,   ///< Frames pile up decoded but uncollected: this device cannot keep up.
        SlowNetwork,  ///< Frames go missing before they get that far.
    };

    void reset() {
        samples_.clear();
        lossRatio_ = 0;
    }
    /// `total` counts every frame, `dropped` the lost ones, `queued` those waiting to be collected.
    Verdict add(int64_t nowNs, int64_t total, int64_t dropped, int queued);
    /// Share of frames lost over the last few seconds.
    double lossRatio() const { return lossRatio_; }

private:
    struct Sample {
        int64_t timeNs, total, dropped;
        int queued;
    };
    std::deque<Sample> samples_;
    double lossRatio_ = 0;
};

const char* toString(ReceptionMonitor::Verdict verdict);

}  // namespace lp
