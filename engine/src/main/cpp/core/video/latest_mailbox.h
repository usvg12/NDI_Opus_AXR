#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>

namespace lp {

/// A one-element hand-off where a newer item replaces an unread older one. This is what keeps latency flat
/// when the consumer falls behind: there is never a queue to drain.
template <class T>
class LatestMailbox {
public:
    /// Stores `item`. Returns true if an unread item was replaced.
    bool put(T item) {
        std::optional<T> displaced;  // Destroyed after the lock is released: freeing a frame can take a while.
        {
            std::lock_guard lock(mutex_);
            displaced = std::exchange(slot_, std::optional<T>(std::move(item)));
        }
        return displaced.has_value();
    }

    std::optional<T> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(slot_, std::nullopt);
    }

    bool empty() const {
        std::lock_guard lock(mutex_);
        return !slot_.has_value();
    }

    void clear() { take(); }

private:
    mutable std::mutex mutex_;
    std::optional<T> slot_;
};

}  // namespace lp
