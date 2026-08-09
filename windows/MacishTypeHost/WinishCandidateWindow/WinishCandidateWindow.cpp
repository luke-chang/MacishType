#include "WinishCandidateWindow.h"

#include <windowsx.h>

#include <algorithm>
#include <functional>

#include "../../Common/StringConvert.h"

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

// UI-thread half: a TOPMOST, never-activated popup rendering the latest
// snapshot. Stateless beyond that snapshot — hit-tests report the
// page-relative index and the snapshot's generation back to the loop
// thread, which owns the interpretation.
class WinishCandidateView {
public:
    struct Snapshot {
        // Pre-formatted display lines: measured and painted verbatim.
        std::vector<std::wstring> rows;
        int highlight = -1; // page-relative
        RECT anchor = {};
        uint64_t generation = 0;
        int fontSize = 16;
    };
    using ClickSink = std::function<void(int pageIndex, uint64_t generation)>;

    explicit WinishCandidateView(ClickSink onClick)
        : _onClick(std::move(onClick)) {}

    ~WinishCandidateView() {
        if (_window != nullptr) {
            SetWindowLongPtrW(_window, GWLP_USERDATA, 0);
            DestroyWindow(_window);
        }
        if (_font != nullptr) {
            DeleteObject(_font);
        }
    }

