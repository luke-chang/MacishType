#include "App.h"

#include <shellapi.h>

#include <algorithm>

#include "MacishType/TableFile.h"

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/HostConnection.h"
#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"
#include "../Common/SettingsWatch.h"
#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/FluentWindow.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/NavigationView.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Core/Application.h"
#include "../MacishTypeUI/Platform/ResourceBitmap.h"
#include "CtrlShiftOption.h"
#include "NotificationCheck.h"
#include "SettingsMonitor.h"
#include "Resource.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeSettings";
constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeSettings";
// In epx.
constexpr SIZE c_WindowSize{1100, 760};
constexpr ULONG_PTR c_CopyDataShowPage = 1;
// The settings tree changed; and a page to build again.
constexpr UINT c_SettingsChanged = WM_APP + 0x10;
constexpr UINT c_Refresh = WM_APP + 0x11;
// The host answered, or no host did; and the host that answered exited.
constexpr UINT c_HostAnswered = WM_APP + 0x12;
constexpr UINT c_HostGone = WM_APP + 0x13;
constexpr UINT c_HotkeysChanged = WM_APP + 0x14;
constexpr UINT c_NotificationsChecked = WM_APP + 0x15;
// While no host answers, how often to look for one.
constexpr UINT_PTR c_HostRetryTimer = 3;
constexpr UINT c_HostRetryMs = 2000;

// Takes what follows `name` into `value` when `argument` starts with it.
bool TakeOption(std::wstring_view argument, std::wstring_view name,
                std::wstring &value) {
    if (!argument.starts_with(name)) {
        return false;
    }
    value = argument.substr(name.size());
    return true;
}

// Before any string is loaded, as --uilang picks their language.
void ParseOptions() {
    Options &options = TheApp().options;
    int count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; i++) {
        std::wstring_view argument = arguments[i];
        if (TakeOption(argument, L"--page=", options.page)) {
            continue;
        }
#ifdef _DEBUG
        std::wstring language;
        if (argument == L"--multi") {
            options.multi = true;
        } else if (TakeOption(argument, L"--uilang=", language)) {
            UseStringsOf(language);
        } else {
            TakeOption(argument, L"--host-states=", options.hostStates);
        }
#endif
    }
    LocalFree(arguments);
}

const std::wstring &AppTitle() {
    static const std::wstring title = LoadResourceString(IDS_TITLE);
    return title;
}

// Closes what floats over the page and commits typed text, which would go
// with the page's text box.
void LeavePage(Window &window) {
    window.ClosePopup();
    window.CancelTooltip();
    if (auto *box = dynamic_cast<TextBox *>(window.FocusedWidget())) {
        box->Commit();
    }
}

// The pane and the page built again from the model, the page keeping its
// scroll and, where it still has one, the focused control.
void Rebuild() {
    Window &window = *TheApp().window;
    LeavePage(window);
    const Widget *focused = window.FocusedWidget();
    bool onPage = focused != nullptr && IsWithin(focused, TheApp().Page());
    std::wstring name = onPage ? focused->name : std::wstring();
    CONTROLTYPEID type = onPage ? focused->ControlType() : 0;
    bool keyboard = window.FocusVisible();
    RebuildPane();
    RefreshPage();
    if (!name.empty()) {
        if (Widget *again = FindFirst<Widget>(
                TheApp().Page(), [&](Widget *widget) {
                    return widget->name == name &&
                           widget->ControlType() == type;
                })) {
            window.SetFocusWidget(again, keyboard);
        }
    }
}

// Only the general page shows the notice; another builds the general page
// afresh when it comes back.
void ApplyNotificationsAllowed(bool allowed) {
    App &app = TheApp();
    MACISHTYPE_DEBUG() << "notifications allowed: " << allowed;
    if (allowed != app.notificationsAllowed) {
        MACISHTYPE_INFO() << (allowed ? "Windows lets the notifications through"
                                      : "Windows holds the notifications back");
        app.notificationsAllowed = allowed;
        if (app.pageId == L"general") {
            Rebuild();
        }
    }
}

// The page `requested` from outside, as the app spells it; one it cannot
// show, such as an engine it could not read, gives way to the general page.
std::wstring PageIdOf(const std::wstring &requested) {
    if (const Engine *engine = FindEngine(Engines(), requested)) {
        return engine->id;
    }
    return SameIgnoringCase(requested, L"about") ? L"about" : L"general";
}

