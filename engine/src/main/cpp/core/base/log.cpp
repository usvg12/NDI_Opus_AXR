#include "core/base/log.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace lp {
namespace {

LogLevel defaultLevel() {
#ifdef __ANDROID__
    return LogLevel::Info;
#else
    if (const char* env = std::getenv("LP_LOG")) {
        return static_cast<LogLevel>(std::atoi(env));
    }
    return LogLevel::Warn;
#endif
}

std::atomic<LogLevel>& currentLevel() {
    static std::atomic<LogLevel> level{defaultLevel()};
    return level;
}

}  // namespace

void setLogLevel(LogLevel level) { currentLevel().store(level, std::memory_order_relaxed); }

void logf(LogLevel level, const char* tag, const char* fmt, ...) {
    if (level < currentLevel().load(std::memory_order_relaxed)) return;
    va_list args;
    va_start(args, fmt);
#ifdef __ANDROID__
    static constexpr int kPriority[] = {ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR};
    __android_log_vprint(kPriority[static_cast<int>(level)], tag, fmt, args);
#else
    char line[1024];
    std::vsnprintf(line, sizeof line, fmt, args);
    std::fprintf(stderr, "%c/%s: %s\n", "DIWE"[static_cast<int>(level)], tag, line);
#endif
    va_end(args);
}

}  // namespace lp
