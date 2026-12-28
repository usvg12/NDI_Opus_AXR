#include "core/base/worker.h"

#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <utility>

namespace lp {
namespace {

void applyRole(ThreadRole role) {
#ifdef __ANDROID__
    // Matches android.os.Process: THREAD_PRIORITY_URGENT_DISPLAY (-8) and THREAD_PRIORITY_AUDIO (-16).
    int nice = 0;
    if (role == ThreadRole::Display) nice = -8;
    if (role == ThreadRole::Audio) nice = -16;
    if (nice != 0) setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), nice);
#else
    (void)role;
#endif
}

}  // namespace

void Worker::start(std::string name, ThreadRole role, std::function<void()> loop) {
    stop();
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([name = std::move(name), role, loop = std::move(loop)] {
        // The kernel limits thread names to 15 characters.
        pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
        applyRole(role);
        loop();
    });
}

void Worker::requestStop() {
    {
        std::lock_guard lock(mutex_);
        stopping_.store(true, std::memory_order_release);
    }
    cv_.notify_all();
}

void Worker::stop() {
    requestStop();
    if (thread_.joinable()) thread_.join();
}

}  // namespace lp
