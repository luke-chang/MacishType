#include "App.h"

#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/SettingsNames.h"
#include "../Common/StringConvert.h"
#include "../Common/ToggleHotkeys.h"
#include "../Common/Version.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ConfirmFlyout.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/InfoBar.h"
#include "../MacishTypeUI/Controls/Label.h"
#include "../MacishTypeUI/Controls/Link.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/SectionHeader.h"
#include "../MacishTypeUI/Controls/Separator.h"
#include "../MacishTypeUI/Controls/SettingsCard.h"
#include "../MacishTypeUI/Controls/SettingsExpander.h"
#include "../MacishTypeUI/Controls/StackPanel.h"
#include "../MacishTypeUI/Controls/ToggleSwitch.h"
#include "CtrlShiftOption.h"
#include "EngineOrderRow.h"
#include "NavHeader.h"
#include "SettingsWriter.h"

namespace MacishType::Windows {

namespace {

// The UI's string `format` with an engine's name for its "%1".
EngineText WithEngineName(unsigned int format, const std::wstring &name,
                          const std::wstring &language) {
    size_t at = 0;
    EngineText text{FormatString(LoadResourceString(format), name, &at)};
    if (at != std::wstring::npos) {
        text.nameRun = {
            {static_cast<UINT32>(at), static_cast<UINT32>(name.size())},
            language};
    }
    return text;
}

} // namespace

EngineText DisplayName(const Engine &engine) {
    if (!engine.enabled) {
        return WithEngineName(IDS_DISABLED_ENGINE, engine.name,
                              engine.language);
    }
    return {engine.name,
            {{0, static_cast<UINT32>(engine.name.size())}, engine.language}};
}

std::wstring VersionText() {
    std::wstring version = Widen(MACISHTYPE_VERSION);
#ifdef _DEBUG
    version += L'd';
#endif
    return FormatString(LoadResourceString(IDS_VERSION), version);
}

int EngineIndex(const std::wstring &engineId) {
    const Engine *engine = FindEngine(Engines(), engineId);
    return engine != nullptr ? static_cast<int>(engine - Engines().data()) : -1;
}

namespace {

// Writes `order` as engineOrder; the model takes it from the reread.
void SaveEngineOrder(const std::vector<std::wstring> &order) {
    SettingsWritten(WriteEngineOrder(order));
    RebuildPane();
}

void OpenEnginesFolder() {
    std::filesystem::path directory = EnginesDirectory(EngineLayer::User);
    if (directory.empty()) {
        MACISHTYPE_ERROR() << "settings: no local app data folder for the "
                              "engines";
        return;
    }
    // Opened even so: the folder may be there all the same, and if it is
    // not, the shell tells the user.
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        MACISHTYPE_ERROR() << "settings: cannot create "
                           << Narrow(directory.wstring()) << ", error "
                           << error.value();
    }
    ShellExecuteW(TheApp().window->Hwnd(), L"open", directory.c_str(), nullptr,
                  nullptr, SW_SHOWNORMAL);
}

} // namespace

void MoveEngine(const std::wstring &engineId, int to) {
    int from = EngineIndex(engineId);
    if (from < 0) {
        return;
    }
    std::vector<std::wstring> order;
    for (const Engine &engine : Engines()) {
        order.push_back(engine.id);
    }
    std::wstring moved = std::move(order[static_cast<size_t>(from)]);
    order.erase(order.begin() + from);
    order.insert(order.begin() +
                     std::clamp(to, 0, static_cast<int>(order.size())),
                 std::move(moved));
    SaveEngineOrder(order);
    RefreshPage();
}

std::unique_ptr<NavigationPane> BuildPane() {
    auto pane = std::make_unique<NavigationPane>();
    pane->name = LoadResourceString(IDS_CATEGORIES);
    pane->Add(std::make_unique<NavHeader>());
    pane->Add(std::make_unique<NavItem>(L"general", L'\xE713', L"",
                                        LoadResourceString(IDS_GENERAL), false,
                                        false));
    if (!Engines().empty()) {
        pane->Add(std::make_unique<Separator>());
    }
    for (const Engine &engine : Engines()) {
        EngineText label = DisplayName(engine);
        NavItem *item = pane->Add(std::make_unique<NavItem>(
            engine.id, L'\0', engine.badge, std::move(label.text),
            !engine.enabled, engine.load.state == LoadState::Failed));
        item->labelRun = std::move(label.nameRun);
    }
    pane->footer = pane->Add(std::make_unique<NavItem>(
        L"about", L'\xE946', L"", LoadResourceString(IDS_ABOUT), false, false));
    pane->Select(TheApp().pageId);
    pane->onInvoke = [](const std::wstring &pageId) { ShowPage(pageId); };
    return pane;
}

