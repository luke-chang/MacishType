#include "CrtReports.h"

#ifdef _DEBUG
#include <crtdbg.h>
#include <rtcapi.h>

#include <cstdarg>
#include <cstdio>
#include <string>

#include "Log.h"
#include "StringConvert.h"
#endif

namespace MacishType::Windows {

#ifdef _DEBUG
namespace {

// A report raised from the logging path would recurse until the stack runs
// out.
thread_local bool t_reporting = false;

class ReportGuard {
public:
    ReportGuard() { t_reporting = true; }
    ~ReportGuard() { t_reporting = false; }
    ReportGuard(const ReportGuard &) = delete;
    ReportGuard &operator=(const ReportGuard &) = delete;
};

const char *ReportTypeName(int reportType) {
    switch (reportType) {
    case _CRT_WARN:
        return "warning";
    case _CRT_ERROR:
        return "error";
    case _CRT_ASSERT:
        return "assertion";
    default:
        return "report";
    }
}

// TRUE means handled; *returnValue is what _CrtDbgReport returns, where 0
// asks the caller to carry on rather than break into a debugger.
int __cdecl OnCrtReport(int reportType, char *message, int *returnValue) {
    if (returnValue != nullptr) {
        *returnValue = 0;
    }
    if (t_reporting) {
        return TRUE;
    }
    ReportGuard guard;
    MACISHTYPE_FAULT() << "CRT " << ReportTypeName(reportType) << ": "
                       << (message != nullptr ? message : "(no text)");
    return TRUE;
}

// The runtime checks report through _CrtDbgReportW, which the narrow hook
// never sees. `errorType` is not the _RTC_ErrorNumber but what
// _RTC_SetErrorType assigned, so which check failed is only in the message.
int __cdecl OnRtcFailure([[maybe_unused]] int errorType,
                         const wchar_t *filename, int line,
                         [[maybe_unused]] const wchar_t *moduleName,
                         const wchar_t *format, ...) {
    if (t_reporting) {
        return 0;
    }
    ReportGuard guard;
    wchar_t text[512] = L"";
    if (format != nullptr) {
        va_list arguments;
        va_start(arguments, format);
        _vsnwprintf_s(text, _TRUNCATE, format, arguments);
        va_end(arguments);
    }
    // A source position only comes with some of the checks.
    std::string where;
    if (filename != nullptr && filename[0] != L'\0') {
        where = " at " + Narrow(filename) + ':' + std::to_string(line);
    }
    MACISHTYPE_FAULT() << "CRT runtime check: " << Narrow(text) << where;
    return 0; // carry on rather than break into a debugger
}

} // namespace
#endif

void RouteCrtReportsToLog() {
#ifdef _DEBUG
    for (int reportType : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        // A debugger still sees every report; nothing reaches a window.
        _CrtSetReportMode(reportType, _CRTDBG_MODE_DEBUG);
    }
    _CrtSetReportHook(OnCrtReport);
    _RTC_SetErrorFuncW(OnRtcFailure);
#endif
}

} // namespace MacishType::Windows
