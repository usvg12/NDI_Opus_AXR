#include "core/video/frame_pool.h"

#include <utility>

namespace lp {

class FramePool::Storage final : public FrameStorage {
public:
    Storage(std::shared_ptr<Shared> shared, std::unique_ptr<uint8_t[]> buffer)
        : shared_(std::move(shared)), buffer_(std::move(buffer)) {}
    ~Storage() override {
        std::lock_guard lock(shared_->mutex);
        shared_->free.push_back(std::move(buffer_));
    }

private:
    const std::shared_ptr<Shared> shared_;
    std::unique_ptr<uint8_t[]> buffer_;
};

FramePool::FramePool(std::size_t bufferBytes, int maxBuffers)
    : bufferBytes_(bufferBytes), maxBuffers_(maxBuffers), shared_(std::make_shared<Shared>()) {
    shared_->free.reserve(static_cast<std::size_t>(maxBuffers));
}

FramePool::Lease FramePool::acquire() {
    std::unique_ptr<uint8_t[]> buffer;
    {
        std::lock_guard lock(shared_->mutex);
        if (!shared_->free.empty()) {
            buffer = std::move(shared_->free.back());
            shared_->free.pop_back();
        } else if (shared_->created < maxBuffers_) {
            ++shared_->created;
        } else {
            return {};
        }
    }
    if (!buffer) buffer = std::make_unique<uint8_t[]>(bufferBytes_);
    uint8_t* data = buffer.get();
    return {data, std::make_unique<Storage>(shared_, std::move(buffer))};
}

}  // namespace lp
