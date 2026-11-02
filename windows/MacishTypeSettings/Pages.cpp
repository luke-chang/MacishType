#include "App.h"

#include <shobjidl.h>

#include <algorithm>
#include <filesystem>

#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/CheckBox.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/InfoBar.h"
#include "../MacishTypeUI/Controls/Label.h"
#include "../MacishTypeUI/Controls/Link.h"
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

std::wstring DisplayName(const Engine &engine) {
    return engine.enabled ? engine.name : engine.name + L"（已停用）";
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
    pane->name = L"設定類別";
    pane->Add(std::make_unique<NavHeader>());
    pane->Add(std::make_unique<NavItem>(L"general", L'\xE713', L"", L"一般",
                                        false, false));
    pane->Add(std::make_unique<Separator>());
    for (const Engine &engine : Engines()) {
        pane->Add(std::make_unique<NavItem>(
            engine.id, L'\0', engine.badge, DisplayName(engine),
            !engine.enabled, engine.state == EngineState::Failed));
    }
    pane->footer = pane->Add(std::make_unique<NavItem>(L"about", L'\xE946', L"",
                                                       L"關於", false, false));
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
    dialog->SetTitle(L"選擇引擎資料夾");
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
        L'\0', L"顯示預測候選", L"選字之後列出常接在後面的字詞",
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

std::unique_ptr<Widget> FieldWidget(const Field &field) {
    std::unique_ptr<Widget> widget = MakeFieldWidget(field);
    widget->enabled = !field.disabled;
    return widget;
}

void GeneralPage(Widget &page) {
    page.Add(std::make_unique<SectionHeader>(L"輸入法"));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8CB', L"輸入法引擎",
        L"切換面板與 Ctrl+Shift 依照這個順序輪換。拖曳或用「…」調整順序。",
        std::make_unique<Button>(L"新增引擎", true, AddEngine)));
    auto list = std::make_unique<ReorderList>();
    list->name = L"輸入法引擎順序";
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
    page.Add(std::make_unique<SectionHeader>(L"輸入"));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE767', L"允許引擎播放提示音",
        L"引擎在輸入有誤時，可以發出系統的提示音",
        std::make_unique<ToggleSwitch>(true, nullptr)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE765', L"預測候選的選字鍵", L"預測候選出現時，用來選字的按鍵",
        std::make_unique<ComboBox>(std::vector<std::wstring>{L"跟隨引擎",
                                                             L"數字鍵",
                                                             L"Shift + 數字鍵"},
                                   0)));
    page.Add(std::make_unique<SectionHeader>(L"外觀"));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE790', L"選擇您的模式", L"變更候選字視窗與選單的色彩",
        std::make_unique<ComboBox>(
            std::vector<std::wstring>{L"跟隨系統", L"淺色", L"深色"}, 0)));
    page.Add(std::make_unique<SectionHeader>(L"外部引擎"));
    auto expander = std::make_unique<SettingsExpander>(
        L'\xE895', nullptr, L"檔案變動時",
        L"引擎資料夾裡的檔案被修改之後要做什麼", nullptr, true);
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"自動重新載入", L"", std::make_unique<ToggleSwitch>(true, nullptr),
        false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"發出通知", L"重新載入成功或失敗時通知",
        std::make_unique<ToggleSwitch>(false, nullptr), false));
    page.Add(std::move(expander));
}

void EnginePage(Widget &page, Engine &engine) {
    if (engine.state == EngineState::Failed) {
        page.Add(std::make_unique<InfoBar>(
            L"引擎載入失敗", engine.error,
            std::make_unique<Button>(L"重新載入", false)));
    }
    std::wstring id = engine.id;
    page.Add(std::make_unique<SettingsCard>(
        L'\xE73E', L"啟用此輸入法",
        L"停用之後，不會出現在切換面板與 Ctrl+Shift 的輪換中",
        std::make_unique<ToggleSwitch>(engine.enabled, [id](bool on) {
            if (int index = EngineIndex(id); index >= 0) {
                Engines()[static_cast<size_t>(index)].enabled = on;
            }
            RebuildPane();
        })));
    page.Add(std::make_unique<SectionHeader>(L"候選字視窗"));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE8D2', L"字級", L"",
        std::make_unique<ComboBox>(
            std::vector<std::wstring>{L"14", L"18", L"20"}, 0)));
    if (engine.native) {
        page.Add(std::make_unique<SectionHeader>(L"輸入行為"));
        page.Add(PredictionCard(true));
    }
    for (const Section &section : engine.sections) {
        page.Add(std::make_unique<SectionHeader>(section.title));
        for (const Field &field : section.fields) {
            page.Add(FieldWidget(field));
        }
        if (!section.description.empty()) {
            page.Add(std::make_unique<SectionFooter>(section.description));
        }
    }
}

void AboutPage(Widget &page) {
    // The product version before the '+', a debug build's marked "d", and
    // the build stamp after it.
    std::wstring full = Widen(VersionFull());
    size_t plus = full.find(L'+');
    std::wstring version = full.substr(0, plus);
#ifdef _DEBUG
    version += L'd';
#endif
    std::wstring stamp =
        plus == std::wstring::npos ? std::wstring() : full.substr(plus + 1);
    auto expander = std::make_unique<SettingsExpander>(
        L'\0', &AppIcon, L"MacishType", L"© 2026 Luke Chang",
        std::make_unique<Label>(L"版本 " + version), true);
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"建置號", L"", std::make_unique<Label>(stamp), false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"作者", L"", std::make_unique<Label>(L"Luke Chang"), false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"原始碼", L"",
        std::make_unique<Link>(L"github.com/luke-chang/MacishType",
                               L"https://github.com/luke-chang/MacishType"),
        false));
    expander->AddItem(std::make_unique<ExpanderItem>(
        L"回報問題或建議", L"",
        std::make_unique<Link>(
            L"GitHub Issues",
            L"https://github.com/luke-chang/MacishType/issues"),
        false));
    page.Add(std::move(expander));
}

} // namespace

std::unique_ptr<Widget> BuildPage(const std::wstring &pageId,
                                  std::wstring &title) {
    auto page = std::make_unique<StackPanel>(4.0f);
    if (TheHarness().blank) {
        title = L"一般";
        return page;
    }
    if (pageId == L"about") {
        title = L"關於";
        AboutPage(*page);
        return page;
    }
    for (Engine &engine : Engines()) {
        if (engine.id == pageId) {
            title = engine.name;
            EnginePage(*page, engine);
            return page;
        }
    }
    title = L"一般";
    GeneralPage(*page);
    return page;
}

} // namespace MacishType::Windows