namespace {

// Each menu's choices with their labels, in the menu's order.
constexpr std::pair<AssociatedSelectionKeys, UINT> c_SelectionKeys[] = {
    {AssociatedSelectionKeys::FollowEngine, IDS_FOLLOW_ENGINE},
    {AssociatedSelectionKeys::Numbers, IDS_NUMBER_KEYS},
    {AssociatedSelectionKeys::ShiftNumbers, IDS_SHIFT_NUMBER_KEYS}};

constexpr std::pair<DefaultInputMode, UINT> c_DefaultInputModes[] = {
    {DefaultInputMode::Alphanumeric, IDS_ALPHANUMERIC_MODE},
    {DefaultInputMode::LastUsedEngine, IDS_LAST_USED_ENGINE}};

constexpr std::pair<AlphanumericModeKey, UINT> c_AlphanumericModeKeys[] = {
    {AlphanumericModeKey::None, IDS_KEY_NONE},
    {AlphanumericModeKey::Shift, IDS_KEY_SHIFT},
    {AlphanumericModeKey::LeftShift, IDS_KEY_LEFT_SHIFT},
    {AlphanumericModeKey::RightShift, IDS_KEY_RIGHT_SHIFT},
    {AlphanumericModeKey::CapsLock, IDS_KEY_CAPS_LOCK}};

// A menu of `choices`, in their order, on `current`; `write` stores the
// choice picked and returns whether it could.
template <typename Choice, size_t Count, typename Write>
std::unique_ptr<ComboBox>
ChoiceMenu(const std::pair<Choice, UINT> (&choices)[Count], Choice current,
           Write write) {
    std::vector<std::wstring> labels;
    int index = 0;
    for (const auto &[choice, label] : choices) {
        if (choice == current) {
            index = static_cast<int>(labels.size());
        }
        labels.push_back(LoadResourceString(label));
    }
    return std::make_unique<ComboBox>(
        std::move(labels), index, [&choices, write](int picked) {
            SettingsWritten(write(choices[picked].first));
        });
}

// Turning the switch on while the shell's hotkeys hold Ctrl+Shift asks
// first, since it turns them off.
std::unique_ptr<SettingsCard> CtrlShiftCard(bool on) {
    auto toggle = std::make_unique<ToggleSwitch>(on, [](bool turnedOn) {
        SettingsWritten(turnedOn ? TakeOverCtrlShift() : GiveBackCtrlShift());
    });
    toggle->allowChange = [widget = toggle.get()](bool turningOn) {
        if (!turningOn || !SystemHoldsCtrlShift(HKEY_CURRENT_USER)) {
            return true;
        }
        // As a flip does; a failed write brings the switch back off.
        ConfirmFlyout::Shared().Open(
            widget, LoadResourceString(IDS_CTRL_SHIFT_QUESTION), {},
            LoadResourceString(IDS_CTRL_SHIFT_DETAIL),
            LoadResourceString(IDS_CTRL_SHIFT_TURN_OFF), [widget] {
                widget->SetOn(true);
                SettingsWritten(TakeOverCtrlShift());
            });
        return false;
    };
    return std::make_unique<SettingsCard>(
        L'\xE8CB', LoadResourceString(IDS_CTRL_SHIFT_CYCLES),
        LoadResourceString(IDS_CTRL_SHIFT_CYCLES_DESCRIPTION),
        std::move(toggle));
}

std::unique_ptr<Widget> NotificationsOffBar() {
    return std::make_unique<InfoBar>(
        Look::InfoBarSeverity::Informational,
        LoadResourceString(IDS_NOTIFICATIONS_OFF), std::wstring(),
        std::make_unique<Link>(
            LoadResourceString(IDS_OPEN_NOTIFICATION_SETTINGS),
            L"ms-settings:notifications"));
}

void GeneralPage(StackPanel &page) {
    const SettingsSnapshot &settings = Settings();
    page.Add(
        std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT_METHODS)));
    auto open = std::make_unique<Button>(
        LoadResourceString(IDS_OPEN_ENGINES_FOLDER), true, OpenEnginesFolder);
    // A settings card keeps its button this wide at least.
    open->minWidth = 120;
    page.Add(std::make_unique<SettingsCard>(
        L'\xE774', LoadResourceString(IDS_ENGINES),
        LoadResourceString(IDS_ENGINES_DESCRIPTION), std::move(open)));
    auto list = std::make_unique<ReorderList>();
    list->name = LoadResourceString(IDS_ENGINE_ORDER);
    list->onReordered = [rows = list.get()] {
        std::vector<std::wstring> order;
        for (auto &row : rows->children) {
            const std::wstring &id =
                static_cast<EngineOrderRow *>(row.get())->engineId;
            // One can have gone during the drag.
            if (EngineIndex(id) >= 0) {
                order.push_back(id);
            }
        }
        SaveEngineOrder(order);
    };
    for (const Engine &engine : Engines()) {
        list->Add(std::make_unique<EngineOrderRow>(engine));
    }
    if (Engines().empty()) {
        list->Add(std::make_unique<EngineOrderPlaceholder>());
    }
    page.Add(std::move(list));
    page.Add(std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT)));
    // Running text services open or let go of the shared mode on the
    // broadcast.
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8EE', LoadResourceString(IDS_SHARE_INPUT_MODE),
        LoadResourceString(IDS_SHARE_INPUT_MODE_DESCRIPTION),
        std::make_unique<ToggleSwitch>(
            settings.textService.shareInputMode, [](bool on) {
                SettingsWritten(BroadcastIfWritten(WriteTextServiceBool(
                    SettingsNames::c_ShareInputMode, on,
                    SettingsNames::c_ShareInputModeDefault)));
            })));
    // New threads read it as they start; nothing running needs telling.
    page.Add(std::make_unique<SettingsCard>(
        L'\xE92E', LoadResourceString(IDS_DEFAULT_INPUT_MODE),
        LoadResourceString(IDS_DEFAULT_INPUT_MODE_DESCRIPTION),
        ChoiceMenu(c_DefaultInputModes, settings.textService.defaultInputMode,
                   WriteDefaultInputMode)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8C1', LoadResourceString(IDS_ALPHANUMERIC_MODE_KEY),
        LoadResourceString(IDS_ALPHANUMERIC_MODE_KEY_DESCRIPTION),
        ChoiceMenu(
            c_AlphanumericModeKeys, settings.textService.alphanumericModeKey,
            [](AlphanumericModeKey key) {
                return BroadcastIfWritten(WriteAlphanumericModeKey(key));
            })));
    page.Add(CtrlShiftCard(settings.textService.ctrlShiftCyclesEngines));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8D2', LoadResourceString(IDS_FULLWIDTH_TOGGLE),
        LoadResourceString(IDS_FULLWIDTH_TOGGLE_DESCRIPTION),
        std::make_unique<ToggleSwitch>(
            settings.textService.shiftSpaceTogglesFullwidth, [](bool on) {
                SettingsWritten(WriteTextServiceBool(
                    SettingsNames::c_ShiftSpaceTogglesFullwidth, on,
                    SettingsNames::c_ShiftSpaceTogglesFullwidthDefault));
            })));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE767', LoadResourceString(IDS_ALERT_SOUND),
        LoadResourceString(IDS_ALERT_SOUND_DESCRIPTION),
        std::make_unique<ToggleSwitch>(settings.engineAlertSounds, [](bool on) {
            SettingsWritten(WriteRootBool(SettingsNames::c_EngineAlertSounds, on,
                                          SettingsNames::c_EngineAlertSoundsDefault));
        })));
    page.Add(std::make_unique<SectionHeader>(
        LoadResourceString(IDS_PREDICTIVE_COMPLETIONS)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE9A4', LoadResourceString(IDS_SELECTION_KEYS),
        LoadResourceString(IDS_SELECTION_KEYS_DESCRIPTION),
        ChoiceMenu(c_SelectionKeys, settings.associatedModeSelectionKeys,
                   WriteSelectionKeys)));
    page.Add(std::make_unique<SectionHeader>(
        LoadResourceString(IDS_EXTERNAL_ENGINES)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE895', LoadResourceString(IDS_RELOAD_AUTOMATICALLY),
        LoadResourceString(IDS_RELOAD_AUTOMATICALLY_DESCRIPTION),
        std::make_unique<ToggleSwitch>(
            settings.autoReloadOnEngineModified, [](bool on) {
                SettingsWritten(WriteRootBool(
                    SettingsNames::c_AutoReloadOnEngineModified, on,
                    SettingsNames::c_AutoReloadOnEngineModifiedDefault));
            })));
    // Under the switch while Windows holds them back, shown with it on.
    std::unique_ptr<Widget> offBar =
        TheApp().notificationsAllowed ? nullptr : NotificationsOffBar();
    page.Add(std::make_unique<SettingsCard>(
        L'\xEA8F', LoadResourceString(IDS_NOTIFY_ON_ENGINE_MODIFIED),
        LoadResourceString(IDS_NOTIFY_ON_ENGINE_MODIFIED_DESCRIPTION),
        std::make_unique<ToggleSwitch>(
            settings.notifyOnEngineModified,
            [panel = &page, bar = offBar.get()](bool on) {
                bool written = WriteRootBool(
                    SettingsNames::c_NotifyOnEngineModified, on,
                    SettingsNames::c_NotifyOnEngineModifiedDefault);
                SettingsWritten(written);
                if (written && bar != nullptr && panel->SetShown(bar, on)) {
                    RaiseStructureChanged(panel->OwnerWindow());
                }
            })));
    if (offBar) {
        page.SetShown(offBar.get(), settings.notifyOnEngineModified);
        page.Add(std::move(offBar));
    }
}