    // Shows (or updates) the panel anchored below the snapshot's anchor;
    // clamps to the work area and flips above when there is no room.
    void Show(Snapshot snapshot) {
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

    void Hide() {
        if (_window != nullptr) {
            ShowWindow(_window, SW_HIDE);
        }
    }

private:
    HFONT RowFont(UINT dpi) {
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

    void EnsureWindow() {
        if (_window != nullptr) {
            return;
        }
        static bool registered = false;
        if (!registered) {
            WNDCLASSW windowClass = {};
            windowClass.lpfnWndProc = &WinishCandidateView::WindowProc;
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

    SIZE Measure(HDC dc) {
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

    int ItemAtPoint(POINT client) const {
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

    void Paint(HDC dc) {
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

    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam) {
        auto *self = reinterpret_cast<WinishCandidateView *>(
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

    ClickSink _onClick;
    HWND _window = nullptr;
    Snapshot _snapshot;
    HFONT _font = nullptr;
    UINT _fontDpi = 0;
    int _fontSize = 0;
    int _rowHeight = 0; // computed at paint DPI
};

WinishCandidateWindow::~WinishCandidateWindow() {
    if (_view != nullptr && owner != nullptr) {
        // Posted destruction: FIFO guarantees every snapshot closure that
        // references the view has run before the delete does.
        WinishCandidateView *view = _view;
        owner->Ui()->Post([view]() { delete view; });
    }
}

size_t WinishCandidateWindow::PageSize() const {
    return static_cast<size_t>(std::max(owner->Configuration().pageSize, 1));
}

void WinishCandidateWindow::EnsureView() {
    if (_view != nullptr) {
        return;
    }
    EventLoop *loop = owner->Loop();
    CandidateWindow *router = owner;
    // The click sink runs on the UI thread: only marshal, never touch the
    // model there. The router validates the generation on arrival.
    _view = new WinishCandidateView(
        [loop, router](int pageIndex, uint64_t generation) {
            loop->Post([router, pageIndex, generation]() {
                router->ViewClicked(pageIndex, generation);
            });
        });
}

void WinishCandidateWindow::PushSnapshot() {
    EnsureView();
    const CandidateWindowConfiguration &config = owner->Configuration();
    WinishCandidateView::Snapshot snapshot;
    size_t pageEnd =
        std::min(_pageStart + PageSize(), candidates.size());
    snapshot.rows.reserve(pageEnd - _pageStart);
    for (size_t i = _pageStart; i < pageEnd; i++) {
        std::wstring line;
        size_t slot = i - _pageStart;
        if (slot < config.indexLabels.size()) {
            // Labels are ASCII printable by contract: widen directly.
            line += static_cast<wchar_t>(config.indexLabels[slot]);
            line += L".  ";
        }
        line += Widen(candidates[i].text);
        if (!candidates[i].annotation.empty()) {
            line += L"  ";
            line += Widen(candidates[i].annotation);
        }
        snapshot.rows.push_back(std::move(line));
    }
    snapshot.highlight =
        HasSelection() && static_cast<size_t>(selectedIndex) >= _pageStart &&
                static_cast<size_t>(selectedIndex) < pageEnd
            ? static_cast<int>(selectedIndex - _pageStart)
            : -1;
    snapshot.anchor = owner->LastAnchor();
    snapshot.generation = owner->Generation();
    snapshot.fontSize = config.fontSize;
    WinishCandidateView *view = _view;
    owner->Ui()->Post([view, snapshot = std::move(snapshot)]() mutable {
        view->Show(std::move(snapshot));
    });
}

void WinishCandidateWindow::UpdateCandidates(std::vector<Candidate> items,
                                             int initialHighlight) {
    // Model only: the display cycle completes when the TIP's forward
    // arrives (ShowAt repaints, HideAt hides) — one paint per key.
    candidates = std::move(items);
    if (candidates.empty()) {
        selectedIndex = -1;
        _pageStart = 0;
        return;
    }
    selectedIndex = std::clamp(initialHighlight, 0,
                               static_cast<int>(candidates.size()) - 1);
    _pageStart = (static_cast<size_t>(selectedIndex) / PageSize()) * PageSize();
}

void WinishCandidateWindow::ShowNear(const RECT &anchor) {
    (void)anchor; // the snapshot reads the owner's stored anchor
    _shown = true;
    PushSnapshot();
}

void WinishCandidateWindow::Hide() {
    _shown = false;
    if (_view != nullptr) {
        WinishCandidateView *view = _view;
        owner->Ui()->Post([view]() { view->Hide(); });
    }
}

void WinishCandidateWindow::HandleNavigation(NavigationDirection direction,
                                             bool wrapping) {
    (void)wrapping;
    if (candidates.empty()) {
        return;
    }
    size_t pageSize = PageSize();
    size_t lastIndex = candidates.size() - 1;
    size_t selected =
        HasSelection() ? static_cast<size_t>(selectedIndex) : 0;
    switch (direction) {
    case NavigationDirection::Down:
        selected = std::min(selected + 1, lastIndex);
        if (selected >= _pageStart + pageSize) {
            _pageStart += pageSize;
        }
        break;
    case NavigationDirection::Up:
        if (selected > 0) {
            selected--;
        }
        if (selected < _pageStart) {
            _pageStart -= std::min(_pageStart, pageSize);
        }
        break;
    case NavigationDirection::Right:
    case NavigationDirection::PageDown:
    case NavigationDirection::PageForward:
        if (_pageStart + pageSize <= lastIndex) {
            _pageStart += pageSize;
            selected = _pageStart;
        }
        break;
    case NavigationDirection::Left:
    case NavigationDirection::PageUp:
    case NavigationDirection::PageBackward:
        _pageStart -= std::min(_pageStart, pageSize);
        selected = _pageStart;
        break;
    case NavigationDirection::Home:
        _pageStart = 0;
        selected = 0;
        break;
    case NavigationDirection::End:
        selected = lastIndex;
        _pageStart = (lastIndex / pageSize) * pageSize;
        break;
    default:
        return;
    }
    selectedIndex = static_cast<int>(selected);
    NotifySelectionChanged();
    if (_shown) {
        PushSnapshot();
    }
}

void WinishCandidateWindow::CommitSelectedCandidate() {
    if (!HasSelection()) {
        CandidateWindowDelegate *delegate =
            owner != nullptr ? owner->Delegate() : nullptr;
        if (delegate != nullptr) {
            delegate->CandidateConfirmed(nullptr, -1);
        }
        return;
    }
    ConfirmAt(selectedIndex);
}

void WinishCandidateWindow::CommitCandidateAt(int pageIndex) {
    if (pageIndex < 0) {
        return;
    }
    size_t absolute = _pageStart + static_cast<size_t>(pageIndex);
    if (absolute >= candidates.size()) {
        // A label past the short last page is eaten, not typed.
        return;
    }
    ConfirmAt(static_cast<int>(absolute));
}

} // namespace MacishType::Windows
