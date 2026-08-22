// Interactive harness for the candidate window: drives the real router
// stack (EventLoop + UIThread + CandidateWindow), the counterpart of
// macos/CandidateWindowPreview. The panel opens on launch anchored to the
// control window's bottom-left, keystrokes forward through the session's
// key gate while no text field is focused, and the candidate editor
// applies live. Scripted acceptance runs use --auto x,y with the switches
// parsed in wWinMain.

#include <windows.h>

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../Common/StringConvert.h"
#include "../MacishTypeHost/CandidateWindow.h"

#pragma comment(lib, "dwmapi")

namespace {

using MacishType::Windows::Candidate;
using MacishType::Windows::CandidateWindow;
using MacishType::Windows::CandidateWindowConfiguration;
using MacishType::Windows::CandidateWindowDelegate;
using MacishType::Windows::EventLoop;
using MacishType::Windows::HasAnyModifier;
using MacishType::Windows::Narrow;
using MacishType::Windows::UIThread;
using MacishType::Windows::WebKeyEvent;
using MacishType::Windows::Widen;

constexpr wchar_t c_WindowClass[] = L"MacishTypePreview";
// lParam owns a heap std::wstring posted from the loop thread.
constexpr UINT c_StatusMessage = WM_APP + 1;
constexpr UINT c_RevealMessage = WM_APP + 2;

// Space-separated candidates; an optional annotation follows a `|`. The
// scripted sets are fixed: the seven-character entry sets the panel width
// the scanners assert, and the annotated one drives the radical tooltip.
constexpr wchar_t c_DefaultCandidates[] =
    L"一 二|三四五 三 四 五 六 七八九十一二三 八 九 十 一一 一二 一三 一四 "
    L"一五 一六";
constexpr wchar_t c_ShortCandidates[] = L"一 二 三 四 五 六 七 八 九";

HWND g_window = nullptr;
HWND g_candidatesEdit = nullptr;
HWND g_editHint = nullptr;
HWND g_fontSizeCombo = nullptr;
HWND g_pageSizeCombo = nullptr;
HWND g_labelsEdit = nullptr;
HWND g_promptEdit = nullptr;
HWND g_expandableCheck = nullptr;
HWND g_suspendCheck = nullptr;
HWND g_statusText = nullptr;
HFONT g_uiFont = nullptr;
HFONT g_statusFont = nullptr;
HFONT g_monoFont = nullptr;
HBRUSH g_invalidBrush = nullptr;

std::unique_ptr<EventLoop> g_loop;
std::unique_ptr<UIThread> g_uiThread;
// Loop-thread object: every call marshals through g_loop->Post.
std::unique_ptr<CandidateWindow> g_candidateWindow;
std::thread g_loopThread;
std::atomic<bool> g_loopQuit{false};

uint32_t g_renderId = 0;
// Scripted acceptance mode (--auto x,y): a fixed screen anchor instead of
// the live window-relative one.
bool g_autoMode = false;
POINT g_autoAnchor = {};
int g_fillCount = 0;

std::wstring WindowText(HWND window) {
    int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<size_t>(length), L'\0');
    if (length > 0) {
        GetWindowTextW(window, text.data(), length + 1);
    }
    return text;
}

std::vector<Candidate> ParseCandidates() {
    std::wstring raw = WindowText(g_candidatesEdit);
    std::vector<Candidate> candidates;
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && iswspace(raw[i])) {
            i++;
        }
        size_t begin = i;
        while (i < raw.size() && !iswspace(raw[i])) {
            i++;
        }
        if (i == begin) {
            break;
        }
        std::wstring token = raw.substr(begin, i - begin);
        // The first `|` splits text from annotation; later ones stay
        // inside the annotation. Empty text skips the token.
        size_t bar = token.find(L'|');
        std::wstring text =
            bar == std::wstring::npos ? token : token.substr(0, bar);
        if (text.empty()) {
            continue;
        }
        std::wstring annotation =
            bar == std::wstring::npos ? L"" : token.substr(bar + 1);
        candidates.push_back({Narrow(text), Narrow(annotation)});
    }
    while (static_cast<int>(candidates.size()) < g_fillCount) {
        candidates.push_back({"一", ""});
    }
    return candidates;
}

