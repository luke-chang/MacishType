#include "CandidateWindow.h"

#include <windowsx.h>

#include <algorithm>

#include "Trace.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeCandidateWindow";

// Layout constants in 96-DPI units, scaled at paint time.
constexpr int c_PaddingX = 10;
constexpr int c_PaddingY = 6;
constexpr int c_RowHeight = 26;
constexpr int c_FontSize = 16;
constexpr int c_MinWidth = 120;

int Scaled(int value, UINT dpi) {
    return MulDiv(value, static_cast<int>(dpi), 96);
}

HFONT RowFont(UINT dpi) {
    LOGFONTW font = {};
    font.lfHeight = -Scaled(c_FontSize, dpi);
    font.lfWeight = FW_NORMAL;
    font.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(font.lfFaceName, L"Segoe UI");
    return CreateFontIndirectW(&font);
}

} // namespace

CandidateWindow::CandidateWindow(ClickHandler onClick)
    : _onClick(std::move(onClick)) {}

CandidateWindow::~CandidateWindow() {
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA, 0);
        DestroyWindow(_window);
    }
}

void CandidateWindow::EnsureWindow() {
    if (_window != nullptr) {
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &CandidateWindow::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_WindowClass;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground =
            reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        RegisterClassW(&windowClass);
        registered = true;
    }
    _window = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c_WindowClass,
        L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(this));
    }
}

bool CandidateWindow::Visible() const {
    return _window != nullptr && IsWindowVisible(_window);
}

SIZE CandidateWindow::Measure(HDC dc) const {
    UINT dpi = GetDpiForWindow(_window);
    HFONT font = RowFont(dpi);
    HGDIOBJ previous = SelectObject(dc, font);
    int widest = Scaled(c_MinWidth, dpi);
    for (const Item &item : _items) {
        std::wstring line = item.label + L".  " + item.text;
        if (!item.annotation.empty()) {
            line += L"  " + item.annotation;
        }
        SIZE extent = {};
        GetTextExtentPoint32W(dc, line.c_str(),
                              static_cast<int>(line.size()), &extent);
        widest = std::max(widest, static_cast<int>(extent.cx));
    }
    SelectObject(dc, previous);
    DeleteObject(font);
    SIZE size;
    size.cx = widest + 2 * Scaled(c_PaddingX, dpi);
    size.cy = static_cast<LONG>(_items.size()) * Scaled(c_RowHeight, dpi) +
              2 * Scaled(c_PaddingY, dpi);
    return size;
}

void CandidateWindow::Show(const std::vector<Item> &items, int highlight,
                           bool hasPrev, bool hasNext, const RECT &anchor) {
    EnsureWindow();
    if (_window == nullptr) {
        return;
    }
    _items = items;
    _highlight = highlight;
    _hasPrev = hasPrev;
    _hasNext = hasNext;
    if (_items.empty()) {
        Hide();
        return;
    }

    HDC dc = GetDC(_window);
    SIZE size = Measure(dc);
    ReleaseDC(_window, dc);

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

void CandidateWindow::Hide() {
    if (_window != nullptr) {
        ShowWindow(_window, SW_HIDE);
    }
}

int CandidateWindow::ItemAtPoint(POINT client) const {
    if (_window == nullptr || _rowHeight <= 0) {
        return -1;
    }
    UINT dpi = GetDpiForWindow(_window);
    int index = (client.y - Scaled(c_PaddingY, dpi)) / _rowHeight;
    if (index < 0 || index >= static_cast<int>(_items.size())) {
        return -1;
    }
    return index;
}

void CandidateWindow::Paint(HDC dc) {
    RECT client;
    GetClientRect(_window, &client);
    UINT dpi = GetDpiForWindow(_window);
    _rowHeight = Scaled(c_RowHeight, dpi);

    FillRect(dc, &client, reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));
    HFONT font = RowFont(dpi);
    HGDIOBJ previousFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);

    int y = Scaled(c_PaddingY, dpi);
    for (size_t i = 0; i < _items.size(); i++) {
        RECT row = {client.left, y, client.right, y + _rowHeight};
        bool highlighted = static_cast<int>(i) == _highlight;
        if (highlighted) {
            HBRUSH brush = CreateSolidBrush(GetSysColor(COLOR_HIGHLIGHT));
            FillRect(dc, &row, brush);
            DeleteObject(brush);
        }
        SetTextColor(dc, GetSysColor(highlighted ? COLOR_HIGHLIGHTTEXT
                                                 : COLOR_WINDOWTEXT));
        std::wstring line = _items[i].label + L".  " + _items[i].text;
        if (!_items[i].annotation.empty()) {
            line += L"  " + _items[i].annotation;
        }
        RECT textRect = row;
        textRect.left += Scaled(c_PaddingX, dpi);
        textRect.right -= Scaled(c_PaddingX, dpi);
        DrawTextW(dc, line.c_str(), static_cast<int>(line.size()), &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        y += _rowHeight;
    }
    SelectObject(dc, previousFont);
    DeleteObject(font);
}

LRESULT CALLBACK CandidateWindow::WindowProc(HWND window, UINT message,
                                             WPARAM wparam, LPARAM lparam) {
    auto *self = reinterpret_cast<CandidateWindow *>(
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
                self->_onClick(index);
            }
        }
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace MacishType::Windows
