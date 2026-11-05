#include "App.h"

#include <shobjidl.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <iterator>
#include <limits>
#include <variant>

#include "../Common/StringConvert.h"
#include "../Common/Version.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeHost/EngineOrder.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineSettingsValues.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/CheckBox.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/Label.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/RadioButtons.h"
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
            !engine.enabled, false));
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

std::unique_ptr<Widget> PredictionCard(bool on) {
    return std::make_unique<SettingsCard>(
        L'\0', LoadResourceString(IDS_PREDICTIONS), L"",
        std::make_unique<ToggleSwitch>(on, nullptr));
}

using MacishType::SettingsField;

// The value the engine reads for `key`; null when it reads none.
const MacishType::JsonValue *ValueOf(const Engine &engine,
                                     const std::string &key) {
    auto found = engine.values.find(key);
    return found == engine.values.end() ? nullptr : &found->second;
}

// The value the engine reads for `key`, when it is a T.
template <typename T>
const T *ValueAs(const Engine &engine, const std::string &key) {
    const MacishType::JsonValue *value = ValueOf(engine, key);
    return value != nullptr ? std::get_if<T>(&value->data) : nullptr;
}

bool Holds(const Engine &engine,
           const std::optional<MacishType::Condition> &condition) {
    return condition && MacishType::evaluateCondition(*condition, engine.values);
}

std::vector<std::wstring> OptionLabels(const SettingsField &field) {
    std::vector<std::wstring> labels;
    for (const auto &option : field.options) {
        labels.push_back(Widen(option.label));
    }
    return labels;
}

// Where among the picker's options the value the engine reads is.
int ChosenOption(const Engine &engine, const SettingsField &field) {
    const MacishType::JsonValue *value = ValueOf(engine, field.key);
    std::optional<size_t> index =
        value != nullptr ? OptionIndex(field, *value) : std::nullopt;
    return static_cast<int>(index.value_or(0));
}

// Which of the multiSelect's options the value the engine reads holds.
std::vector<bool> ChosenOptions(const Engine &engine,
                                const SettingsField &field) {
    std::vector<bool> chosen(field.options.size());
    if (const auto *items =
            ValueAs<std::vector<MacishType::JsonValue>>(engine, field.key)) {
        for (const MacishType::JsonValue &item : *items) {
            if (std::optional<size_t> index = OptionIndex(field, item)) {
                chosen[*index] = true;
            }
        }
    }
    return chosen;
}

// `value` in the shortest form that reads back as it.
std::wstring NumberText(double value) {
    char text[32];
    char *end = std::to_chars(std::begin(text), std::end(text), value).ptr;
    return std::wstring(text, end);
}

std::unique_ptr<Widget> NumberBox(const SettingsField &field, double value,
                                  bool *fixed) {
    constexpr double c_Unbounded = std::numeric_limits<double>::max();
    double minimum = field.min.value_or(-c_Unbounded);
    double maximum = field.max.value_or(c_Unbounded);
    // No value fits bounds the wrong way round, so the engine keeps its
    // default.
    *fixed = minimum > maximum;
    return std::make_unique<TextBox>(NumberText(value), L"", 120.0f, true,
                                     minimum, maximum,
                                     field.step.value_or(1));
}

// A multiSelect's or radio group's expander, its rows `controls`. Disabled,
// the controls gray out but the expander still opens, to show the choice.
std::unique_ptr<Widget>
ChoiceExpander(const Engine &engine, const SettingsField &field,
               std::vector<std::unique_ptr<Widget>> controls, bool disabled) {
    auto expander = std::make_unique<SettingsExpander>(
        L'\0', nullptr, Widen(field.label), Widen(field.description), nullptr,
        false);
    // With no options there is nothing to open.
    expander->enabled = !controls.empty();
    for (auto &control : controls) {
        control->enabled = !disabled;
        expander->AddItem(
            std::make_unique<ExpanderItem>(L"", L"", std::move(control), true));
    }
    expander->language = engine.language;
    return expander;
}

