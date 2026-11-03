#include "App.h"

#include <shobjidl.h>

#include <algorithm>
#include <filesystem>

#include "../Common/StringConvert.h"
#include "../Common/Version.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/CheckBox.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/InfoBar.h"
#include "../MacishTypeUI/Controls/Label.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/SectionFooter.h"
#include "../MacishTypeUI/Controls/SectionHeader.h"
#include "../MacishTypeUI/Controls/Separator.h"
#include "../MacishTypeUI/Controls/SettingsCard.h"
#include "../MacishTypeUI/Controls/SettingsExpander.h"
#include "../MacishTypeUI/Controls/StackPanel.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Controls/ToggleSwitch.h"
#include "EngineOrderRow.h"
#include "Harness.h"
#include "NavHeader.h"

namespace MacishType::Windows {

std::vector<Engine> &Engines() {
    static std::vector<Engine> engines = {
        {L"example",
         L"範例",
         L"範",
         true,
         true,
         EngineState::Loaded,
         L"",
         {{L"停用狀態",
           {{FieldType::Toggle,
             L"開啟中的開關",
             L"disabledWhen 成立時",
             {},
             1,
             {},
             L"",
             0,
             0,
             1,
             true},
            {FieldType::Toggle,
             L"關閉中的開關",
             L"",
             {},
             0,
             {},
             L"",
             0,
             0,
             1,
             true},
            {FieldType::Picker,
             L"選單",
             L"",
             {L"選項一", L"選項二"},
             0,
             {},
             L"",
             0,
             0,
             1,
             true},
            {FieldType::Number,
             L"數字",
             L"",
             {},
             0.5,
             {},
             L"",
             0,
             1,
             0.1,
             true},
            {FieldType::Text,
             L"文字",
             L"",
             {},
             0,
             {},
             L"例如 `",
             0,
             0,
             1,
             true},
            {FieldType::MultiSelect,
             L"多選",
             L"",
             {L"甲", L"乙"},
             0,
             {0},
             L"",
             0,
             0,
             1,
             true}},
           L"這一區的欄位都宣告了成立中的 disabledWhen，示範停用時的樣子。"}}},
        {L"js:array30",
         L"行列",
         L"行",
         false,
         true,
         EngineState::Loaded,
         L"",
         {{L"輸入行為",
           {{FieldType::System, L"", L"", {}, 1},
            {FieldType::Toggle,
             L"在簡碼空缺的位置顯示佔位符號",
             L"按下佔位符號會清除正在輸入的字根，與按下沒有候選字的數字相同。",
             {},
             0},
            {FieldType::Picker,
             L"候選字集",
             L"完整字集保留整張表格，可能包含需要額外安裝字型才能顯示的字。",
             {L"僅標準字集", L"全部可顯示字集", L"完整字集"},
             1}}}}},
        {L"js:phonetic-demo",
         L"注音示範",
         L"注",
         false,
         false,
         EngineState::Unloaded,
         L"",
         {{L"鍵盤",
           {{FieldType::Picker,
             L"鍵盤配置",
             L"",
             {L"標準", L"倚天", L"許氏", L"IBM"},
             0},
            {FieldType::Toggle,
             L"自動選字",
             L"輸入完整的音節後，自動選出最可能的字",
             {},
             1}}},
          {L"候選字",
           {{FieldType::Number, L"每頁候選字數", L"", {}, 9, {}, L"", 4, 10},
            {FieldType::Number,
             L"候選字窗不透明度",
             L"以 0.05 為單位調整",
             {},
             0.95,
             {},
             L"",
             0.5,
             1,
             0.05},
            {FieldType::Text,
             L"自訂符號鍵",
             L"按下這個鍵時開啟符號表",
             {},
             0,
             {},
             L"例如 `"},
            {FieldType::MultiSelect,
             L"候選字旁的提示",
             L"在候選字旁顯示的額外資訊",
             {L"注音", L"漢語拼音", L"部首"},
             0,
             {0}}},
           L"候選字的設定在下一次切換到這個輸入法時生效。"}}},
        {L"js:broken",
         L"壞掉的引擎",
         L"壞",
         false,
         true,
         EngineState::Failed,
         L"SyntaxError: unexpected token '}' (index.js:12:5)",
         {{L"一般", {{FieldType::Toggle, L"示範開關", L"", {}, 0}}}}},
    };
    return engines;
}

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

void MoveEngine(const std::wstring &engineId, int to) {
    int from = EngineIndex(engineId);
    if (from < 0) {
        return;
    }
    auto &engines = Engines();
    Engine moved = std::move(engines[static_cast<size_t>(from)]);
    engines.erase(engines.begin() + from);
    engines.insert(engines.begin() +
                       std::clamp(to, 0, static_cast<int>(engines.size())),
                   std::move(moved));
    RebuildPane();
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
            !engine.enabled, engine.state == EngineState::Failed));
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
        Engines().push_back({id,
                             folder,
                             folder.substr(0, 1),
                             false,
                             true,
                             EngineState::Unloaded,
                             L"",
                             {}});
        RebuildPane();
        RefreshPage();
    }
}

