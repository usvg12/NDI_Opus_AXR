#include "core/base/parallel_copy.h"

#include <algorithm>
#include <cstring>

namespace lp {
namespace {
constexpr std::size_t kBandBytes = 2 << 20;    // Large enough that handing bands out costs nothing.
constexpr std::size_t kWorthSharing = 6 << 20;  // Below this, waking a helper takes longer than it saves.
}  // namespace

ParallelCopier::ParallelCopier(int helpers) {
    for (int i = 0; i < helpers; ++i) {
        helpers_.push_back(std::make_unique<Worker>());
        Worker& worker = *helpers_.back();
        worker.start("lp-copy", ThreadRole::Display, [this, &worker] { runHelper(worker); });
    }
}

ParallelCopier::~ParallelCopier() {
    for (auto& helper : helpers_) helper->requestStop();
    {
        std::lock_guard lock(mutex_);
    }
    wake_.notify_all();
    helpers_.clear();
}

void ParallelCopier::copyRows(const Job& job, std::size_t first, std::size_t count) {
    uint8_t* to = job.to + first * job.toStride;
    const uint8_t* from = job.from + first * job.fromStride;
    if (count == 0) return;
    if (job.toStride == job.fromStride) {
        // The gap between rows is copied along with them, except after the last one, where there may be none.
        std::memcpy(to, from, (count - 1) * job.toStride + job.rowBytes);
        return;
    }
    for (std::size_t y = 0; y < count; ++y) std::memcpy(to + y * job.toStride, from + y * job.fromStride, job.rowBytes);
}

void ParallelCopier::copy(const std::vector<Job>& jobs) {
    std::size_t total = 0;
    for (const Job& job : jobs) total += job.rowBytes * job.rows;
    if (helpers_.empty() || total < kWorthSharing) {
        for (const Job& job : jobs) copyRows(job, 0, job.rows);
        return;
    }
    {
        std::lock_guard lock(mutex_);
        bands_.clear();
        next_ = 0;
        for (const Job& job : jobs) {
            const std::size_t step = std::max<std::size_t>(1, kBandBytes / std::max<std::size_t>(1, job.rowBytes));
            for (std::size_t y = 0; y < job.rows; y += step) {
                Job band = job;
                band.to += y * job.toStride;
                band.from += y * job.fromStride;
                band.rows = std::min(step, job.rows - y);
                bands_.push_back(band);
            }
        }
        remaining_ = bands_.size();
    }
    wake_.notify_all();
    work();
    std::unique_lock lock(mutex_);
    finished_.wait(lock, [this] { return remaining_ == 0; });
}

void ParallelCopier::work() {
    std::unique_lock lock(mutex_);
    while (next_ < bands_.size()) {
        const Job band = bands_[next_++];
        lock.unlock();
        copyRows(band, 0, band.rows);
        lock.lock();
        if (--remaining_ == 0) finished_.notify_all();
    }
}

void ParallelCopier::runHelper(Worker& self) {
    while (!self.stopping()) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return self.stopping() || next_ < bands_.size(); });
        }
        work();
    }
}

}  // namespace lp
