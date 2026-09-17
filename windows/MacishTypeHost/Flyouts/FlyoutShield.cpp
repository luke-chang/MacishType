#include "FlyoutShield.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_ShieldClass[] = L"MacishTypeFlyoutShield";

BOOL CALLBACK CollectBands(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        auto *bands = reinterpret_cast<std::vector<RECT> *>(lparam);
        const RECT &screen = info.rcMonitor;
        LONG middle = screen.top + (screen.bottom - screen.top) / 2;
        bands->push_back({screen.left, screen.top, screen.right, middle});
        bands->push_back({screen.left, middle, screen.right, screen.bottom});
    }
    return TRUE;
}

} // namespace

FlyoutShield *FlyoutShield::s_shown = nullptr;

FlyoutShield::FlyoutShield(HWND owner, UINT dismissMessage)
    : _owner(owner), _dismissMessage(dismissMessage) {}

FlyoutShield::~FlyoutShield() {
    Hide();
    for (HWND band : _bands) {
        SetWindowLongPtrW(band, GWLP_USERDATA, 0);
        DestroyWindow(band);
    }
}

void FlyoutShield::Show() {
    std::vector<RECT> bands;
    EnumDisplayMonitors(nullptr, nullptr, &CollectBands,
                        reinterpret_cast<LPARAM>(&bands));
    if (_bands.empty()) {
        static ATOM classAtom = 0;
        if (classAtom == 0) {
            WNDCLASSW shieldClass = {};
            shieldClass.lpfnWndProc = &FlyoutShield::ShieldProc;
            shieldClass.hInstance = GetModuleHandleW(nullptr);
            shieldClass.lpszClassName = c_ShieldClass;
            shieldClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            classAtom = RegisterClassW(&shieldClass);
        }
    }
    while (_bands.size() < bands.size()) {
        HWND band = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                                        WS_EX_NOREDIRECTIONBITMAP |
                                        WS_EX_TOPMOST,
                                    c_ShieldClass, L"", WS_POPUP, 0, 0, 0, 0,
                                    nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        if (band == nullptr) {
            break;
        }
        SetWindowLongPtrW(band, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(this));
        _bands.push_back(band);
    }
    for (size_t i = 0; i < _bands.size(); ++i) {
        if (i >= bands.size()) {
            ShowWindow(_bands[i], SW_HIDE);
            continue;
        }
        const RECT &band = bands[i];
        SetWindowPos(_bands[i], HWND_TOPMOST, band.left, band.top,
                     band.right - band.left, band.bottom - band.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    s_shown = this;
    if (_foregroundHook == nullptr) {
        _foregroundHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            &FlyoutShield::ForegroundHook, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
}

void FlyoutShield::Hide() {
    for (HWND band : _bands) {
        ShowWindow(band, SW_HIDE);
    }
    if (_foregroundHook != nullptr) {
        UnhookWinEvent(_foregroundHook);
        _foregroundHook = nullptr;
    }
    if (s_shown == this) {
        s_shown = nullptr;
    }
}

void FlyoutShield::Dismiss() {
    if (_owner != nullptr) {
        PostMessageW(_owner, _dismissMessage, 0, 0);
    }
}

LRESULT CALLBACK FlyoutShield::ShieldProc(HWND window, UINT message,
                                          WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN: {
        auto *self = reinterpret_cast<FlyoutShield *>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self != nullptr) {
            self->Dismiss();
        }
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

// Our window never takes the foreground, so any change means the user left.
void CALLBACK FlyoutShield::ForegroundHook(HWINEVENTHOOK, DWORD event, HWND,
                                           LONG, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND && s_shown != nullptr) {
        s_shown->Dismiss();
    }
}

} // namespace MacishType::Windows
