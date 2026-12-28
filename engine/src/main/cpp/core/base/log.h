#pragma once

// Minimal logging: logcat on Android, stderr elsewhere.

namespace lp {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

/// Messages below this level are discarded. Defaults to Info (Warn in host tests, see log.cpp).
void setLogLevel(LogLevel level);

void logf(LogLevel level, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

}  // namespace lp

#define LP_LOGD(tag, ...) ::lp::logf(::lp::LogLevel::Debug, tag, __VA_ARGS__)
#define LP_LOGI(tag, ...) ::lp::logf(::lp::LogLevel::Info, tag, __VA_ARGS__)
#define LP_LOGW(tag, ...) ::lp::logf(::lp::LogLevel::Warn, tag, __VA_ARGS__)
#define LP_LOGE(tag, ...) ::lp::logf(::lp::LogLevel::Error, tag, __VA_ARGS__)
