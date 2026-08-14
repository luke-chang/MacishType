// Style-iteration harness for the candidate panel: drives WinishPanel
// directly with hand-built snapshots — no router, no engine, no pipe. The
// main thread doubles as the panel's UI thread. Counterpart of
// macos/CandidateWindowPreview (which drives the real router; here keyboard
// navigation lives in the session layer, so only the view is exercised).

#include <windows.h>

#include <windowsx.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "../MacishTypeHost/WinishCandidateWindow/WinishPanel.h"

namespace {

using MacishType::Windows::WinishPanel;

constexpr wchar_t c_WindowClass[] = L"MacishTypePreview";

constexpr int c_IdCandidates = 100;
constexpr int c_IdCaretHost = 101;
constexpr int c_IdFontSize = 102;
constexpr int c_IdHighlight = 103;
constexpr int c_IdShow = 104;
constexpr int c_IdHide = 105;
constexpr int c_IdStatus = 106;
constexpr int c_IdTheme = 107;
constexpr int c_IdPageCount = 108;
constexpr int c_IdHoverRow = 109;
constexpr int c_IdPressedRow = 110;

HWND g_window = nullptr;
HWND g_candidatesEdit = nullptr;
HWND g_caretHostEdit = nullptr;
HWND g_fontSizeCombo = nullptr;
HWND g_highlightEdit = nullptr;
HWND g_statusText = nullptr;
HWND g_themeCombo = nullptr;
HWND g_pageCountEdit = nullptr;
HWND g_hoverRowEdit = nullptr;
HWND g_pressedRowEdit = nullptr;
// Simulated router state so the footer paging buttons and dots are
// playable without the loop side.
int g_activePage = 0;
// Scripted acceptance mode (--auto x,y): show immediately, anchored to a
// fixed screen point instead of the caret host.
bool g_autoMode = false;
POINT g_autoAnchor = {};
// Live mode: once shown, every control change re-shows immediately.
bool g_panelShown = false;
std::unique_ptr<WinishPanel> g_panel;
uint64_t g_generation = 0;

// One candidate per line; an optional annotation follows the first tab.
constexpr wchar_t c_DefaultCandidates[] =
    L"和\r\n何\tㄏㄜˊ\r\n合\r\n河\r\n核\r\n盒\r\n橫看成嶺側成峰\r\n禾\r\n褐\r\n"
    L"賀\r\n荷\r\n盍\r\n閡\r\n涸\r\n闔\r\n貉\r\n";

std::wstring WindowText(HWND window) {
    int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<size_t>(length), L'\0');
    if (length > 0) {
        GetWindowTextW(window, text.data(), length + 1);
    }
    return text;
}

void SetStatus(const std::wstring &text) {
    SetWindowTextW(g_statusText, text.c_str());
}

// The caret-host edit control provides a live caret rectangle, in physical
// screen pixels, exactly like the TIP's measured anchor.
RECT CaretAnchor() {
    DWORD selectionEnd = 0;
    SendMessageW(g_caretHostEdit, EM_GETSEL, 0,
                 reinterpret_cast<LPARAM>(&selectionEnd));
    LRESULT packed = SendMessageW(g_caretHostEdit, EM_POSFROMCHAR,
                                  selectionEnd, 0);
    POINT client;
    if (packed == -1) {
        // Past-the-end index: fall back to the control origin.
        client = {2, 2};
    } else {
        client = {GET_X_LPARAM(packed), GET_Y_LPARAM(packed)};
    }

    HFONT font = reinterpret_cast<HFONT>(
        SendMessageW(g_caretHostEdit, WM_GETFONT, 0, 0));
    int lineHeight = 16;
    if (HDC dc = GetDC(g_caretHostEdit)) {
        HGDIOBJ previous = SelectObject(dc, font);
        TEXTMETRICW metrics = {};
        if (GetTextMetricsW(dc, &metrics)) {
            lineHeight = metrics.tmHeight;
        }
        SelectObject(dc, previous);
        ReleaseDC(g_caretHostEdit, dc);
    }

    POINT topLeft = client;
    ClientToScreen(g_caretHostEdit, &topLeft);
    return {topLeft.x, topLeft.y, topLeft.x + 1, topLeft.y + lineHeight};
}

