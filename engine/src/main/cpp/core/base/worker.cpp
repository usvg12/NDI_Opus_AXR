#include "core/base/worker.h"

#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <utility>

namespace lp {
namespace {

ThreadObserver& observer() {
    static ThreadObserver instance;
    return instance;
}

pid_t currentTid() { return static_cast<pid_t>(syscall(SYS_gettid)); }

void applyRole(ThreadRole role, pid_t tid) {
#ifdef __ANDROID__
    // Matches android.os.Process: THREAD_PRIORITY_URGENT_DISPLAY (-8) and THREAD_PRIORITY_AUDIO (-16).
    int nice = 0;
    if (role == ThreadRole::Display) nice = -8;
    if (role == ThreadRole::Audio) nice = -16;
    if (nice != 0) setpriority(PRIO_PROCESS, static_cast<id_t>(tid), nice);
#else
    (void)role;
    (void)tid;
#endif
}

}  // namespace

void setThreadObserver(ThreadObserver value) { observer() = std::move(value); }

void Worker::start(std::string name, ThreadRole role, std::function<void()> loop) {
    stop();
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([name = std::move(name), role, loop = std::move(loop)] {
        // The kernel limits thread names to 15 characters.
        pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
        const pid_t tid = currentTid();
        applyRole(role, tid);
        if (observer().onStart) observer().onStart(role, tid);
        loop();
        if (observer().onStop) observer().onStop(role, tid);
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