// Shows the engines read again; a page whose engine is gone gives way to
// the general page.
void ShowRereadEngines() {
    App &app = TheApp();
    std::wstring page = PageIdOf(app.pageId);
    bool gone = page == L"general" && page != app.pageId;
    // A case-only rename keeps the page, under the new spelling.
    app.pageId = std::move(page);
    if (gone) {
        RebuildPane();
        ShowPage(app.pageId);
        return;
    }
    Rebuild();
}

// Gives the engines what a host's reply says, nothing when no host
// answered.
ShownChange ApplyHostReply(const std::optional<std::string> &reply) {
    std::optional<HostStates> states =
        reply ? ParseHostStates(*reply) : std::nullopt;
    return ApplyHostStates(states.value_or(HostStates()));
}

class SettingsWindow : public FluentWindow {
public:
    SettingsMonitor monitor;
    // The shell's keyboard-switching hotkeys, which the Ctrl+Shift switch
    // gives way to.
    SettingsMonitor hotkeys;
    NotificationCheck notifications;
    HostConnection host;

    // For the engines' states, and to hear when they change.
    void AskHost() {
        host.Ask(0, CallbackRequest("engineStates", Hwnd()) + '}');
    }

protected:
    bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                   LRESULT &result) override {
        if (message == c_NotificationsChecked) {
            ApplyNotificationsAllowed(wParam != 0);
            result = 0;
            return true;
        }
        if (message == c_SettingsChanged) {
            monitor.Rearm();
            if (ReloadSettings()) {
                Rebuild();
            }
            result = 0;
            return true;
        }
        // A change it makes to the switch comes back as c_SettingsChanged.
        if (message == c_HotkeysChanged) {
            hotkeys.Rearm();
            SettleCtrlShiftSwitch();
            result = 0;
            return true;
        }
        if (message == EngineStatesMessage() || message == c_HostGone) {
            AskHost();
            result = 0;
            return true;
        }
        if (message == c_HostAnswered) {
            HostConnection::Reply reply = host.TakeReply();
            if (!reply.json) {
                SetTimer(Hwnd(), c_HostRetryTimer, c_HostRetryMs, nullptr);
            }
            // Engines added or removed by hand show whatever the host
            // said; the page commits what it holds before its engine is
            // read again.
            bool reread = EngineFoldersChanged();
            if (reread) {
                LeavePage(*TheApp().window);
                RereadEngines(reply.reached);
            }
            // A host that did not answer this time keeps what it said.
            ShownChange change;
            if (reply.json || !reply.reached) {
                change = ApplyHostReply(reply.json);
            }
            if (reread) {
                ShowRereadEngines();
            } else if (std::ranges::find(change.pages, TheApp().pageId) !=
                       change.pages.end()) {
                Rebuild();
            } else if (change.pane) {
                RebuildPane();
            }
            result = 0;
            return true;
        }
        if (message == WM_TIMER && wParam == c_HostRetryTimer) {
            KillTimer(Hwnd(), c_HostRetryTimer);
            AskHost();
            result = 0;
            return true;
        }
        if (message == c_Refresh) {
            ReloadSettings();
            Rebuild();
            result = 0;
            return true;
        }
        if (message == WM_COPYDATA) {
            const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lParam);
            if (data->dwData != c_CopyDataShowPage) {
                result = FALSE;
                return true;
            }
            ShowPage(PageIdOf(
                std::wstring(static_cast<const wchar_t *>(data->lpData),
                             data->cbData / sizeof(wchar_t))));
            if (IsIconic(Hwnd())) {
                ShowWindow(Hwnd(), SW_RESTORE);
            }
            SetForegroundWindow(Hwnd());
            result = TRUE;
            return true;
        }
        return false;
    }
    // The Windows settings may have turned the notifications off or on.
    void OnReturn() override { notifications.Ask(); }
    void OnDestroyed() override { PostQuitMessage(0); }
};

void ForwardToRunningInstance() {
    HWND running = FindRunningWindow(c_WindowClass);
    if (running == nullptr) {
        return;
    }
    const std::wstring &page = TheApp().options.page;
    COPYDATASTRUCT data{c_CopyDataShowPage,
                        static_cast<DWORD>(page.size() * sizeof(wchar_t)),
                        const_cast<wchar_t *>(page.data())};
    SendMessageW(running, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data));
}

} // namespace

