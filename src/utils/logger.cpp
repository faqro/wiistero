#include "wiistero/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>

namespace wiistero {

namespace {
std::mutex& logMutex() {
    static std::mutex m;
    return m;
}
LogHandler& handlerRef() {
    static LogHandler h;
    return h;
}
std::atomic<int> gLevel{static_cast<int>(LogLevel::Warn)};
} // namespace

void setLogHandler(LogHandler handler) {
    std::lock_guard<std::mutex> lock(logMutex());
    handlerRef() = std::move(handler);
}

void setLogLevel(LogLevel level) { gLevel = static_cast<int>(level); }

namespace detail {
bool logs(LogLevel level) { return static_cast<int>(level) >= gLevel.load(); }

void logf(LogLevel level, const char* fmt, ...) {
    if (!logs(level)) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(logMutex());
    if (handlerRef()) {
        handlerRef()(level, buf);
        return;
    }
    static const char* names[] = {"debug", "info", "warn", "error"};
    std::fprintf(stderr, "[wiistero %s] %s\n", names[static_cast<int>(level)], buf);
}
} // namespace detail

} // namespace wiistero
