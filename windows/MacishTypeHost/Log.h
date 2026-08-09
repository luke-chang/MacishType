#pragma once

#include <filesystem>
#include <sstream>
#include <string_view>

namespace MacishType::Windows {

enum class LogLevel { Debug, Info, Notice, Warn, Error, Fault };

// Append-only file log, safe from any thread (each line is one atomic
// append on a shared handle). InitLog once at startup; lines logged
// before that are dropped.
void InitLog(const std::filesystem::path &logFile);
void WriteLog(LogLevel level, std::string_view message);

// Collects one line stream-style and writes it on destruction.
class LogLine {
public:
    explicit LogLine(LogLevel level) : _level(level) {}
    ~LogLine() { WriteLog(_level, _stream.str()); }
    LogLine(const LogLine &) = delete;
    LogLine &operator=(const LogLine &) = delete;

    template <typename Value> LogLine &operator<<(const Value &value) {
        _stream << value;
        return *this;
    }

private:
    LogLevel _level;
    std::ostringstream _stream;
};

} // namespace MacishType::Windows

#define MACISHTYPE_DEBUG()                                                    \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Debug)
#define MACISHTYPE_INFO()                                                     \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Info)
#define MACISHTYPE_NOTICE()                                                   \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Notice)
#define MACISHTYPE_WARN()                                                     \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Warn)
#define MACISHTYPE_ERROR()                                                    \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Error)
#define MACISHTYPE_FAULT()                                                    \
    ::MacishType::Windows::LogLine(::MacishType::Windows::LogLevel::Fault)
