#include "WinishPanel.h"

#include <windowsx.h>

#include <algorithm>

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeCandidateWindow";

// Layout constants in 96-DPI units, scaled at paint time.
constexpr int c_PaddingX = 10;
constexpr int c_PaddingY = 6;
constexpr int c_RowHeight = 26;
constexpr int c_MinWidth = 120;

int Scaled(int value, UINT dpi) {
    return MulDiv(value, static_cast<int>(dpi), 96);
}

} // namespace

WinishPanel::WinishPanel(ClickSink onClick) : _onClick(std::move(onClick)) {}

WinishPanel::~WinishPanel() {
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA, 0);
        DestroyWindow(_window);
    }
    if (_font != nullptr) {
        DeleteObject(_font);
    }
}

void WinishPanel::Show(Snapshot snapshot) {
    EnsureWindow();
    if (_window == nullptr) {
        return;
    }
    _snapshot = std::move(snapshot);
    if (_snapshot.rows.empty()) {
        Hide();
        return;
    }

    HDC dc = GetDC(_window);
    SIZE size = Measure(dc);
    ReleaseDC(_window, dc);

    const RECT &anchor = _snapshot.anchor;
    HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    int x = std::clamp<int>(anchor.left, info.rcWork.left,
                            std::max<int>(info.rcWork.left,
                                          info.rcWork.right - size.cx));
    int y = anchor.bottom + 2;
    if (y + size.cy > info.rcWork.bottom) {
        y = anchor.top - 2 - size.cy;
        if (y < info.rcWork.top) {
            y = info.rcWork.bottom - size.cy;
        }
    }

    SetWindowPos(_window, HWND_TOPMOST, x, y, size.cx, size.cy,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(_window, nullptr, TRUE);
}

void WinishPanel::Hide() {
    if (_window != nullptr) {
        ShowWindow(_window, SW_HIDE);
    }
}

HFONT WinishPanel::RowFont(UINT dpi) {
    if (_font == nullptr || _fontDpi != dpi ||
        _fontSize != _snapshot.fontSize) {
        if (_font != nullptr) {
            DeleteObject(_font);
        }
        _fontSize = _snapshot.fontSize;
        LOGFONTW font = {};
        font.lfHeight = -Scaled(_fontSize, dpi);
        font.lfWeight = FW_NORMAL;
        font.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(font.lfFaceName, L"Segoe UI");
        _font = CreateFontIndirectW(&font);
        _fontDpi = dpi;
    }
    return _font;
}

void WinishPanel::EnsureWindow() {
    if (_window != nullptr) {
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &WinishPanel::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_WindowClass;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground =
            reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        RegisterClassW(&windowClass);
        registered = true;
    }
    _window = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        c_WindowClass, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(this));
    }
}

SIZE WinishPanel::Measure(HDC dc) {
    UINT dpi = GetDpiForWindow(_window);
    HGDIOBJ previous = SelectObject(dc, RowFont(dpi));
    int widest = Scaled(c_MinWidth, dpi);
    for (const std::wstring &line : _snapshot.rows) {
        SIZE extent = {};
        GetTextExtentPoint32W(dc, line.c_str(),
                              static_cast<int>(line.size()), &extent);
        widest = std::max(widest, static_cast<int>(extent.cx));
    }
    SelectObject(dc, previous);
    SIZE size;
    size.cx = widest + 2 * Scaled(c_PaddingX, dpi);
    size.cy =
        static_cast<LONG>(_snapshot.rows.size()) * Scaled(c_RowHeight, dpi) +
        2 * Scaled(c_PaddingY, dpi);
    return size;
}

int WinishPanel::ItemAtPoint(POINT client) const {
    if (_window == nullptr || _rowHeight <= 0) {
        return -1;
    }
    UINT dpi = GetDpiForWindow(_window);
    int index = (client.y - Scaled(c_PaddingY, dpi)) / _rowHeight;
    if (index < 0 || index >= static_cast<int>(_snapshot.rows.size())) {
        return -1;
    }
    return index;
}

void WinishPanel::Paint(HDC dc) {
    RECT client;
    GetClientRect(_window, &client);
    UINT dpi = GetDpiForWindow(_window);
    _rowHeight = Scaled(c_RowHeight, dpi);

    FillRect(dc, &client, reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));
    HGDIOBJ previousFont = SelectObject(dc, RowFont(dpi));
    SetBkMode(dc, TRANSPARENT);

    int y = Scaled(c_PaddingY, dpi);
    for (size_t i = 0; i < _snapshot.rows.size(); i++) {
        RECT row = {client.left, y, client.right, y + _rowHeight};
        bool highlighted = static_cast<int>(i) == _snapshot.highlight;
        if (highlighted) {
            // System-owned cached brush; never DeleteObject it.
            FillRect(dc, &row, GetSysColorBrush(COLOR_HIGHLIGHT));
        }
        SetTextColor(dc, GetSysColor(highlighted ? COLOR_HIGHLIGHTTEXT
                                                 : COLOR_WINDOWTEXT));
        const std::wstring &line = _snapshot.rows[i];
        RECT textRect = row;
        textRect.left += Scaled(c_PaddingX, dpi);
        textRect.right -= Scaled(c_PaddingX, dpi);
        DrawTextW(dc, line.c_str(), static_cast<int>(line.size()),
                  &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        y += _rowHeight;
    }
    SelectObject(dc, previousFont);
}

LRESULT CALLBACK WinishPanel::WindowProc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam) {
    auto *self = reinterpret_cast<WinishPanel *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        if (self != nullptr) {
            self->Paint(dc);
        }
        EndPaint(window, &paint);
        return 0;
    }
    // Never steal focus from the composition target.
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONUP: {
        if (self != nullptr && self->_onClick) {
            POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            int index = self->ItemAtPoint(point);
            if (index >= 0) {
                self->_onClick(index, self->_snapshot.generation);
            }
        }
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace MacishType::Windows