App &TheApp() {
    static App app;
    return app;
}

NavigationView *App::Navigation() const {
    return window != nullptr ? static_cast<NavigationView *>(window->Root())
                             : nullptr;
}

NavigationPane *App::Pane() const {
    return Navigation() != nullptr ? Navigation()->Pane() : nullptr;
}

Widget *App::Page() const {
    return Navigation() != nullptr ? Navigation()->Scroller().Content()
                                   : nullptr;
}

ID2D1Bitmap *AppIcon() {
    static ComPtr<ID2D1Bitmap> icon;
    static ComPtr<ID2D1Device> madeOn;
    D2DDevices &devices = UIDevices();
    if (devices.device != madeOn) {
        icon = LoadIconResource(devices.context.Get(), IDI_APPICON, 256);
        madeOn = devices.device;
    }
    return icon.Get();
}

void ShowPage(const std::wstring &pageId) {
    App &app = TheApp();
    Window &window = *app.window;
    LeavePage(window);
    // NavigationView's minimal pane closes on a selection.
    app.Navigation()->ClosePane();
    app.pageId = pageId;
    PageContent page = BuildPage(pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), false);
    // Once the page is built, so the indicator's move is seen whole.
    app.Pane()->Select(pageId);
}

void RebuildPane() { TheApp().Navigation()->SetPane(BuildPane()); }

void SettingsWritten(bool written) {
    if (written) {
        ReloadSettings();
    } else {
        PostMessageW(TheApp().window->Hwnd(), c_Refresh, 0, 0);
    }
}

void RefreshPage() {
    App &app = TheApp();
    Window &window = *app.window;
    LeavePage(window);
    PageContent page = BuildPage(app.pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), true);
}

} // namespace MacishType::Windows

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int showCommand) {
    using namespace MacishType::Windows;
    InstallEtwLogSink();
    RouteCrtReportsToLog();
    MACISHTYPE_INFO() << "MacishTypeSettings " << VersionFull() << " starting";
    App &app = TheApp();
    ParseOptions();

    HANDLE mutex = app.options.multi
                       ? nullptr
                       : CreateMutexW(nullptr, FALSE, c_InstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        ForwardToRunningInstance();
        return 0;
    }

    Application application;
    if (!application.Start()) {
        MessageBoxW(nullptr, L"device setup failed", AppTitle().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    Look::Refresh();

    SettingsWindow window;
    app.window = &window;
    if (!window.Create(c_WindowClass, AppTitle().c_str(), IDI_APPICON)) {
        MessageBoxW(nullptr, L"window setup failed", AppTitle().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    window.SetSize(c_WindowSize);
    // Watched before the first read, so a change in between still counts.
    if (!window.monitor.Start(window.Hwnd(), c_SettingsChanged, WatchSettings,
                              "settings")) {
        MACISHTYPE_NOTICE() << "settings changes made elsewhere show after a "
                               "restart";
    }
    if (!window.hotkeys.Start(window.Hwnd(), c_HotkeysChanged,
                              WatchToggleHotkeys, "keyboard hotkeys")) {
        MACISHTYPE_NOTICE() << "the system's Ctrl+Shift turned back on shows "
                               "after a restart";
    }
    window.notifications.Start(window.Hwnd(), c_NotificationsChecked);
    SettleCtrlShiftSwitch();
    LoadEngines();
    if (!app.options.hostStates.empty()) {
        ApplyHostReply(MacishType::readFileBytes(app.options.hostStates));
    } else if (window.host.Start(window.Hwnd(), EngineStatesMessage(),
                                 c_HostAnswered, c_HostGone)) {
        window.AskHost();
    }

    app.pageId = PageIdOf(app.options.page);
    app.notificationsAllowed = NotificationsAllowed();
    auto root = std::make_unique<NavigationView>(BuildPane());
    PageContent page = BuildPage(app.pageId);
    root->SetPage(std::move(page.root), std::move(page.title),
                  std::move(page.titleLanguage), false);
    window.SetRoot(std::move(root));
    window.Show(showCommand);

    int result = application.Run();
    app.window = nullptr;
    if (mutex) {
        CloseHandle(mutex);
    }
    return result;
}