// Labels address candidates uniquely: ASCII printable, no duplicates.
// Space is the exception the contract carves out: it reserves a blank slot
// instead of naming a key, so it addresses nothing and may repeat.
bool IsValidIndexLabels(const std::wstring &labels) {
    bool seen[128] = {};
    for (wchar_t ch : labels) {
        if (ch < L' ' || ch > L'~') {
            return false;
        }
        if (ch == L' ') {
            continue;
        }
        if (seen[ch]) {
            return false;
        }
        seen[ch] = true;
    }
    return true;
}

CandidateWindowConfiguration ReadConfiguration() {
    CandidateWindowConfiguration config;
    std::wstring labels = WindowText(g_labelsEdit);
    // Invalid intermediate input applies empty labels, matching the
    // red-tinted field, instead of committing an ambiguous set.
    config.indexLabels = IsValidIndexLabels(labels) ? Narrow(labels) : "";
    int pageSize = _wtoi(WindowText(g_pageSizeCombo).c_str());
    config.pageSize = pageSize > 0 ? pageSize : 9;
    int fontSize = _wtoi(WindowText(g_fontSizeCombo).c_str());
    config.fontSize = fontSize > 0 ? fontSize : 14;
    config.expandable =
        SendMessageW(g_expandableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    config.prompt = Narrow(WindowText(g_promptEdit));
    return config;
}

RECT CurrentAnchor() {
    if (g_autoMode) {
        return {g_autoAnchor.x, g_autoAnchor.y, g_autoAnchor.x + 1,
                g_autoAnchor.y + 20};
    }
    // The whole window is the composition rect: the panel opens below it
    // and flips to above it when the work area below runs out, instead of
    // covering the controls. The extended frame bounds are the visible
    // edges; GetWindowRect would include the invisible border band and
    // misalign the panel's left edge.
    RECT window = {};
    if (FAILED(DwmGetWindowAttribute(g_window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                     &window, sizeof(window)))) {
        GetWindowRect(g_window, &window);
    }
    return window;
}

// Rebuilds the model from every control and re-shows the panel; an empty
// candidate set hides it (the macOS preview's applyCandidates).
void ApplyAll() {
    // Control creation fires change notifications before the stack exists.
    if (g_loop == nullptr) {
        return;
    }
    std::vector<Candidate> candidates = ParseCandidates();
    CandidateWindowConfiguration config = ReadConfiguration();
    RECT anchor = CurrentAnchor();
    uint32_t renderId = ++g_renderId;
    int initialHighlight =
        SendMessageW(g_suspendCheck, BM_GETCHECK, 0, 0) == BST_CHECKED ? -1
                                                                       : 0;
    g_loop->Post([candidates = std::move(candidates), config, anchor,
                  renderId, initialHighlight]() mutable {
        if (candidates.empty()) {
            g_candidateWindow->Hide();
            return;
        }
        g_candidateWindow->UpdateCandidates(std::move(candidates),
                                            initialHighlight, config,
                                            renderId);
        g_candidateWindow->ShowAt(renderId, anchor);
    });
}

// Mirrors EngineSession's key gate so the preview exercises the exact
// session semantics: navigation, Enter commit, Tab toggle, index labels.
void ForwardKey(const WebKeyEvent &event) {
    g_loop->Post([event]() {
        CandidateWindow *window = g_candidateWindow.get();
        if (!window->HasCandidates()) {
            return;
        }
        const CandidateWindowConfiguration &config = window->Configuration();
        bool modified = HasAnyModifier(event);
        if (config.handleNavigationKeys) {
            if (auto direction = config.NavigationFor(event)) {
                window->HandleNavigation(*direction, true);
                return;
            }
            if (!modified &&
                (event.code == "Enter" || event.code == "NumpadEnter")) {
                window->CommitSelectedCandidate();
                return;
            }
            if (!event.ctrlKey && !event.altKey && !event.metaKey &&
                event.code == "Tab") {
                window->ToggleExpanded();
                return;
            }
        }
        if (config.handleIndexLabelKeys && !modified) {
            if (auto pageIndex = config.CandidateIndexFor(event.key)) {
                window->CommitCandidateAt(*pageIndex);
            }
        }
    });
}

std::optional<WebKeyEvent> KeyEventFor(WPARAM virtualKey) {
    WebKeyEvent event;
    event.shiftKey = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    event.ctrlKey = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    event.altKey = (GetKeyState(VK_MENU) & 0x8000) != 0;
    switch (virtualKey) {
    case VK_UP:
        event.code = "ArrowUp";
        break;
    case VK_DOWN:
        event.code = "ArrowDown";
        break;
    case VK_LEFT:
        event.code = "ArrowLeft";
        break;
    case VK_RIGHT:
        event.code = "ArrowRight";
        break;
    case VK_PRIOR:
        event.code = "PageUp";
        break;
    case VK_NEXT:
        event.code = "PageDown";
        break;
    case VK_HOME:
        event.code = "Home";
        break;
    case VK_END:
        event.code = "End";
        break;
    case VK_RETURN:
        event.code = "Enter";
        break;
    case VK_TAB:
        event.code = "Tab";
        break;
    default:
        if (virtualKey >= '0' && virtualKey <= '9') {
            event.key = std::string(1, static_cast<char>(virtualKey));
        } else if (virtualKey >= VK_NUMPAD0 && virtualKey <= VK_NUMPAD9) {
            event.key = std::string(
                1, static_cast<char>('0' + virtualKey - VK_NUMPAD0));
        } else if (virtualKey >= 'A' && virtualKey <= 'Z') {
            // Custom index labels may be letters; unmodified keys read
            // lowercase.
            event.key = std::string(
                1, static_cast<char>('a' + virtualKey - 'A'));
        } else {
            return std::nullopt;
        }
        break;
    }
    return event;
}

std::wstring DescribeEvent(const wchar_t *verb, const Candidate *candidate,
                           int absoluteIndex) {
    if (candidate == nullptr) {
        return std::wstring(verb) + L": <none>";
    }
    std::wstring annotation =
        candidate->annotation.empty() ? L"nil" : Widen(candidate->annotation);
    return std::wstring(verb) + L": " + Widen(candidate->text) + L" [" +
           std::to_wstring(absoluteIndex) + L"] (annotation: " + annotation +
           L")";
}

// Delegate call-outs arrive on the loop thread; marshal the text over.
class PreviewDelegate : public CandidateWindowDelegate {
public:
    void CandidateConfirmed(const Candidate *candidate,
                            int absoluteIndex) override {
        Report(DescribeEvent(L"candidateConfirmed", candidate, absoluteIndex));
    }
    void CandidateSelectionChanged(const Candidate &candidate,
                                   int absoluteIndex) override {
        // Mirrors the macOS preview: a selection appearing clears the
        // suspend option (BM_SETCHECK fires no BN_CLICKED, so no
        // re-publish).
        PostMessageW(g_window, c_RevealMessage, 0, 0);
        Report(DescribeEvent(L"candidateSelectionChanged", &candidate,
                             absoluteIndex));
    }

private:
    void Report(std::wstring text) {
        auto *heap = new std::wstring(std::move(text));
        if (!PostMessageW(g_window, c_StatusMessage, 0,
                          reinterpret_cast<LPARAM>(heap))) {
            delete heap;
        }
    }
};

PreviewDelegate g_delegate;

std::wstring RandomCandidateText() {
    static std::mt19937 generator{std::random_device{}()};
    constexpr wchar_t digits[] = L"一二三四五六七八九十";
    auto randomWord = [&](int maxLength) {
        std::uniform_int_distribution<int> lengthDist(1, maxLength);
        std::uniform_int_distribution<int> charDist(0, 9);
        int length = lengthDist(generator);
        std::wstring word;
        for (int i = 0; i < length; i++) {
            word += digits[charDist(generator)];
        }
        return word;
    };
    std::uniform_int_distribution<int> countDist(8, 20);
    std::uniform_int_distribution<int> annotationDie(0, 2);
    int count = countDist(generator);
    std::wstring text;
    for (int i = 0; i < count; i++) {
        if (!text.empty()) {
            text += L' ';
        }
        text += randomWord(8);
        // A third carry an annotation so the radical tooltip is testable
        // on a random set.
        if (annotationDie(generator) == 0) {
            text += L'|' + randomWord(3);
        }
    }
    return text;
}

void RandomizeCandidates() {
    // A multiline edit sends no EN_CHANGE for WM_SETTEXT, so the new set
    // has to be applied here.
    SetWindowTextW(g_candidatesEdit, RandomCandidateText().c_str());
    ApplyAll();
}

bool IsEditingText() {
    HWND focus = GetFocus();
    return focus == g_candidatesEdit || focus == g_labelsEdit ||
           focus == g_promptEdit;
}

void UpdateEditHint() {
    SetWindowTextW(g_editHint, IsEditingText()
                                   ? L"• Press Tab/Enter/Esc to escape"
                                   : L"• Press Ctrl+L to edit candidates");
}

void FocusEditor() {
    SetFocus(g_candidatesEdit);
    SendMessageW(g_candidatesEdit, EM_SETSEL, 0, -1);
}

HWND MakeControl(const wchar_t *type, const wchar_t *text, DWORD style,
                 int x, int y, int width, int height) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, x, y,
                           width, height, g_window, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

void CreateControls(const wchar_t *initialCandidates) {
    MakeControl(L"STATIC", L"Candidates:", 0, 12, 10, 292, 16);
    // The editor's bottom edge lines up with the last control in the
    // right-hand column.
    g_candidatesEdit = MakeControl(
        L"EDIT", initialCandidates,
        WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL, 12, 30, 292,
        152);
    // The hint lines keep to the left column: a box crossing into the
    // right-hand column overlaps siblings, which smear on repaint.
    g_editHint = MakeControl(L"STATIC", L"", 0, 12, 190, 292, 16);
    MakeControl(L"STATIC", L"• Press Ctrl+R to randomize candidates", 0, 12,
                207, 292, 16);
    MakeControl(L"STATIC", L"• Separate candidates with spaces", 0, 12, 224,
                292, 16);
    MakeControl(L"STATIC", L"• Format: text|annotation (annotation optional)",
                0, 12, 241, 292, 16);

    MakeControl(L"STATIC", L"Font size:", 0, 314, 30, 82, 16);
    g_fontSizeCombo = MakeControl(L"COMBOBOX", L"",
                                  CBS_DROPDOWNLIST | WS_VSCROLL, 400, 26, 74,
                                  140);
    for (const wchar_t *size : {L"14", L"16", L"18", L"20"}) {
        SendMessageW(g_fontSizeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(size));
    }
    SendMessageW(g_fontSizeCombo, CB_SETCURSEL, 0, 0);

    MakeControl(L"STATIC", L"Page size:", 0, 314, 62, 82, 16);
    g_pageSizeCombo = MakeControl(L"COMBOBOX", L"",
                                  CBS_DROPDOWNLIST | WS_VSCROLL, 400, 58, 74,
                                  220);
    for (int size = 1; size <= 11; size++) {
        SendMessageW(g_pageSizeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(
                         std::to_wstring(size).c_str()));
    }
    SendMessageW(g_pageSizeCombo, CB_SETCURSEL, 8, 0);

    MakeControl(L"STATIC", L"Index labels:", 0, 314, 94, 82, 16);
    g_labelsEdit = MakeControl(L"EDIT", L"123456789", WS_BORDER, 400, 90, 74,
                               22);

    g_expandableCheck = MakeControl(L"BUTTON", L"Expandable",
                                    BS_AUTOCHECKBOX, 314, 120, 140, 20);
    SendMessageW(g_expandableCheck, BM_SETCHECK, BST_CHECKED, 0);

    g_suspendCheck = MakeControl(L"BUTTON", L"Suspend highlight",
                                 BS_AUTOCHECKBOX, 314, 144, 140, 20);

    MakeControl(L"STATIC", L"Prompt:", 0, 314, 172, 160, 16);
    g_promptEdit = MakeControl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 314,
                               190, 160, 22);

    MakeControl(L"STATIC", L"Light/dark follows the system theme.", 0, 314,
                220, 160, 32);

    // An etched rule turns the trailing line into a status bar instead of
    // stray blank space. It must precede the status control: the scripts
    // read the last-created static as the event log.
    MakeControl(L"STATIC", L"", SS_ETCHEDHORZ, 0, 261, 486, 2);
    g_statusText = MakeControl(L"STATIC", L"No delegate callbacks yet", 0, 12,
                               266, 462, 15);

    NONCLIENTMETRICSW metrics = {sizeof(metrics)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics,
                          0);
    g_uiFont = CreateFontIndirectW(&metrics.lfMessageFont);
    EnumChildWindows(
        g_window,
        [](HWND child, LPARAM font) -> BOOL {
            SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), TRUE);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(g_uiFont));
    // Monospace in the editor keeps space-separated tokens legible. The
    // face carries no CJK, so Han characters fall back to the system UI
    // face — which is full-width anyway, so they still line up.
    LOGFONTW monoLogFont = metrics.lfMessageFont;
    monoLogFont.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    wcsncpy_s(monoLogFont.lfFaceName, L"Consolas", _TRUNCATE);
    g_monoFont = CreateFontIndirectW(&monoLogFont);
    SendMessageW(g_candidatesEdit, WM_SETFONT,
                 reinterpret_cast<WPARAM>(g_monoFont), TRUE);

    // The status line sits a size below the rest of the chrome.
    LOGFONTW statusLogFont = metrics.lfMessageFont;
    statusLogFont.lfHeight = MulDiv(statusLogFont.lfHeight, 6, 7);
    g_statusFont = CreateFontIndirectW(&statusLogFont);
    SendMessageW(g_statusText, WM_SETFONT,
                 reinterpret_cast<WPARAM>(g_statusFont), TRUE);
    UpdateEditHint();
}

LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam) {
    switch (message) {
    case WM_COMMAND: {
        HWND control = reinterpret_cast<HWND>(lparam);
        switch (HIWORD(wparam)) {
        case EN_CHANGE:
            if (control == g_labelsEdit) {
                // Repaint picks up the validity tint.
                InvalidateRect(g_labelsEdit, nullptr, TRUE);
            }
            ApplyAll();
            return 0;
        case CBN_SELCHANGE:
        case BN_CLICKED:
            ApplyAll();
            return 0;
        case EN_SETFOCUS:
        case EN_KILLFOCUS:
            UpdateEditHint();
            break;
        default:
            break;
        }
        break;
    }
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lparam) == g_labelsEdit &&
            !IsValidIndexLabels(WindowText(g_labelsEdit))) {
            SetBkColor(reinterpret_cast<HDC>(wparam), RGB(255, 200, 200));
            return reinterpret_cast<LRESULT>(g_invalidBrush);
        }
        break;
    case WM_LBUTTONDOWN:
        // A click on the window background releases the text focus.
        SetFocus(window);
        break;
    case WM_ACTIVATE:
        // Regaining the window never restores an editing session (the
        // macOS preview unfocuses on resign-key).
        if (LOWORD(wparam) != WA_INACTIVE) {
            SetFocus(window);
        }
        break;
    case WM_EXITSIZEMOVE:
        // The panel follows the window once the drag settles.
        if (!g_autoMode && g_renderId > 0) {
            RECT anchor = CurrentAnchor();
            uint32_t renderId = g_renderId;
            g_loop->Post([anchor, renderId]() {
                g_candidateWindow->ShowAt(renderId, anchor);
            });
        }
        return 0;
    case c_StatusMessage: {
        auto *text = reinterpret_cast<std::wstring *>(lparam);
        SetWindowTextW(g_statusText, text->c_str());
        OutputDebugStringW((*text + L"\n").c_str());
        delete text;
        return 0;
    }
    case c_RevealMessage:
        SendMessageW(g_suspendCheck, BM_SETCHECK, BST_UNCHECKED, 0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

// App-level key interception (the macOS preview's local key monitor):
// shortcuts first, then text-editing escapes, then the session gate.
bool HandleGlobalKey(const MSG &message) {
    if (message.message != WM_KEYDOWN) {
        return false;
    }
    WPARAM virtualKey = message.wParam;
    bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (control && virtualKey == 'L') {
        FocusEditor();
        return true;
    }
    if (control && virtualKey == 'R') {
        RandomizeCandidates();
        return true;
    }
    if (IsEditingText()) {
        if (virtualKey == VK_ESCAPE || virtualKey == VK_RETURN ||
            virtualKey == VK_TAB) {
            SetFocus(g_window);
            return true;
        }
        return false;
    }
    if (auto event = KeyEventFor(virtualKey)) {
        ForwardKey(*event);
        return true;
    }
    return false;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine,
                    int showCommand) {
    // Returns the text right after the named switch, or nullptr; a
    // value-less flag reads as a presence check.
    auto argValue = [commandLine](const wchar_t *name) -> const wchar_t * {
        const wchar_t *found =
            commandLine != nullptr ? wcsstr(commandLine, name) : nullptr;
        return found != nullptr ? found + wcslen(name) : nullptr;
    };
    auto argToken = [](const wchar_t *value) {
        std::wstring token(value);
        size_t space = token.find(L' ');
        if (space != std::wstring::npos) {
            token.resize(space);
        }
        return token;
    };
    if (const wchar_t *anchor = argValue(L"--auto ")) {
        g_autoMode = swscanf_s(anchor, L"%ld,%ld", &g_autoAnchor.x,
                               &g_autoAnchor.y) == 2;
    }

    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = c_WindowClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassW(&windowClass);
    g_invalidBrush = CreateSolidBrush(RGB(255, 200, 200));

    // Keep the window narrow enough that its drop shadow cannot reach the
    // scanners' capture region while it sits pinned at the corner.
    RECT bounds = {0, 0, 486, 286};
    AdjustWindowRectEx(&bounds, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME, FALSE,
                       0);
    // Scripted runs pin the control window to the corner so it can never
    // drift into a scanner's capture area.
    int windowX = g_autoMode ? 0 : CW_USEDEFAULT;
    int windowY = g_autoMode ? 0 : CW_USEDEFAULT;
    g_window = CreateWindowExW(
        0, c_WindowClass, L"CandidateWindow Preview",
        (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX), windowX,
        windowY, bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, instance, nullptr);

    bool autoExpanded = false;
    // Interactive runs open on a fresh random set; scripted runs need the
    // fixed set their assertions are written against.
    std::wstring randomCandidates;
    const wchar_t *initialCandidates = c_DefaultCandidates;
    if (!g_autoMode) {
        randomCandidates = RandomCandidateText();
        initialCandidates = randomCandidates.c_str();
    }
    std::wstring uiLanguage;
    if (g_autoMode) {
        if (argValue(L"--short")) {
            initialCandidates = c_ShortCandidates;
        }
        if (const wchar_t *fill = argValue(L"--fill ")) {
            g_fillCount = _wtoi(fill);
        }
        if (const wchar_t *language = argValue(L"--uilang ")) {
            uiLanguage = argToken(language);
        }
        autoExpanded = argValue(L"--expanded") != nullptr;
    }
    CreateControls(initialCandidates);
    if (g_autoMode) {
        if (const wchar_t *font = argValue(L"--font ")) {
            SendMessageW(g_fontSizeCombo, CB_SELECTSTRING,
                         static_cast<WPARAM>(-1),
                         reinterpret_cast<LPARAM>(
                             std::to_wstring(_wtoi(font)).c_str()));
        }
        if (argValue(L"--no-expandable")) {
            SendMessageW(g_expandableCheck, BM_SETCHECK, BST_UNCHECKED, 0);
        }
        if (argValue(L"--suspend")) {
            SendMessageW(g_suspendCheck, BM_SETCHECK, BST_CHECKED, 0);
        }
    }
    ShowWindow(g_window, showCommand);

    g_loop = std::make_unique<EventLoop>();
    g_uiThread = std::make_unique<UIThread>();
    g_candidateWindow =
        std::make_unique<CandidateWindow>(g_loop.get(), g_uiThread.get());
    // Safe on the main thread: the loop is not running yet.
    g_candidateWindow->SetDelegate(&g_delegate);
    // The panel rides the preview window's z-order instead of floating
    // topmost over other apps.
    g_candidateWindow->SetOwnerWindow(g_window);
    if (!uiLanguage.empty()) {
        // String lookup is per-thread; the panel loads on the UI thread.
        g_uiThread->Post([list = uiLanguage + L'\0']() {
            SetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, list.c_str(),
                                          nullptr);
        });
    }
    g_loopThread = std::thread([]() {
        while (!g_loopQuit.load()) {
            g_loop->RunOnce(std::chrono::milliseconds(50));
        }
    });

    SetFocus(g_window);
    ApplyAll();
    if (autoExpanded) {
        g_loop->Post([]() { g_candidateWindow->ToggleExpanded(); });
    }

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (HandleGlobalKey(message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    g_loopQuit.store(true);
    g_loop->Post([]() {});
    g_loopThread.join();
    // No loop concurrency past this point; teardown posts the view
    // deletion to the UI thread, which drains before joining.
    g_candidateWindow.reset();
    g_uiThread.reset();
    g_loop.reset();
    return 0;
}