std::unique_ptr<Widget> PredictionCard(bool on) {
    return std::make_unique<SettingsCard>(
        L'\0', LoadResourceString(IDS_PREDICTIONS), L"",
        std::make_unique<ToggleSwitch>(on, nullptr));
}

std::unique_ptr<Widget> MakeFieldWidget(const Field &field) {
    switch (field.type) {
    case FieldType::System:
        return PredictionCard(field.value != 0);
    case FieldType::Toggle:
        return std::make_unique<SettingsCard>(
            L'\0', field.label, field.description,
            std::make_unique<ToggleSwitch>(field.value != 0, nullptr));
    case FieldType::Picker:
        return std::make_unique<SettingsCard>(
            L'\0', field.label, field.description,
            std::make_unique<ComboBox>(field.options,
                                       static_cast<int>(field.value)));
    case FieldType::Number:
        return std::make_unique<SettingsCard>(
            L'\0', field.label, field.description,
            std::make_unique<TextBox>(
                TheApp().window->Hwnd(), std::to_wstring(field.value), L"",
                120.0f, true, field.minimum, field.maximum, field.step));
    case FieldType::Text:
        return std::make_unique<SettingsCard>(
            L'\0', field.label, field.description,
            std::make_unique<TextBox>(TheApp().window->Hwnd(), L"",
                                      field.placeholder, 200.0f, false));
    case FieldType::MultiSelect: {
        auto expander = std::make_unique<SettingsExpander>(
            L'\0', nullptr, field.label, field.description, nullptr, false);
        for (size_t i = 0; i < field.options.size(); i++) {
            bool checked =
                std::find(field.selected.begin(), field.selected.end(),
                          static_cast<int>(i)) != field.selected.end();
            expander->AddItem(std::make_unique<ExpanderItem>(
                L"", L"", std::make_unique<CheckBox>(field.options[i], checked),
                true));
        }
        return expander;
    }
    }
    return nullptr;
}

// A system field is the host's, in the UI's language; the rest carry the
// engine's text.
std::unique_ptr<Widget> FieldWidget(const Field &field,
                                    const std::wstring &language) {
    std::unique_ptr<Widget> widget = MakeFieldWidget(field);
    widget->enabled = !field.disabled;
    if (field.type != FieldType::System) {
        widget->language = language;
    }
    return widget;
}

