#include "btcminer/logger.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <mutex>

namespace btcminer {

namespace {
std::mutex g_log_mtx;

const char* level_tag(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "?????";
}
}  // namespace

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::set_level(LogLevel level) { level_ = level; }

LogLevel Logger::level() const { return level_; }

void Logger::log(LogLevel level, const std::string& message) {
    if (level < level_) return;

    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif

    std::lock_guard<std::mutex> lock(g_log_mtx);
    std::ostream& out = (level >= LogLevel::Warn) ? std::cerr : std::cout;
    out << std::put_time(&tm, "%Y-%m-%d %H:%M:%S")
        << " [" << level_tag(level) << "] "
        << message << std::endl;
}

}  // namespace btcminer
