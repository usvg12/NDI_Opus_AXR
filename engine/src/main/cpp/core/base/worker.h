#pragma once

#include <sys/types.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace lp {

enum class ThreadRole {
    Normal,
    Display,  ///< Video capture and rendering.
    Audio,    ///< Audio capture (the output callback runs on the platform's own real-time thread).
};

/// Called on each engine thread as it starts and stops, so the platform layer can add the thread to a
/// performance-hint session. Set once at start-up, before any thread exists.
struct ThreadObserver {
    std::function<void(ThreadRole, pid_t)> onStart;
    std::function<void(ThreadRole, pid_t)> onStop;
};
void setThreadObserver(ThreadObserver observer);

/// A named thread with a cooperative stop flag. Joins on destruction, so an owner can never outlive or be
/// outlived by its loop.
class Worker {
public:
    Worker() = default;
    ~Worker() { stop(); }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    /// `loop` runs once on the new thread and must return soon after stopping() becomes true.
    void start(std::string name, ThreadRole role, std::function<void()> loop);

    /// Asks the loop to finish and joins it. Safe to call repeatedly; must not be called from the loop itself.
    void stop();

    /// Asks the loop to finish without waiting.
    void requestStop();

    bool stopping() const { return stopping_.load(std::memory_order_acquire); }
    bool running() const { return thread_.joinable(); }

    /// Sleeps up to `duration`, waking early when a stop is requested. Returns false if stopping.
    template <class Rep, class Period>
    bool sleepFor(std::chrono::duration<Rep, Period> duration) {
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, duration, [this] { return stopping(); });
        return !stopping();
    }

private:
    std::thread thread_;
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
};

}  // namespace lp
