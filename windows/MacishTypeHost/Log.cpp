#include "Log.h"

#include <windows.h>

#include <cstdio>

namespace MacishType::Windows {

namespace {

HANDLE g_logHandle = INVALID_HANDLE_VALUE;

const char *LevelTag(LogLevel level) {
    switch (level) {
    case LogLevel::Debug:
        return "D";
    case LogLevel::Info:
        return "I";
    case LogLevel::Notice:
        return "N";
    case LogLevel::Warn:
        return "W";
    case LogLevel::Error:
        return "E";
    case LogLevel::Fault:
        return "F";
    }
    return "?";
}

} // namespace

void InitLog(const std::filesystem::path &logFile) {
    std::error_code errorCode;
    std::filesystem::create_directories(logFile.parent_path(), errorCode);
    // Shared delete lets `make dev-uninstall` remove the live log.
    g_logHandle = CreateFileW(
        logFile.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void WriteLog(LogLevel level, std::string_view message) {
    if (g_logHandle == INVALID_HANDLE_VALUE) {
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    char line[1600];
    int length = _snprintf_s(
        line, _TRUNCATE, "%02u:%02u:%02u.%03u %s %.*s\r\n", now.wHour,
        now.wMinute, now.wSecond, now.wMilliseconds, LevelTag(level),
        static_cast<int>(message.size()), message.data());
    if (length > 0) {
        DWORD written = 0;
        WriteFile(g_logHandle, line, static_cast<DWORD>(length), &written,
                  nullptr);
    }
}

} // namespace MacishType::Windows