WinishPanel::Snapshot BuildSnapshot() {
    WinishPanel::Snapshot snapshot;

    std::wstring raw = WindowText(g_candidatesEdit);
    std::vector<WinishPanel::Row> candidates;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find(L"\r\n", start);
        std::wstring line = raw.substr(
            start, end == std::wstring::npos ? std::wstring::npos
                                             : end - start);
        if (!line.empty()) {
            WinishPanel::Row row;
            size_t tab = line.find(L'\t');
            row.text = tab == std::wstring::npos ? line : line.substr(0, tab);
            if (tab != std::wstring::npos) {
                row.annotation = line.substr(tab + 1);
            }
            candidates.push_back(std::move(row));
        }
        if (end == std::wstring::npos) {
            break;
        }
        start = end + 2;
    }

    // Slice the simulated page the way the loop side would; a short last
    // page keeps the fullest page's height via rowSlots.
    size_t pageStart = static_cast<size_t>(g_activePage) * 9;
    if (pageStart >= candidates.size()) {
        pageStart = 0;
        g_activePage = 0;
    }
    size_t pageEnd = std::min(candidates.size(), pageStart + 9);
    for (size_t i = pageStart; i < pageEnd; i++) {
        candidates[i].label =
            static_cast<wchar_t>(L'1' + (i - pageStart));
        snapshot.rows.push_back(std::move(candidates[i]));
    }
    snapshot.rowSlots =
        static_cast<int>(std::min<size_t>(candidates.size(), 9));

    snapshot.highlight = _wtoi(WindowText(g_highlightEdit).c_str());
    if (snapshot.highlight >= static_cast<int>(snapshot.rows.size())) {
        snapshot.highlight = -1;
    }
    snapshot.fontSize = _wtoi(WindowText(g_fontSizeCombo).c_str());
    if (snapshot.fontSize <= 0) {
        snapshot.fontSize = 14;
    }
    snapshot.pageCount = _wtoi(WindowText(g_pageCountEdit).c_str());
    if (snapshot.pageCount < 1) {
        snapshot.pageCount = 1;
    }
    if (g_activePage >= snapshot.pageCount) {
        g_activePage = snapshot.pageCount - 1;
    }
    snapshot.activePage = g_activePage;
    snapshot.forcedHoverRow = _wtoi(WindowText(g_hoverRowEdit).c_str());
    snapshot.forcedPressedRow =
        _wtoi(WindowText(g_pressedRowEdit).c_str());
    switch (SendMessageW(g_themeCombo, CB_GETCURSEL, 0, 0)) {
    case 1:
        snapshot.themeMode = MacishType::Windows::ThemeMode::Light;
        break;
    case 2:
        snapshot.themeMode = MacishType::Windows::ThemeMode::Dark;
        break;
    default:
        snapshot.themeMode = MacishType::Windows::ThemeMode::Auto;
        break;
    }
    snapshot.anchor =
        g_autoMode ? RECT{g_autoAnchor.x, g_autoAnchor.y,
                          g_autoAnchor.x + 1, g_autoAnchor.y + 20}
                   : CaretAnchor();
    // Callers bump g_generation when the candidate set changes; paging
    // within a set keeps it (that is what lets the width stick).
    snapshot.generation = g_generation;
    return snapshot;
}

void EnsurePanel() {
    if (g_panel != nullptr) {
        return;
    }
    // Main thread is the UI thread: the sink may touch controls directly.
    // Paging clicks adjust a simulated router page so the dots and the
    // disabled states are playable end to end.
    g_panel = std::make_unique<WinishPanel>(
        [](MacishType::Windows::PanelClick kind, int pageIndex,
           uint64_t generation) {
            const wchar_t *name = L"candidate";
            switch (kind) {
            case MacishType::Windows::PanelClick::PagePrevious: {
                name = L"page-previous";
                int pages = std::max(
                    1, _wtoi(WindowText(g_pageCountEdit).c_str()));
                g_activePage = (g_activePage + pages - 1) % pages;
                g_panel->Show(BuildSnapshot());
                break;
            }
            case MacishType::Windows::PanelClick::PageNext: {
                name = L"page-next";
                int pages = std::max(
                    1, _wtoi(WindowText(g_pageCountEdit).c_str()));
                g_activePage = (g_activePage + 1) % pages;
                g_panel->Show(BuildSnapshot());
                break;
            }
            case MacishType::Windows::PanelClick::ToggleExpand:
                name = L"toggle-expand";
                break;
            default:
                break;
            }
            SetStatus(std::wstring(L"clicked ") + name + L" row " +
                      std::to_wstring(pageIndex) + L" (generation " +
                      std::to_wstring(generation) + L")");
        });
}

