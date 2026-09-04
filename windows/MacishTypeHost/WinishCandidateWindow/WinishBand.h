#pragma once

#include <windows.h>

namespace MacishType::Windows {

// Where every ordinary window lands.
inline constexpr DWORD c_DefaultBand = 1;

// A topmost window still sits below the shell surfaces that host text input:
// the start menu and the taskbar search flyout are placed in higher z-order
// bands, so the candidate UI claims a band of its own. 16 is the highest an
// ordinary process may take -- the bands those surfaces use are denied to it --
// and it lands above them while the task switcher stays above it.
inline constexpr DWORD c_CandidateBand = 16;

// GetWindowBand and CreateWindowInBand are undocumented user32 exports, hence
// the run-time lookups; a missing one degrades to the ordinary window
// behavior rather than failing.

inline DWORD WindowBand(HWND window) {
    using GetWindowBandFn = BOOL(WINAPI *)(HWND window, DWORD *band);
    static auto query = reinterpret_cast<GetWindowBandFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"));
    DWORD band = c_DefaultBand;
    if (query == nullptr || window == nullptr || !query(window, &band)) {
        return c_DefaultBand;
    }
    return band;
}

inline HWND CreateBandedWindow(DWORD exStyle, ATOM classAtom, DWORD style,
                               int x, int y, int width, int height,
                               HWND owner, DWORD band) {
    using CreateWindowInBandFn = HWND(WINAPI *)(
        DWORD exStyle, ATOM atom, LPCWSTR name, DWORD style, int x, int y,
        int width, int height, HWND parent, HMENU menu, HINSTANCE instance,
        LPVOID param, DWORD band);
    static auto create = reinterpret_cast<CreateWindowInBandFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "CreateWindowInBand"));
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (create != nullptr) {
        HWND window = create(exStyle, classAtom, L"", style, x, y, width,
                             height, owner, nullptr, instance, nullptr, band);
        if (window != nullptr) {
            return window;
        }
    }
    return CreateWindowExW(exStyle, MAKEINTATOM(classAtom), L"", style, x, y,
                           width, height, owner, nullptr, instance, nullptr);
}

} // namespace MacishType::Windows
