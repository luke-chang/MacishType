#include "App.h"

#include <shobjidl.h>

#include <algorithm>
#include <filesystem>

#include "../Common/SettingsNames.h"
#include "../Common/StringConvert.h"
#include "../Common/Version.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/Label.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/SectionHeader.h"
#include "../MacishTypeUI/Controls/Separator.h"
#include "../MacishTypeUI/Controls/SettingsCard.h"
#include "../MacishTypeUI/Controls/SettingsExpander.h"
#include "../MacishTypeUI/Controls/StackPanel.h"
#include "../MacishTypeUI/Controls/ToggleSwitch.h"
#include "EngineOrderRow.h"
#include "Harness.h"
#include "NavHeader.h"
#include "SettingsWriter.h"

namespace MacishType::Windows {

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
    auto &engines = Engines();
    auto at =
        std::find_if(engines.begin(), engines.end(), [&](const Engine &engine) {
            return engine.id == engineId;
        });
    return at == engines.end() ? -1 : static_cast<int>(at - engines.begin());
}

namespace {

// Writes `order` as engineOrder; the model takes it from the reread.
void SaveEngineOrder(const std::vector<std::wstring> &order) {
    // The measurement demos drag rows; they leave the user's order alone.
    if (!TheHarness().demo.empty()) {
        return;
    }
    SettingsWritten(WriteEngineOrder(order));
    RebuildPane();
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
    order.erase(order.begin() + from);
    order.insert(order.begin() +
                     std::clamp(to, 0, static_cast<int>(order.size())),
                 engineId);
    SaveEngineOrder(order);
    RefreshPage();
}

// Takes the engine off the list; its folder stays.
void RemoveEngine(const std::wstring &engineId) {
    std::erase_if(Engines(),
                  [&](const Engine &engine) { return engine.id == engineId; });
    RebuildPane();
    if (TheApp().pageId == engineId) {
        ShowPage(L"general");
    } else {
        RefreshPage();
    }
}

std::unique_ptr<Widget> BuildPane() {
    auto pane = std::make_unique<NavigationPane>();
    pane->name = LoadResourceString(IDS_CATEGORIES);
    pane->Add(std::make_unique<NavHeader>());
    pane->Add(std::make_unique<NavItem>(L"general", L'\xE713', L"",
                                        LoadResourceString(IDS_GENERAL), false,
                                        false));
    pane->Add(std::make_unique<Separator>());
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

// Lists the picked folder as an engine; nothing is copied.
void AddEngine() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(LoadResourceString(IDS_CHOOSE_ENGINE_FOLDER).c_str());
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (dialog->Show(TheApp().window->Hwnd()) != S_OK ||
        FAILED(dialog->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        return;
    }
    std::wstring folder = std::filesystem::path(path).filename().wstring();
    CoTaskMemFree(path);
    std::wstring id = L"js:" + folder;
    if (EngineIndex(id) < 0) {
        Engines().push_back(
            {.id = id, .name = folder, .badge = folder.substr(0, 1)});
        RebuildPane();
        RefreshPage();
    }
}

// In the order the selection keys menu lists them.
constexpr AssociatedSelectionKeys c_SelectionKeys[] = {
    AssociatedSelectionKeys::FollowEngine, AssociatedSelectionKeys::Numbers,
    AssociatedSelectionKeys::ShiftNumbers};

void GeneralPage(Widget &page) {
    const SettingsSnapshot &settings = Settings();
    const AssociatedSelectionKeys *selectionKeys = std::ranges::find(
        c_SelectionKeys, settings.associatedModeSelectionKeys);
    page.Add(
        std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT_METHODS)));
    auto add = std::make_unique<Button>(LoadResourceString(IDS_ADD_ENGINE),
                                        true, AddEngine);
    // A settings card keeps its button this wide at least.
    add->minWidth = 120;
    // It lists a folder without copying it in, so it stays off.
    add->enabled = false;
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8CB', LoadResourceString(IDS_ENGINES),
        LoadResourceString(IDS_ENGINES_DESCRIPTION), std::move(add)));
    auto list = std::make_unique<ReorderList>();
    list->name = LoadResourceString(IDS_ENGINE_ORDER);
    list->onReordered = [rows = list.get()] {
        std::vector<std::wstring> order;
        for (auto &row : rows->children) {
            order.push_back(static_cast<EngineOrderRow *>(row.get())->engineId);
        }
        if (!std::ranges::equal(order, Engines(), {}, {}, &Engine::id)) {
            SaveEngineOrder(order);
        }
    };
    for (const Engine &engine : Engines()) {
        list->Add(std::make_unique<EngineOrderRow>(engine));
    }
    page.Add(std::move(list));
    page.Add(std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT)));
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
        L'\xE765', LoadResourceString(IDS_SELECTION_KEYS),
        LoadResourceString(IDS_SELECTION_KEYS_DESCRIPTION),
        std::make_unique<ComboBox>(
            std::vector<std::wstring>{
                LoadResourceString(IDS_FOLLOW_ENGINE),
                LoadResourceString(IDS_NUMBER_KEYS),
                LoadResourceString(IDS_SHIFT_NUMBER_KEYS)},
            static_cast<int>(selectionKeys - std::begin(c_SelectionKeys)),
            [](int index) {
                SettingsWritten(WriteSelectionKeys(c_SelectionKeys[index]));
            })));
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
}

void AboutPage(Widget &page) {
    // The build stamp follows the version's '+'.
    std::wstring full = Widen(VersionFull());
    size_t plus = full.find(L'+');
    std::wstring stamp =
        plus == std::wstring::npos ? std::wstring() : full.substr(plus + 1);
    auto expander = std::make_unique<SettingsExpander>(
        L'\0', &AppIcon, L"MacishType", L"© 2026 Luke Chang",
        std::make_unique<Label>(VersionText()), true);
    expander->AddItem(
        std::make_unique<ExpanderItem>(LoadResourceString(IDS_BUILD), L"",
                                       std::make_unique<Label>(stamp), false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        LoadResourceString(IDS_AUTHOR), L"",
        std::make_unique<Label>(L"Luke Chang"), false));
    page.Add(std::move(expander));
}

} // namespace

PageContent BuildPage(const std::wstring &pageId) {
    int index = TheHarness().blank ? -1 : EngineIndex(pageId);
    if (index >= 0) {
        const Engine &engine = Engines()[static_cast<size_t>(index)];
        return {BuildEnginePage(engine), engine.name, engine.language};
    }
    PageContent page{std::make_unique<StackPanel>(4.0f)};
    if (TheHarness().blank) {
        page.title = LoadResourceString(IDS_GENERAL);
    } else if (pageId == L"about") {
        page.title = LoadResourceString(IDS_ABOUT);
        AboutPage(*page.root);
    } else {
        page.title = LoadResourceString(IDS_GENERAL);
        GeneralPage(*page.root);
    }
    return page;
}

} // namespace MacishType::Windows
