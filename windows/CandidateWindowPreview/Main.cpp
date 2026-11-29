// Interactive harness for the candidate window: drives the real router
// stack (EventLoop + UIThread + CandidateWindow), the counterpart of
// macos/CandidateWindowPreview. The panel opens on launch anchored to the
// control window's bottom-left, keystrokes forward through the session's
// key gate while no text field is focused, and the candidate editor
// applies live. Scripted acceptance runs use --auto x,y with the switches
// parsed in wWinMain.

#include <windows.h>

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../Common/StringConvert.h"
#include "../MacishTypeHost/CandidateWindow.h"
#include "../MacishTypeHost/WinishCandidateWindow/WinishTheme.h"
#include "Resource.h"

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "uxtheme")

namespace {

using MacishType::keyName;
using MacishType::NavigationIntent;
using MacishType::WebKeyEvent;
using MacishType::Windows::Candidate;
using MacishType::Windows::CandidateWindow;
using MacishType::Windows::CandidateWindowConfiguration;
using MacishType::Windows::CandidateWindowDelegate;
using MacishType::Windows::CompositionExtent;
using MacishType::Windows::EventLoop;
using MacishType::Windows::HasAnyModifier;
using MacishType::Windows::Narrow;
using MacishType::Windows::NavigationDirectionFor;
using MacishType::Windows::NavigationIntentFor;
using MacishType::Windows::ResolveTheme;
using MacishType::Windows::ThemeColors;
using MacishType::Windows::ThemeMode;
using MacishType::Windows::UIThread;
using MacishType::Windows::Widen;

constexpr wchar_t c_WindowClass[] = L"MacishTypePreview";
// lParam owns a heap std::wstring posted from the loop thread.
constexpr UINT c_StatusMessage = WM_APP + 1;
constexpr UINT c_RevealMessage = WM_APP + 2;
constexpr UINT c_ThemeMessage = WM_APP + 3;
// Appearance rows and the --theme vocabulary; the index is the
// ThemeMode enumerator value.
constexpr const wchar_t *c_ThemeModeLabels[] = {L"Auto", L"Light",
                                                L"Dark"};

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
HWND g_themeCombo = nullptr;
HWND g_labelsEdit = nullptr;
HWND g_promptEdit = nullptr;
HWND g_messageEdit = nullptr;
HWND g_expandableCheck = nullptr;
HWND g_suspendCheck = nullptr;
HWND g_shiftDigitsCheck = nullptr;
HWND g_statusText = nullptr;
HFONT g_uiFont = nullptr;
HFONT g_statusFont = nullptr;
HFONT g_monoFont = nullptr;
HBRUSH g_invalidBrush = nullptr;
UINT g_shellDpi = USER_DEFAULT_SCREEN_DPI;
// Each control's placement in 96-DPI units, so a DPI change can redo the lot.
struct ControlPlacement {
    HWND control;
    int x;
    int y;
    int width;
    int height;
};
std::vector<ControlPlacement> g_placements;
HBRUSH g_shellBrush = nullptr;
HBRUSH g_fieldBrush = nullptr;
COLORREF g_shellBackground = 0;
COLORREF g_fieldBackground = 0;
COLORREF g_shellText = 0;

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
    config.indexLabelDigitsRequireShift =
        SendMessageW(g_shiftDigitsCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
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

// Auto mode's anchor is a bare caret, widened so the side placements can
// be told apart; interactive mode sends nothing, which is the path a host
// the span could not be measured on takes.
std::optional<CompositionExtent> CompositionFor(const RECT &anchor) {
    if (g_autoMode) {
        return CompositionExtent{anchor.left, anchor.left + 200};
    }
    return std::nullopt;
}

// Rebuilds the model from every control and re-shows the panel: text in
// the message field shows the message panel; otherwise the candidate set
// shows, and an empty one hides (the macOS preview's applyCandidates).
void ApplyAll() {
    // Control creation fires change notifications before the stack exists.
    if (g_loop == nullptr) {
        return;
    }
    std::wstring messageText = WindowText(g_messageEdit);
    std::vector<Candidate> candidates = ParseCandidates();
    CandidateWindowConfiguration config = ReadConfiguration();
    RECT anchor = CurrentAnchor();
    std::optional<CompositionExtent> composition = CompositionFor(anchor);
    uint32_t renderId = ++g_renderId;
    int initialHighlight =
        SendMessageW(g_suspendCheck, BM_GETCHECK, 0, 0) == BST_CHECKED ? -1
                                                                       : 0;
    if (!messageText.empty()) {
        // No delegate callback can report a message; the status line does.
        SetWindowTextW(g_statusText, (L"Message: " + messageText).c_str());
    }
    g_loop->Post([message = Narrow(messageText),
                  candidates = std::move(candidates), config, anchor,
                  composition, renderId, initialHighlight]() mutable {
        if (!message.empty()) {
            g_candidateWindow->ShowMessage(std::move(message), config,
                                           renderId);
        } else if (candidates.empty()) {
            g_candidateWindow->Hide();
            return;
        } else {
            g_candidateWindow->UpdateCandidates(std::move(candidates),
                                                initialHighlight, config,
                                                renderId);
        }
        g_candidateWindow->ShowAt(renderId, anchor, composition);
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
        if (config.handleNavigationKeys) {
            if (std::optional<NavigationIntent> intent =
                    NavigationIntentFor(event)) {
                if (auto direction = NavigationDirectionFor(intent->direction)) {
                    window->HandleNavigation(*direction, intent->wrapping);
                }
                return;
            }
            if (!HasAnyModifier(event) && keyName(event) == "Enter") {
                window->CommitSelectedCandidate();
                return;
            }
            if (!event.ctrlKey && !event.altKey && !event.metaKey &&
                keyName(event) == "Tab") {
                window->ToggleExpanded();
                return;
            }
        }
        if (config.handleIndexLabelKeys) {
            if (auto pageIndex = config.CandidateIndexFor(event)) {
                window->CommitCandidateAt(*pageIndex);
            }
        }
    });
}

// The character the active layout types for the key in the current
// keyboard state, as the text service reports it.
std::string TypedCharacter(UINT virtualKey) {
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    wchar_t buffer[8] = {};
    // Flag 0x4 leaves the kernel's dead-key state alone.
    int produced = ToUnicodeEx(virtualKey,
                               MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC),
                               keyState, buffer, ARRAYSIZE(buffer), 0x4,
                               GetKeyboardLayout(0));
    if (produced <= 0 || buffer[0] < 0x20) {
        return {};
    }
    return Narrow(std::wstring_view(buffer, static_cast<size_t>(produced)));
}

std::optional<WebKeyEvent> KeyEventFor(WPARAM virtualKey) {
    WebKeyEvent event;
    event.shiftKey = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    event.ctrlKey = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    event.altKey = (GetKeyState(VK_MENU) & 0x8000) != 0;
    switch (virtualKey) {
    case VK_UP:
        event.code = event.key = "ArrowUp";
        break;
    case VK_DOWN:
        event.code = event.key = "ArrowDown";
        break;
    case VK_LEFT:
        event.code = event.key = "ArrowLeft";
        break;
    case VK_RIGHT:
        event.code = event.key = "ArrowRight";
        break;
    case VK_PRIOR:
        event.code = event.key = "PageUp";
        break;
    case VK_NEXT:
        event.code = event.key = "PageDown";
        break;
    case VK_HOME:
        event.code = event.key = "Home";
        break;
    case VK_END:
        event.code = event.key = "End";
        break;
    case VK_RETURN:
        event.code = event.key = "Enter";
        break;
    case VK_TAB:
        event.code = event.key = "Tab";
        break;
    default:
        if (virtualKey >= '0' && virtualKey <= '9') {
            event.code = std::string("Digit") + static_cast<char>(virtualKey);
        } else if (virtualKey >= VK_NUMPAD0 && virtualKey <= VK_NUMPAD9) {
            event.code = std::string("Numpad") +
                         static_cast<char>('0' + (virtualKey - VK_NUMPAD0));
        } else if (virtualKey >= 'A' && virtualKey <= 'Z') {
            event.code = std::string("Key") + static_cast<char>(virtualKey);
        } else {
            return std::nullopt;
        }
        event.key = TypedCharacter(static_cast<UINT>(virtualKey));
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
           focus == g_promptEdit || focus == g_messageEdit;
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

// Themed controls draw their own captions and glyphs through uxtheme, which
// ignores WM_CTLCOLOR*. uxtheme exports the dark-mode entry points by ordinal
// only.
enum class PreferredAppMode { Default, AllowDark, ForceDark, ForceLight, Max };
using SetPreferredAppModeProc = PreferredAppMode(WINAPI *)(PreferredAppMode);
using AllowDarkModeForWindowProc = BOOL(WINAPI *)(HWND, BOOL);
using RefreshImmersiveColorPolicyStateProc = void(WINAPI *)();

SetPreferredAppModeProc g_setPreferredAppMode = nullptr;
AllowDarkModeForWindowProc g_allowDarkModeForWindow = nullptr;
RefreshImmersiveColorPolicyStateProc g_refreshColorPolicy = nullptr;
bool g_darkShell = false;
// Source of truth for the Appearance combo, never the reverse:
// programmatic selection fires no CBN_SELCHANGE, and the shell resolves
// its theme before the control exists.
ThemeMode g_themeMode = ThemeMode::Auto;

void EnableDarkModeSupport() {
    // Already resident: this file imports SetWindowTheme.
    HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
    if (!uxtheme) {
        return;
    }
    auto byOrdinal = [uxtheme](WORD ordinal) {
        return GetProcAddress(uxtheme, MAKEINTRESOURCEA(ordinal));
    };
    g_setPreferredAppMode =
        reinterpret_cast<SetPreferredAppModeProc>(byOrdinal(135));
    g_allowDarkModeForWindow =
        reinterpret_cast<AllowDarkModeForWindowProc>(byOrdinal(133));
    g_refreshColorPolicy =
        reinterpret_cast<RefreshImmersiveColorPolicyStateProc>(byOrdinal(104));
    if (g_setPreferredAppMode) {
        // AllowDark follows the system, so a later flip needs only a refresh.
        g_setPreferredAppMode(PreferredAppMode::AllowDark);
    }
}

// A window carries one theme class, and the DarkMode_* ones are unconditionally
// dark, so a light system needs them removed -- a null class restores the
// default. DarkMode_CFD matches edit and combo frames; DarkMode_Explorer is the
// one that darkens a scroll bar, so a scrolling edit takes it and gives up the
// frame.
void AdoptDarkModeTheme(HWND control) {
    if (g_allowDarkModeForWindow) {
        g_allowDarkModeForWindow(control, g_darkShell);
    }
    if (!g_darkShell) {
        SetWindowTheme(control, nullptr, nullptr);
        return;
    }
    wchar_t className[32] = {};
    GetClassNameW(control, className, ARRAYSIZE(className));
    bool isEdit = _wcsicmp(className, L"Edit") == 0;
    bool isCombo = _wcsicmp(className, L"ComboBox") == 0;
    constexpr LONG scrollingEdit = ES_MULTILINE | WS_VSCROLL;
    bool scrolls =
        isEdit && (GetWindowLongW(control, GWL_STYLE) & scrollingEdit) ==
                      scrollingEdit;
    SetWindowTheme(control,
                   (isEdit || isCombo) && !scrolls ? L"DarkMode_CFD"
                                                   : L"DarkMode_Explorer",
                   nullptr);
}

// A control opens its theme once and caches it, so a live switch needs each one
// told again; WM_THEMECHANGED is what makes it reopen.
BOOL CALLBACK ReadoptDarkModeTheme(HWND control, LPARAM) {
    AdoptDarkModeTheme(control);
    SendMessageW(control, WM_THEMECHANGED, 0, 0);
    return TRUE;
}

int Scaled(int value) {
    return MulDiv(value, g_shellDpi, USER_DEFAULT_SCREEN_DPI);
}

ThemeMode ThemeModeAt(LRESULT index) {
    bool valid = index >= 0 &&
                 index < static_cast<LRESULT>(ARRAYSIZE(c_ThemeModeLabels));
    return valid ? static_cast<ThemeMode>(index) : ThemeMode::Auto;
}

HWND MakeControl(const wchar_t *type, const wchar_t *text, DWORD style,
                 int x, int y, int width, int height) {
    HWND control = CreateWindowExW(
        0, type, text, WS_CHILD | WS_VISIBLE | style, Scaled(x), Scaled(y),
        Scaled(width), Scaled(height), g_window, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    g_placements.push_back({control, x, y, width, height});
    // A fresh control already carries the light theme; only dark is applied
    // here, and a later flip goes through ApplyShellTheme's walk.
    if (g_darkShell) {
        AdoptDarkModeTheme(control);
    }
    return control;
}

void LayoutControls() {
    for (const ControlPlacement &placement : g_placements) {
        SetWindowPos(placement.control, nullptr, Scaled(placement.x),
                     Scaled(placement.y), Scaled(placement.width),
                     Scaled(placement.height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
}

void BuildFonts() {
    DeleteObject(g_uiFont);
    DeleteObject(g_monoFont);
    DeleteObject(g_statusFont);
    NONCLIENTMETRICSW metrics = {sizeof(metrics)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics),
                               &metrics, 0, g_shellDpi);
    g_uiFont = CreateFontIndirectW(&metrics.lfMessageFont);
    EnumChildWindows(
        g_window,
        [](HWND child, LPARAM font) -> BOOL {
            SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), FALSE);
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
                 reinterpret_cast<WPARAM>(g_monoFont), FALSE);

    // The status line sits a size below the rest of the chrome.
    LOGFONTW statusLogFont = metrics.lfMessageFont;
    statusLogFont.lfHeight = MulDiv(statusLogFont.lfHeight, 6, 7);
    g_statusFont = CreateFontIndirectW(&statusLogFont);
    SendMessageW(g_statusText, WM_SETFONT,
                 reinterpret_cast<WPARAM>(g_statusFont), FALSE);
}

// Selects the size by exact text, adding it when the list lacks it. A size
// that is not positive is ignored, since ReadConfiguration would draw 14.
void SelectFontSize(int size) {
    if (size <= 0) {
        return;
    }
    std::wstring text = std::to_wstring(size);
    LRESULT index =
        SendMessageW(g_fontSizeCombo, CB_FINDSTRINGEXACT,
                     static_cast<WPARAM>(-1),
                     reinterpret_cast<LPARAM>(text.c_str()));
    if (index == CB_ERR) {
        index = SendMessageW(g_fontSizeCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(text.c_str()));
    }
    SendMessageW(g_fontSizeCombo, CB_SETCURSEL, static_cast<WPARAM>(index),
                 0);
}

void CreateControls(const wchar_t *initialCandidates) {
    MakeControl(L"STATIC", L"Candidates:", 0, 12, 10, 292, 16);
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

    MakeControl(L"STATIC", L"Appearance:", 0, 314, 30, 82, 16);
    g_themeCombo = MakeControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 400, 26,
                               74, 90);
    for (const wchar_t *label : c_ThemeModeLabels) {
        SendMessageW(g_themeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(label));
    }
    SendMessageW(g_themeCombo, CB_SETCURSEL,
                 static_cast<WPARAM>(g_themeMode), 0);

    MakeControl(L"STATIC", L"Font size:", 0, 314, 62, 82, 16);
    g_fontSizeCombo = MakeControl(L"COMBOBOX", L"",
                                  CBS_DROPDOWNLIST | WS_VSCROLL, 400, 58, 74,
                                  220);
    for (const wchar_t *size :
         {L"8", L"12", L"14", L"16", L"18", L"20", L"24", L"28", L"36"}) {
        SendMessageW(g_fontSizeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(size));
    }
    SelectFontSize(14);

    MakeControl(L"STATIC", L"Page size:", 0, 314, 94, 82, 16);
    g_pageSizeCombo = MakeControl(L"COMBOBOX", L"",
                                  CBS_DROPDOWNLIST | WS_VSCROLL, 400, 90, 74,
                                  220);
    for (int size = 1; size <= 11; size++) {
        SendMessageW(g_pageSizeCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(
                         std::to_wstring(size).c_str()));
    }
    SendMessageW(g_pageSizeCombo, CB_SETCURSEL, 8, 0);

    MakeControl(L"STATIC", L"Index labels:", 0, 314, 126, 82, 16);
    g_labelsEdit = MakeControl(L"EDIT", L"123456789", WS_BORDER, 400, 122,
                               74, 22);

    g_expandableCheck = MakeControl(L"BUTTON", L"Expandable",
                                    BS_AUTOCHECKBOX, 314, 152, 140, 20);
    SendMessageW(g_expandableCheck, BM_SETCHECK, BST_CHECKED, 0);

    g_suspendCheck = MakeControl(L"BUTTON", L"Suspend highlight",
                                 BS_AUTOCHECKBOX, 314, 176, 140, 20);

    g_shiftDigitsCheck = MakeControl(L"BUTTON", L"Shift-gated digit labels",
                                     BS_AUTOCHECKBOX, 314, 200, 160, 20);

    MakeControl(L"STATIC", L"Prompt:", 0, 314, 228, 160, 16);
    g_promptEdit = MakeControl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 314,
                               246, 160, 22);

    // Any text here shows the message panel in place of the candidates.
    MakeControl(L"STATIC", L"Message:", 0, 314, 274, 160, 16);
    g_messageEdit = MakeControl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL,
                                314, 292, 160, 22);

    // An etched rule turns the trailing line into a status bar instead of
    // stray blank space. It must precede the status control: the scripts
    // read the last-created static as the event log.
    MakeControl(L"STATIC", L"", SS_ETCHEDHORZ, 0, 331, 486, 2);
    g_statusText = MakeControl(L"STATIC", L"No delegate callbacks yet", 0, 12,
                               336, 462, 15);

    BuildFonts();
    UpdateEditHint();
}

// Scripted runs pin the anchor, so there is nothing to follow.
void ReanchorPanel() {
    if (g_autoMode || g_renderId == 0) {
        return;
    }
    RECT anchor = CurrentAnchor();
    std::optional<CompositionExtent> composition = CompositionFor(anchor);
    uint32_t renderId = g_renderId;
    g_loop->Post([anchor, composition, renderId]() {
        g_candidateWindow->ShowAt(renderId, anchor, composition);
    });
}

COLORREF ToColorRef(const D2D1_COLOR_F &color) {
    return RGB(static_cast<BYTE>(color.r * 255.0f + 0.5f),
               static_cast<BYTE>(color.g * 255.0f + 0.5f),
               static_cast<BYTE>(color.b * 255.0f + 0.5f));
}

void ResetBrush(HBRUSH &brush, COLORREF color) {
    DeleteObject(brush);
    brush = CreateSolidBrush(color);
}

// The shell's chrome does not follow the system theme on its own: GetSysColor
// stays at its light values whatever the setting is, and the caption only
// darkens when DWM is told to. Dark shades come from the panel's own tokens, so
// that the two windows keep sitting at the same depth as those are retuned.
void ApplyShellTheme() {
    ThemeColors theme = ResolveTheme(g_themeMode);
    g_darkShell = !theme.isLight;
    g_shellBackground = theme.isLight ? GetSysColor(COLOR_BTNFACE)
                                      : ToColorRef(theme.panelFill);
    g_shellText = theme.isLight ? GetSysColor(COLOR_BTNTEXT)
                                : ToColorRef(theme.textPrimary);
    g_fieldBackground =
        theme.isLight ? GetSysColor(COLOR_WINDOW) : RGB(0x3B, 0x3B, 0x3B);
    ResetBrush(g_shellBrush, g_shellBackground);
    ResetBrush(g_fieldBrush, g_fieldBackground);
    SetClassLongPtrW(g_window, GCLP_HBRBACKGROUND,
                     reinterpret_cast<LONG_PTR>(g_shellBrush));

    BOOL useDarkCaption = g_darkShell;
    DwmSetWindowAttribute(g_window, DWMWA_USE_IMMERSIVE_DARK_MODE,
                          &useDarkCaption, sizeof(useDarkCaption));
    if (g_setPreferredAppMode) {
        // AllowDark follows the system, so a forced mode has to pin the
        // policy too: uxtheme-painted parts (the editor's scroll bar)
        // resolve against it rather than against our brushes.
        PreferredAppMode appMode = PreferredAppMode::AllowDark;
        if (g_themeMode != ThemeMode::Auto) {
            appMode = g_darkShell ? PreferredAppMode::ForceDark
                                  : PreferredAppMode::ForceLight;
        }
        g_setPreferredAppMode(appMode);
    }
    if (g_refreshColorPolicy) {
        g_refreshColorPolicy();
    }
    AdoptDarkModeTheme(g_window);
    EnumChildWindows(g_window, ReadoptDarkModeTheme, 0);
    RedrawWindow(g_window, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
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
            if (control == g_themeCombo) {
                g_themeMode = ThemeModeAt(
                    SendMessageW(g_themeCombo, CB_GETCURSEL, 0, 0));
                // Posted, not called: CBN_SELCHANGE arrives while the
                // dropdown is still up, and re-theming would re-enter it.
                PostMessageW(g_window, c_ThemeMessage, 0, 0);
                // Same queue as ReanchorPanel's ShowAt, so the override
                // lands before the re-show reads it.
                g_loop->Post([mode = g_themeMode]() {
                    g_candidateWindow->SetThemeOverride(mode);
                });
                // Same-generation re-show: the panel recolors without
                // resetting expansion, page, or selection.
                ReanchorPanel();
                return 0;
            }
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
    // The dark theme only reaches an edit control's frame; its fill still comes
    // from here.
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        if (reinterpret_cast<HWND>(lparam) == g_labelsEdit &&
            !IsValidIndexLabels(WindowText(g_labelsEdit))) {
            SetBkColor(dc, RGB(255, 200, 200));
            return reinterpret_cast<LRESULT>(g_invalidBrush);
        }
        // The dark theme reaches an input control's frame but not its fill.
        bool onForm = message == WM_CTLCOLORSTATIC;
        SetTextColor(dc, g_shellText);
        SetBkColor(dc, onForm ? g_shellBackground : g_fieldBackground);
        return reinterpret_cast<LRESULT>(onForm ? g_shellBrush : g_fieldBrush);
    }
    // Per-Monitor V2 rescales the frame but not the client area, and it does
    // not apply the suggested rect either -- both are the window's job.
    case WM_DPICHANGED: {
        g_shellDpi = HIWORD(wparam);
        const RECT *suggested = reinterpret_cast<const RECT *>(lparam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutControls();
        BuildFonts();
        RedrawWindow(window, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        // The panel resolves its scale from the anchor's monitor each render.
        ReanchorPanel();
        return 0;
    }
    // ImmersiveColorSet also fires for accent-only changes, and more than once
    // per toggle; the shell uses no accent color, so only a light/dark flip is
    // worth re-theming twenty controls for.
    case WM_SETTINGCHANGE: {
        if (lparam == 0 || wcscmp(reinterpret_cast<const wchar_t *>(lparam),
                                  L"ImmersiveColorSet") != 0) {
            break;
        }
        // Resolved through the chosen mode: a forced light/dark compares
        // equal to what is already applied, so a system flip is ignored.
        bool isDarkNow = !ResolveTheme(g_themeMode).isLight;
        if (isDarkNow != g_darkShell) {
            ApplyShellTheme();
        }
        break;
    }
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
        ReanchorPanel();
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
    case c_ThemeMessage:
        ApplyShellTheme();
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

HICON LoadAppIcon(HINSTANCE instance, int widthMetric, int heightMetric) {
    return static_cast<HICON>(
        LoadImageW(instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                   GetSystemMetrics(widthMetric),
                   GetSystemMetrics(heightMetric), 0));
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine,
                    int showCommand) {
    // Has to precede any window: controls theme themselves on creation.
    EnableDarkModeSupport();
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
    // Parsed before the window exists: ApplyShellTheme reads the mode
    // when it themes the frame, ahead of any control.
    if (const wchar_t *theme = argValue(L"--theme ")) {
        std::wstring token = argToken(theme);
        for (size_t index = 0; index < ARRAYSIZE(c_ThemeModeLabels); index++) {
            if (_wcsicmp(token.c_str(), c_ThemeModeLabels[index]) == 0) {
                g_themeMode = static_cast<ThemeMode>(index);
                break;
            }
        }
    }

    // Both sizes have to be set: without them the taskbar falls back to the
    // executable's resource through LoadIcon, which only ever yields the small
    // icon and then centers it in the larger button instead of scaling.
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = c_WindowClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.hIcon = LoadAppIcon(instance, SM_CXICON, SM_CYICON);
    windowClass.hIconSm = LoadAppIcon(instance, SM_CXSMICON, SM_CYSMICON);
    RegisterClassExW(&windowClass);
    g_invalidBrush = CreateSolidBrush(RGB(255, 200, 200));

    // Keep the window narrow enough that its drop shadow cannot reach the
    // scanners' capture region while it sits pinned at the corner.
    constexpr DWORD windowStyle =
        WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
    // Scripted runs pin the control window to the corner so it can never
    // drift into a scanner's capture area.
    int windowX = g_autoMode ? 0 : CW_USEDEFAULT;
    int windowY = g_autoMode ? 0 : CW_USEDEFAULT;
    g_window = CreateWindowExW(0, c_WindowClass, L"CandidateWindow Preview",
                              windowStyle, windowX, windowY, 0, 0, nullptr,
                              nullptr, instance, nullptr);
    // The DPI is only knowable once the window has landed on a monitor.
    g_shellDpi = GetDpiForWindow(g_window);
    RECT bounds = {0, 0, Scaled(486), Scaled(356)};
    AdjustWindowRectExForDpi(&bounds, windowStyle, FALSE, 0, g_shellDpi);
    SetWindowPos(g_window, nullptr, 0, 0, bounds.right - bounds.left,
                 bounds.bottom - bounds.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ApplyShellTheme();

    bool autoExpanded = false;
    // Interactive runs open on a fresh random set; scripted runs need the
    // fixed set their assertions are written against.
    std::wstring randomCandidates;
    const wchar_t *initialCandidates = c_DefaultCandidates;
    if (!g_autoMode) {
        randomCandidates = RandomCandidateText();
        initialCandidates = randomCandidates.c_str();
    }
    if (g_autoMode) {
        if (argValue(L"--short")) {
            initialCandidates = c_ShortCandidates;
        }
        if (const wchar_t *fill = argValue(L"--fill ")) {
            g_fillCount = _wtoi(fill);
        }
        if (const wchar_t *language = argValue(L"--uilang ")) {
            // Process-wide: the panel loads its strings on the UI thread,
            // the prompt on the loop thread.
            std::wstring list = argToken(language) + L'\0';
            SetProcessPreferredUILanguages(MUI_LANGUAGE_NAME, list.c_str(),
                                           nullptr);
        }
        autoExpanded = argValue(L"--expanded") != nullptr;
    }
    CreateControls(initialCandidates);
    if (g_autoMode) {
        if (const wchar_t *font = argValue(L"--font ")) {
            SelectFontSize(_wtoi(font));
        }
        if (argValue(L"--no-expandable")) {
            SendMessageW(g_expandableCheck, BM_SETCHECK, BST_UNCHECKED, 0);
        }
        if (argValue(L"--suspend")) {
            SendMessageW(g_suspendCheck, BM_SETCHECK, BST_CHECKED, 0);
        }
        if (argValue(L"--shift-digits")) {
            SendMessageW(g_shiftDigitsCheck, BM_SETCHECK, BST_CHECKED, 0);
        }
        if (const wchar_t *message = argValue(L"--message ")) {
            SetWindowTextW(g_messageEdit, argToken(message).c_str());
        }
        if (const wchar_t *labels = argValue(L"--labels ")) {
            SetWindowTextW(g_labelsEdit, argToken(labels).c_str());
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
    g_candidateWindow->SetThemeOverride(g_themeMode);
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