// The file names mirror the licenses make.ps1's Get-InstalledResources and
// MacishTypeInstaller\Package.wxs install.
std::wstring LicenseFile(const wchar_t *file) {
    return (ModuleDirectory() / L"licenses" / file).wstring();
}

// The terms `subject` is under, a link when there is a `target` to open. The
// accessible name says what they are about as well: the card or item around
// them is not in the UI Automation tree.
std::unique_ptr<Widget> TermsOf(const std::wstring &subject, std::wstring terms,
                                std::wstring target) {
    std::unique_ptr<Widget> widget;
    if (target.empty()) {
        widget = std::make_unique<Label>(std::move(terms));
    } else {
        widget = std::make_unique<Link>(std::move(terms), std::move(target));
    }
    widget->name = subject + L", " + widget->name;
    return widget;
}

std::unique_ptr<SettingsCard> ThirdPartyCard(const std::wstring &name,
                                             std::wstring purpose,
                                             std::wstring terms,
                                             std::wstring target) {
    return std::make_unique<SettingsCard>(
        L'\0', name, std::move(purpose),
        TermsOf(name, std::move(terms), std::move(target)));
}

void AboutPage(Widget &page) {
    // The build stamp follows the version's '+'.
    std::wstring full = Widen(VersionFull());
    size_t plus = full.find(L'+');
    std::wstring stamp =
        plus == std::wstring::npos ? std::wstring() : full.substr(plus + 1);
    auto expander = std::make_unique<SettingsExpander>(
        L'\0', &AppIcon, L"MacishType", L"© 2026–2027 Luke Chang",
        std::make_unique<Label>(VersionText()), true);
    expander->AddItem(
        std::make_unique<ExpanderItem>(LoadResourceString(IDS_BUILD), L"",
                                       std::make_unique<Label>(stamp), false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        LoadResourceString(IDS_AUTHOR), L"",
        std::make_unique<Label>(L"Luke Chang"), false));
    std::wstring license = LoadResourceString(IDS_LICENSE);
    expander->AddItem(std::make_unique<ExpanderItem>(
        license, L"",
        TermsOf(license, L"MIT", LicenseFile(L"MacishType.LICENSE.txt")),
        false));
    page.Add(std::move(expander));

    page.Add(
        std::make_unique<SectionHeader>(LoadResourceString(IDS_THIRD_PARTY)));
    page.Add(ThirdPartyCard(
        L"quickjs-ng", LoadResourceString(IDS_QUICKJS_PURPOSE), L"MIT",
        LicenseFile(L"quickjs-ng.LICENSE.txt")));
    page.Add(ThirdPartyCard(LoadResourceString(IDS_MCBOPOMOFO),
                            LoadResourceString(IDS_MCBOPOMOFO_PURPOSE), L"MIT",
                            LicenseFile(L"McBopomofo.LICENSE.txt")));
    page.Add(ThirdPartyCard(
        L"Unicode CLDR", LoadResourceString(IDS_CLDR_PURPOSE),
        L"Unicode License v3", LicenseFile(L"CLDR.LICENSE.txt")));
    // The user's own engines are not part of MacishType, so they are not
    // listed.
    for (const Engine &engine : Engines()) {
        if (!engine.js || engine.js->layer != EngineLayer::BuiltIn) {
            continue;
        }
        for (const CreditData &credit : engine.js->manifest.credits) {
            page.Add(ThirdPartyCard(
                WidenLine(credit.name), WidenLine(credit.description),
                WidenLine(credit.license), Widen(credit.target)));
        }
    }
}

} // namespace

PageContent BuildPage(const std::wstring &pageId) {
    if (const Engine *engine = FindEngine(Engines(), pageId)) {
        return {BuildEnginePage(*engine), engine->name, engine->language};
    }
    auto panel = std::make_unique<StackPanel>(4.0f);
    if (pageId == L"about") {
        AboutPage(*panel);
        return {std::move(panel), LoadResourceString(IDS_ABOUT)};
    }
    GeneralPage(*panel);
    return {std::move(panel), LoadResourceString(IDS_GENERAL)};
}

} // namespace MacishType::Windows
