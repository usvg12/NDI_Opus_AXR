#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "core/base/worker.h"

namespace lp {

/// Copies images row by row, sharing large ones between a few threads. An uncompressed 4K frame is up to
/// 33 MB, and one core copying it would add milliseconds of latency to every frame.
class ParallelCopier {
public:
    explicit ParallelCopier(int helpers);
    ~ParallelCopier();
    ParallelCopier(const ParallelCopier&) = delete;
    ParallelCopier& operator=(const ParallelCopier&) = delete;

    struct Job {
        uint8_t* to = nullptr;
        const uint8_t* from = nullptr;
        std::size_t rowBytes = 0;
        std::size_t toStride = 0;
        std::size_t fromStride = 0;
        std::size_t rows = 0;
    };

    /// Returns when everything has been copied. Call from one thread at a time.
    void copy(const std::vector<Job>& jobs);

private:
    void runHelper(Worker& self);
    /// Copies bands until none are left.
    void work();
    static void copyRows(const Job& job, std::size_t first, std::size_t count);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable finished_;
    std::vector<Job> bands_;        // Guarded by mutex_, like everything else here.
    std::size_t next_ = 0;
    std::size_t remaining_ = 0;
    std::vector<std::unique_ptr<Worker>> helpers_;
};

}  // namespace lp
