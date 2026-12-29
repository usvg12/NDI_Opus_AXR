#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "core/video/video_frame.h"

namespace lp {

/// Recycles equally sized frame buffers. Buffers find their own way back when a frame is released, even if
/// that is after the pool's owner has gone.
class FramePool {
public:
    FramePool(std::size_t bufferBytes, int maxBuffers);

    /// A buffer wrapped as frame storage, or null when all are in use (the frame should then be skipped).
    struct Lease {
        uint8_t* data = nullptr;
        std::unique_ptr<FrameStorage> storage;
        explicit operator bool() const { return data != nullptr; }
    };
    Lease acquire();

private:
    struct Shared {
        std::mutex mutex;
        std::vector<std::unique_ptr<uint8_t[]>> free;
        int created = 0;
    };
    class Storage;
    const std::size_t bufferBytes_;
    const int maxBuffers_;
    const std::shared_ptr<Shared> shared_;
};

}  // namespace lp
