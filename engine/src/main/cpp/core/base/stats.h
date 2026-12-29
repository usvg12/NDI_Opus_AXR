#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace lp {

/// Percentiles over the most recent samples. Writers are a single thread each; readers may be any thread.
class SampleWindow {
public:
    struct Summary {
        int count = 0;
        double mean = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
    };

    void add(double value) {
        std::lock_guard lock(mutex_);
        values_[next_] = static_cast<float>(value);
        next_ = (next_ + 1) % kCapacity;
        count_ = std::min(count_ + 1, kCapacity);
    }

    void clear() {
        std::lock_guard lock(mutex_);
        next_ = count_ = 0;
    }

    Summary summarize() const {
        std::array<float, kCapacity> sorted;
        std::size_t n;
        {
            std::lock_guard lock(mutex_);
            n = count_;
            std::copy_n(values_.begin(), n, sorted.begin());
        }
        Summary s;
        s.count = static_cast<int>(n);
        if (n == 0) return s;
        std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(n));
        double sum = 0;
        for (std::size_t i = 0; i < n; ++i) sum += sorted[i];
        const auto at = [&](double q) {
            return static_cast<double>(sorted[static_cast<std::size_t>(q * static_cast<double>(n - 1) + 0.5)]);
        };
        s.mean = sum / static_cast<double>(n);
        s.p50 = at(0.50);
        s.p95 = at(0.95);
        s.p99 = at(0.99);
        s.max = sorted[n - 1];
        return s;
    }

private:
    static constexpr std::size_t kCapacity = 256;
    mutable std::mutex mutex_;
    std::array<float, kCapacity> values_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
};

/// Events per second, measured from event times rather than by counting in fixed windows, so it settles on
/// the true rate within a few events, however slow they are, and drops to zero when events stop.
class RateMeter {
public:
    void tick(int64_t timeNs) {
        std::lock_guard lock(mutex_);
        times_[next_] = timeNs;
        next_ = (next_ + 1) % kCapacity;
        count_ = std::min(count_ + 1, kCapacity);
    }

    void clear() {
        std::lock_guard lock(mutex_);
        next_ = count_ = 0;
    }

    double perSecond(int64_t nowNs) const {
        std::lock_guard lock(mutex_);
        if (count_ < 2) return 0;
        const int64_t newest = at(0);
        std::size_t n = 2;  // Slow ones may be further apart than the window is long.
        while (n < count_ && newest - at(n) <= kWindowNs) ++n;
        const double interval = static_cast<double>(newest - at(n - 1)) / static_cast<double>(n - 1);
        const auto quiet = static_cast<double>(nowNs - newest);
        if (quiet > std::max(static_cast<double>(kWindowNs), 2 * interval)) return 0;
        return interval > 0 ? 1e9 / interval : 0;
    }

private:
    static constexpr std::size_t kCapacity = 256;
    static constexpr int64_t kWindowNs = 1'500'000'000;

    int64_t at(std::size_t age) const { return times_[(next_ + kCapacity - 1 - age) % kCapacity]; }

    mutable std::mutex mutex_;
    std::array<int64_t, kCapacity> times_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
};

}  // namespace lp