HWND MakeControl(const wchar_t *type, const wchar_t *text, DWORD style,
                 int x, int y, int width, int height, int id) {
    return CreateWindowExW(
        0, type, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
        g_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
}

void CreateControls() {
    MakeControl(L"STATIC", L"Candidates (one per line, annotation after a tab):",
                0, 12, 10, 480, 18, 0);
    g_candidatesEdit = MakeControl(
        L"EDIT", c_DefaultCandidates,
        WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL, 12, 30, 300,
        200, c_IdCandidates);

    MakeControl(L"STATIC", L"Font size:", 0, 330, 30, 70, 18, 0);
    g_fontSizeCombo = MakeControl(L"COMBOBOX", L"",
                                  CBS_DROPDOWNLIST | WS_VSCROLL, 400, 26, 70,
                                  120, c_IdFontSize);
    for (const wchar_t *size : {L"14", L"18", L"20"}) {
        SendMessageW(g_fontSizeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(size));
    }
    SendMessageW(g_fontSizeCombo, CB_SETCURSEL, 0, 0);

    MakeControl(L"STATIC", L"Highlight row:", 0, 330, 60, 70, 18, 0);
    g_highlightEdit = MakeControl(L"EDIT", L"0", WS_BORDER | ES_NUMBER, 400,
                                  56, 70, 22, c_IdHighlight);

    MakeControl(L"STATIC", L"Theme:", 0, 330, 90, 70, 18, 0);
    g_themeCombo = MakeControl(L"COMBOBOX", L"",
                               CBS_DROPDOWNLIST | WS_VSCROLL, 400, 86, 70,
                               120, c_IdTheme);
    for (const wchar_t *mode : {L"Auto", L"Light", L"Dark"}) {
        SendMessageW(g_themeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(mode));
    }
    SendMessageW(g_themeCombo, CB_SETCURSEL, 0, 0);

    MakeControl(L"STATIC", L"Page count:", 0, 330, 120, 70, 18, 0);
    g_pageCountEdit = MakeControl(L"EDIT", L"3", WS_BORDER | ES_NUMBER, 400,
                                  116, 70, 22, c_IdPageCount);

    MakeControl(L"STATIC", L"Hover row:", 0, 330, 150, 70, 18, 0);
    g_hoverRowEdit = MakeControl(L"EDIT", L"-1", WS_BORDER, 400, 146, 70,
                                 22, c_IdHoverRow);

    MakeControl(L"STATIC", L"Pressed row:", 0, 330, 180, 70, 18, 0);
    g_pressedRowEdit = MakeControl(L"EDIT", L"-1", WS_BORDER, 400, 176, 70,
                                   22, c_IdPressedRow);

    MakeControl(L"BUTTON", L"Show", BS_DEFPUSHBUTTON, 330, 212, 68, 26,
                c_IdShow);
    MakeControl(L"BUTTON", L"Hide", 0, 404, 212, 68, 26, c_IdHide);

    MakeControl(L"STATIC", L"Caret host (panel anchors to this caret):", 0,
                12, 244, 480, 18, 0);
    g_caretHostEdit = MakeControl(L"EDIT", L"這是測試",
                                  WS_BORDER | ES_AUTOHSCROLL, 12, 264, 458,
                                  24, c_IdCaretHost);

    g_statusText = MakeControl(L"STATIC", L"", 0, 12, 300, 458, 18,
                               c_IdStatus);

    HFONT gui = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    EnumChildWindows(
        g_window,
        [](HWND child, LPARAM font) -> BOOL {
            SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), TRUE);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(gui));
}

LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam) {
    switch (message) {
    case WM_COMMAND: {
        WORD id = LOWORD(wparam);
        WORD code = HIWORD(wparam);
        switch (id) {
        case c_IdShow:
            EnsurePanel();
            // Focus the caret host so the anchor tracks a live caret and
            // the no-activate invariant is observable right away.
            SetFocus(g_caretHostEdit);
            ++g_generation;
            g_panel->Show(BuildSnapshot());
            g_panelShown = true;
            SetStatus(L"shown (generation " + std::to_wstring(g_generation) +
                      L")");
            return 0;
        case c_IdHide:
            if (g_panel != nullptr) {
                g_panel->Hide();
                g_panelShown = false;
                SetStatus(L"hidden");
            }
            return 0;
        default:
            // Live refresh: any edit or combo change re-shows the panel
            // with the new snapshot while it is up. Control changes count
            // as a new candidate set (the sticky width resets).
            if (g_panelShown && g_panel != nullptr &&
                (code == EN_CHANGE || code == CBN_SELCHANGE)) {
                ++g_generation;
                g_panel->Show(BuildSnapshot());
            }
            break;
        }
        break;
    }
    case WM_DESTROY:
        g_panel.reset();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine,
                    int showCommand) {
    bool autoShort = false;
    bool autoDark = false;
    int autoFont = 0;
    if (commandLine != nullptr) {
        const wchar_t *found = wcsstr(commandLine, L"--auto ");
        if (found != nullptr &&
            swscanf_s(found + 7, L"%ld,%ld", &g_autoAnchor.x,
                      &g_autoAnchor.y) == 2) {
            g_autoMode = true;
        }
        autoShort = wcsstr(commandLine, L"--short") != nullptr;
        autoDark = wcsstr(commandLine, L"--dark") != nullptr;
        const wchar_t *font = wcsstr(commandLine, L"--font ");
        if (font != nullptr) {
            autoFont = _wtoi(font + 7);
        }
    }
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = c_WindowClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground =
        reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassW(&windowClass);

    RECT bounds = {0, 0, 500, 340};
    AdjustWindowRectEx(&bounds, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME, FALSE,
                       0);
    // Scripted runs pin the control window to the corner so it can never
    // drift into a scanner's capture area.
    int windowX = g_autoMode ? 0 : CW_USEDEFAULT;
    int windowY = g_autoMode ? 0 : CW_USEDEFAULT;
    g_window = CreateWindowExW(
        0, c_WindowClass, L"CandidateWindow Preview",
        (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX),
        windowX, windowY, bounds.right - bounds.left,
        bounds.bottom - bounds.top, nullptr, nullptr, instance, nullptr);
    CreateControls();
    ShowWindow(g_window, showCommand);
    if (g_autoMode) {
        if (autoShort) {
            // The original's baseline case: single characters, minimum
            // column width, no annotations.
            SetWindowTextW(g_candidatesEdit,
                           L"和\r\n何\r\n合\r\n河\r\n核\r\n盒\r\n禾\r\n褐"
                           L"\r\n賀\r\n");
        }
        if (autoDark) {
            SendMessageW(g_themeCombo, CB_SETCURSEL, 2, 0);
        }
        ++g_generation;
        if (autoFont == 18) {
            SendMessageW(g_fontSizeCombo, CB_SETCURSEL, 1, 0);
        } else if (autoFont == 20) {
            SendMessageW(g_fontSizeCombo, CB_SETCURSEL, 2, 0);
        }
        PWSTR line = GetCommandLineW();
        auto applyRowArg = [line](const wchar_t *name, HWND edit) {
            const wchar_t *found = wcsstr(line, name);
            if (found != nullptr) {
                SetWindowTextW(
                    edit,
                    std::to_wstring(_wtoi(found + wcslen(name))).c_str());
            }
        };
        applyRowArg(L"--hover ", g_hoverRowEdit);
        applyRowArg(L"--pressed ", g_pressedRowEdit);
        EnsurePanel();
        g_panel->Show(BuildSnapshot());
        g_panelShown = true;
    }

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(g_window, &message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
