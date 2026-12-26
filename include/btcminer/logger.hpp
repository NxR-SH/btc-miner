#pragma once

#include <sstream>
#include <string>

namespace btcminer {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

// Minimal thread-safe logger. Level filtering is compile-cheap, output is a
// single line: "[2026-01-01 12:00:00] [INFO ] message"
class Logger {
public:
    static Logger& instance();

    void set_level(LogLevel level);
    LogLevel level() const;

    void log(LogLevel level, const std::string& message);

private:
    Logger() = default;
    LogLevel level_ = LogLevel::Info;
};

namespace detail {
class LogStream {
public:
    explicit LogStream(LogLevel level) : level_(level) {}
    ~LogStream() { Logger::instance().log(level_, ss_.str()); }

    template <typename T>
    LogStream& operator<<(const T& value) {
        ss_ << value;
        return *this;
    }

private:
    LogLevel level_;
    std::ostringstream ss_;
};
}  // namespace detail

}  // namespace btcminer

#define LOG_DEBUG ::btcminer::detail::LogStream(::btcminer::LogLevel::Debug)
#define LOG_INFO ::btcminer::detail::LogStream(::btcminer::LogLevel::Info)
#define LOG_WARN ::btcminer::detail::LogStream(::btcminer::LogLevel::Warn)
#define LOG_ERROR ::btcminer::detail::LogStream(::btcminer::LogLevel::Error)