void GeneralPage(Widget &page) {
    page.Add(
        std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT_METHODS)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8CB', LoadResourceString(IDS_ENGINES),
        LoadResourceString(IDS_ENGINES_DESCRIPTION),
        std::make_unique<Button>(LoadResourceString(IDS_ADD_ENGINE), true,
                                 AddEngine)));
    auto list = std::make_unique<ReorderList>();
    list->name = LoadResourceString(IDS_ENGINE_ORDER);
    list->onReordered = [rows = list.get()] {
        std::vector<std::wstring> order;
        for (auto &row : rows->children) {
            order.push_back(static_cast<EngineOrderRow *>(row.get())->engineId);
        }
        auto &engines = Engines();
        std::stable_sort(engines.begin(), engines.end(),
                         [&](const Engine &a, const Engine &b) {
                             return std::find(order.begin(), order.end(),
                                              a.id) <
                                    std::find(order.begin(), order.end(), b.id);
                         });
        RebuildPane();
    };
    for (const Engine &engine : Engines()) {
        list->Add(std::make_unique<EngineOrderRow>(engine));
    }
    page.Add(std::move(list));
    page.Add(std::make_unique<SectionHeader>(LoadResourceString(IDS_INPUT)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE767', LoadResourceString(IDS_ALERT_SOUND),
        LoadResourceString(IDS_ALERT_SOUND_DESCRIPTION),
        std::make_unique<ToggleSwitch>(true, nullptr)));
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
            0)));
    page.Add(
        std::make_unique<SectionHeader>(LoadResourceString(IDS_APPEARANCE)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE790', LoadResourceString(IDS_MODE),
        LoadResourceString(IDS_MODE_DESCRIPTION),
        std::make_unique<ComboBox>(
            std::vector<std::wstring>{LoadResourceString(IDS_MODE_SYSTEM),
                                      LoadResourceString(IDS_MODE_LIGHT),
                                      LoadResourceString(IDS_MODE_DARK)},
            0)));
    page.Add(std::make_unique<SectionHeader>(
        LoadResourceString(IDS_EXTERNAL_ENGINES)));
    auto expander = std::make_unique<SettingsExpander>(
        L'\xE895', nullptr, LoadResourceString(IDS_FILES_CHANGED),
        LoadResourceString(IDS_FILES_CHANGED_DESCRIPTION), nullptr, true);
    expander->AddItem(std::make_unique<ExpanderItem>(
        LoadResourceString(IDS_RELOAD_AUTOMATICALLY), L"",
        std::make_unique<ToggleSwitch>(true, nullptr), false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        LoadResourceString(IDS_NOTIFY),
        LoadResourceString(IDS_NOTIFY_DESCRIPTION),
        std::make_unique<ToggleSwitch>(false, nullptr), false));
    page.Add(std::move(expander));
}

void EnginePage(Widget &page, Engine &engine) {
    if (engine.state == EngineState::Failed) {
        page.Add(std::make_unique<InfoBar>(
            LoadResourceString(IDS_LOAD_FAILED), engine.error,
            std::make_unique<Button>(LoadResourceString(IDS_RELOAD), false)));
    }
    std::wstring id = engine.id;
    page.Add(std::make_unique<SettingsCard>(
        L'\xE73E', LoadResourceString(IDS_ENABLE_ENGINE),
        LoadResourceString(IDS_ENABLE_ENGINE_DESCRIPTION),
        std::make_unique<ToggleSwitch>(engine.enabled, [id](bool on) {
            if (int index = EngineIndex(id); index >= 0) {
                Engines()[static_cast<size_t>(index)].enabled = on;
            }
            RebuildPane();
        })));
    page.Add(std::make_unique<SectionHeader>(
        LoadResourceString(IDS_CANDIDATE_WINDOW)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8D2', LoadResourceString(IDS_FONT_SIZE), L"",
        std::make_unique<ComboBox>(
            std::vector<std::wstring>{L"14", L"18", L"20"}, 0)));
    if (engine.native) {
        page.Add(
            std::make_unique<SectionHeader>(LoadResourceString(IDS_TYPING)));
        page.Add(PredictionCard(true));
    }
    for (const Section &section : engine.sections) {
        page.Add(std::make_unique<SectionHeader>(section.title))->language =
            engine.language;
        for (const Field &field : section.fields) {
            page.Add(FieldWidget(field, engine.language));
        }
        if (!section.description.empty()) {
            page.Add(std::make_unique<SectionFooter>(section.description))
                ->language = engine.language;
        }
    }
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
    PageContent page{std::make_unique<StackPanel>(4.0f)};
    if (TheHarness().blank) {
        page.title = LoadResourceString(IDS_GENERAL);
        return page;
    }
    if (pageId == L"about") {
        page.title = LoadResourceString(IDS_ABOUT);
        AboutPage(*page.root);
        return page;
    }
    for (Engine &engine : Engines()) {
        if (engine.id == pageId) {
            page.title = engine.name;
            page.titleLanguage = engine.language;
            EnginePage(*page.root, engine);
            return page;
        }
    }
    page.title = LoadResourceString(IDS_GENERAL);
    GeneralPage(*page.root);
    return page;
}

} // namespace MacishType::Windows
