#pragma once

#include <windows.h>

#include <shellscalingapi.h>

#pragma comment(lib, "shcore")

namespace MacishType::Windows {

// The monitor's effective DPI; 96 where there is no monitor to ask.
inline UINT DpiForMonitor(HMONITOR monitor) {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor == nullptr ||
        FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return 96;
    }
    return dpiX;
}

} // namespace MacishType::Windows