// The field's control in its card; null for a system field the host has
// nothing for.
std::unique_ptr<Widget> FieldWidget(const Engine &engine,
                                    const SettingsField &field) {
    // The only system field the manifest parser keeps, drawn in the UI's
    // language.
    if (field.type == "system") {
        return engine.associatedAvailable ? PredictionCard(engine.associatedMode)
                                          : nullptr;
    }
    bool disabled = Holds(engine, field.disabledWhen);
    std::vector<std::unique_ptr<Widget>> controls;
    if (field.type == "multiSelect") {
        std::vector<bool> chosen = ChosenOptions(engine, field);
        std::vector<std::wstring> labels = OptionLabels(field);
        for (size_t i = 0; i < labels.size(); i++) {
            controls.push_back(
                std::make_unique<CheckBox>(std::move(labels[i]), chosen[i]));
        }
        return ChoiceExpander(engine, field, std::move(controls), disabled);
    }
    if (field.type == "picker" &&
        field.style == MacishType::PickerStyle::RadioGroup) {
        if (!field.options.empty()) {
            controls.push_back(std::make_unique<RadioButtons>(
                OptionLabels(field), ChosenOption(engine, field)));
            controls.back()->name = Widen(field.label);
        }
        return ChoiceExpander(engine, field, std::move(controls), disabled);
    }
    std::unique_ptr<Widget> control;
    bool fixed = false;
    if (field.type == "toggle") {
        const bool *on = ValueAs<bool>(engine, field.key);
        control = std::make_unique<ToggleSwitch>(on != nullptr && *on, nullptr);
    } else if (field.type == "textField") {
        const std::string *text = ValueAs<std::string>(engine, field.key);
        control = std::make_unique<TextBox>(
            text != nullptr ? Widen(*text) : std::wstring(),
            Widen(field.placeholder), 200.0f, false);
    } else if (field.type == "number") {
        const double *number = ValueAs<double>(engine, field.key);
        control = NumberBox(field, number != nullptr ? *number : 0, &fixed);
    } else if (field.type == "picker") {
        fixed = field.options.empty();
        control = std::make_unique<ComboBox>(OptionLabels(field),
                                             ChosenOption(engine, field));
    } else {
        return nullptr;
    }
    std::unique_ptr<Widget> card = std::make_unique<SettingsCard>(
        L'\0', Widen(field.label), Widen(field.description), std::move(control));
    card->enabled = !fixed && !disabled;
    card->language = engine.language;
    return card;
}

int SelectionKeysIndex(AssociatedSelectionKeys keys) {
    switch (keys) {
    case AssociatedSelectionKeys::FollowEngine:
        return 0;
    case AssociatedSelectionKeys::Numbers:
        return 1;
    case AssociatedSelectionKeys::ShiftNumbers:
        return 2;
    }
    return 0;
}

void GeneralPage(Widget &page) {
    const SettingsSnapshot &settings = Settings();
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
        ArrangeByEngineOrder(Engines(), order,
                             [](const Engine &engine) -> const std::wstring & {
                                 return engine.id;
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
        std::make_unique<ToggleSwitch>(settings.engineAlertSounds, nullptr)));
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
            SelectionKeysIndex(settings.associatedModeSelectionKeys))));
    page.Add(std::make_unique<SectionHeader>(
        LoadResourceString(IDS_EXTERNAL_ENGINES)));
    page.Add(std::make_unique<SettingsCard>(
        L'\xE895', LoadResourceString(IDS_RELOAD_AUTOMATICALLY),
        LoadResourceString(IDS_RELOAD_AUTOMATICALLY_DESCRIPTION),
        std::make_unique<ToggleSwitch>(settings.autoReloadOnEngineModified,
                                       nullptr)));
}

void EnginePage(Widget &page, Engine &engine) {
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
    if (engine.native) {
        if (engine.associatedAvailable) {
            page.Add(std::make_unique<SectionHeader>(
                LoadResourceString(IDS_TYPING)));
            page.Add(PredictionCard(engine.associatedMode));
        }
        return;
    }
    if (!engine.js) {
        return;
    }
    for (const auto &section : engine.js->manifest.settingsSections) {
        std::vector<std::unique_ptr<Widget>> widgets;
        for (const SettingsField &field : section.fields) {
            if (Holds(engine, field.hiddenWhen)) {
                continue;
            }
            if (std::unique_ptr<Widget> widget = FieldWidget(engine, field)) {
                widgets.push_back(std::move(widget));
            }
        }
        // A section with every field hidden collapses.
        if (widgets.empty()) {
            continue;
        }
        page.Add(std::make_unique<SectionHeader>(Widen(section.title)))
            ->language = engine.language;
        for (auto &widget : widgets) {
            page.Add(std::move(widget));
        }
        if (!section.description.empty()) {
            page.Add(
                std::make_unique<SectionFooter>(Widen(section.description)))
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
