#pragma once

#include <cstdint>
#include <ctime>

namespace lp {

/// CLOCK_MONOTONIC in nanoseconds: the time base shared by System.nanoTime(), AAudio and Choreographer.
inline int64_t nowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

constexpr int64_t kNsPerMs = 1'000'000;
constexpr int64_t kNsPerSec = 1'000'000'000;

constexpr double nsToMs(int64_t ns) { return static_cast<double>(ns) / 1e6; }
constexpr int64_t msToNs(double ms) { return static_cast<int64_t>(ms * 1e6); }

}  // namespace lp
