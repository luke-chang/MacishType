#include "App.h"

#include <algorithm>
#include <limits>
#include <variant>

#include "MacishType/CandidateWindowConfig.h"
#include "MacishType/IndexLabels.h"

#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineSettingsValues.h"
#include "../MacishTypeHost/SettingsStore.h"
#include "../MacishTypeUI/Controls/Button.h"
#include "../MacishTypeUI/Controls/CheckBox.h"
#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/ExpanderItem.h"
#include "../MacishTypeUI/Controls/InfoBar.h"
#include "../MacishTypeUI/Controls/RadioButtons.h"
#include "../MacishTypeUI/Controls/SectionFooter.h"
#include "../MacishTypeUI/Controls/SectionHeader.h"
#include "../MacishTypeUI/Controls/SettingsCard.h"
#include "../MacishTypeUI/Controls/SettingsExpander.h"
#include "../MacishTypeUI/Controls/StackPanel.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Controls/ToggleSwitch.h"
#include "SettingsWriter.h"

namespace MacishType::Windows {

namespace {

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

// The multiSelect's options the value the engine reads holds, in its order.
std::vector<size_t> ChosenOptions(const Engine &engine,
                                  const SettingsField &field) {
    std::vector<size_t> chosen;
    if (const auto *items =
            ValueAs<std::vector<MacishType::JsonValue>>(engine, field.key)) {
        for (const MacishType::JsonValue &item : *items) {
            if (std::optional<size_t> index = OptionIndex(field, item)) {
                chosen.push_back(*index);
            }
        }
    }
    return chosen;
}

// Disabled whatever the conditions say: nothing to choose, or bounds the
// wrong way round, which no value fits, so the engine keeps its default.
bool Fixed(const SettingsField &field) {
    if (field.type == "picker" || field.type == "multiSelect") {
        return field.options.empty();
    }
    return field.type == "number" && field.min && field.max &&
           *field.min > *field.max;
}

std::string NumberJson(double value) {
    std::string json;
    AppendJsonNumber(json, value);
    return json;
}

// The font sizes offered, with the engine's own among them when it is
// another.
std::vector<int> FontSizes(const Engine &engine) {
    std::vector<int> sizes = {14, 16, 18, 24, 36};
    if (auto place = std::lower_bound(sizes.begin(), sizes.end(),
                                      engine.fontSize);
        place == sizes.end() || *place != engine.fontSize) {
        sizes.insert(place, engine.fontSize);
    }
    return sizes;
}

// The associated-mode window the host gives the engine
// (EngineSession::EffectiveConfiguration), from what the manifest declares:
// what the engine writes as it runs is not seen here. A value the host
// refuses keeps the default, as there.
MacishType::CandidateWindowConfig AssociatedWindow(const Engine &engine) {
    // A failed parse can leave part of the value behind.
    JsonValue declared;
    if (!engine.js ||
        !ParseJson(engine.js->manifest.candidateWindowJson, &declared)) {
        declared = {};
    }
    MacishType::CandidateWindowConfig config;
    if (const JsonValue *labels = declared.Field("indexLabels");
        labels != nullptr && labels->type == JsonValue::Type::String &&
        std::ranges::all_of(labels->text, MacishType::isValidIndexLabel)) {
        config.indexLabels = labels->text;
    }
    config.indexLabelDigitsRequireShift =
        declared.BoolField("indexLabelDigitsRequireShift");
    // JS engines and the example engine report no code keys
    // (InputEngine::AssociatedSelectionKeyConflicts).
    return MacishType::withAssociatedSelectionKeys(
        std::move(config), Settings().associatedModeSelectionKeys,
        MacishType::parseAssociatedIndexLabels(
            declared.StringField("associatedModeIndexLabels")),
        "");
}

// Which keys select the engine's completions.
std::wstring PredictionKeysText(const Engine &engine) {
    MacishType::CandidateWindowConfig window = AssociatedWindow(engine);
    if (window.indexLabels.empty()) {
        return LoadResourceString(IDS_PREDICTIONS_ARROW_KEYS);
    }
    // The requirement governs digit labels only; other labels select with
    // their plain key.
    if (window.indexLabelDigitsRequireShift &&
        std::ranges::all_of(window.indexLabels,
                            MacishType::isDigitIndexLabel)) {
        return LoadResourceString(IDS_PREDICTIONS_SHIFT_NUMBER_KEYS);
    }
    if (window.indexLabels == MacishType::kDigitIndexLabels) {
        return LoadResourceString(IDS_PREDICTIONS_NUMBER_KEYS);
    }
    return FormatString(LoadResourceString(IDS_PREDICTIONS_LABEL_KEYS),
                        Widen(window.indexLabels));
}

// An engine's settings, each written as the user changes it, grayed out and
// hidden as its conditions call for.
class EnginePage : public StackPanel {
public:
    explicit EnginePage(const Engine &engine);

private:
    // What the page shows of a field: its card or expander, and an
    // expander's rows, which gray out on their own.
    struct FieldView {
        // Among _declared.
        const SettingsField *field = nullptr;
        Widget *widget = nullptr;
        std::vector<Widget *> rows;
    };
    struct SectionView {
        Widget *header = nullptr;
        Widget *footer = nullptr;
        std::vector<FieldView> fields;
    };

    // The field `declared` as the engine declares it now; null once it does
    // not, or the engine is gone.
    const SettingsField *CurrentField(const SettingsField &declared) const;
    // What the host says of a failed or stale engine, with a button to
    // reload it; none otherwise.
    std::unique_ptr<Widget> LoadBar(const Engine &engine);
    void Reload();
    std::unique_ptr<Widget> FontSizeCard(const Engine &engine);
    std::unique_ptr<Widget> PredictionCard(const Engine &engine);
    // The field's widget, made to write what the user changes; none for a
    // system field the host has nothing for.
    std::unique_ptr<Widget> FieldWidget(const Engine &engine, FieldView &view);
    // A multiSelect's or radio group's expander, its rows `controls`.
    std::unique_ptr<Widget>
    ChoiceExpander(const Engine &engine, FieldView &view,
                   std::vector<std::unique_ptr<Widget>> controls);
    void WriteField(const SettingsField &field, const std::string &valueJson);
    void WriteOption(const SettingsField &field, int index);
    // After a write the page shows what the new values call for.
    void Written(bool written);
    // Grays out, hides and collapses what the engine's values call for;
    // true when that changed anything.
    bool ApplyConditions();

    std::wstring _engineId;
    // What the manifest declared as the page was built: the engine can be
    // read again before the page is.
    const std::vector<MacishType::SettingsSection> _declared;
    std::vector<SectionView> _sections;
    Widget *_reload = nullptr;
};

EnginePage::EnginePage(const Engine &engine)
    : StackPanel(4.0f), _engineId(engine.id),
      _declared(engine.js ? engine.js->manifest.settingsSections
                          : std::vector<MacishType::SettingsSection>()) {
    if (std::unique_ptr<Widget> bar = LoadBar(engine)) {
        Add(std::move(bar));
    }
    Add(std::make_unique<SettingsCard>(
        L'\xE73E', LoadResourceString(IDS_ENABLE_ENGINE),
        LoadResourceString(IDS_ENABLE_ENGINE_DESCRIPTION),
        std::make_unique<ToggleSwitch>(engine.enabled, [this](bool on) {
            Written(WriteEngineEnabled(_engineId, on));
            RebuildPane();
        })));
    // A size the manifest declares leaves the user nothing to choose.
    if (!engine.js || !engine.js->manifest.candidateWindowHasFontSize) {
        Add(std::make_unique<SectionHeader>(
            LoadResourceString(IDS_CANDIDATE_WINDOW)));
        Add(FontSizeCard(engine));
    }
    if (engine.native && engine.associatedAvailable) {
        Add(std::make_unique<SectionHeader>(LoadResourceString(IDS_TYPING)));
        Add(PredictionCard(engine));
    }
    for (const MacishType::SettingsSection &declared : _declared) {
        SectionView section;
        section.header =
            Add(std::make_unique<SectionHeader>(Widen(declared.title)));
        section.header->language = engine.language;
        for (const SettingsField &field : declared.fields) {
            FieldView view{&field};
            if (auto widget = FieldWidget(engine, view)) {
                view.widget = Add(std::move(widget));
                section.fields.push_back(std::move(view));
            }
        }
        if (!declared.description.empty()) {
            section.footer = Add(
                std::make_unique<SectionFooter>(Widen(declared.description)));
            section.footer->language = engine.language;
        }
        _sections.push_back(std::move(section));
    }
    ApplyConditions();
}

const SettingsField *
EnginePage::CurrentField(const SettingsField &declared) const {
    const Engine *engine = FindEngine(Engines(), _engineId);
    if (engine == nullptr || !engine->js) {
        return nullptr;
    }
    for (const auto &section : engine->js->manifest.settingsSections) {
        for (const SettingsField &field : section.fields) {
            if (field.key == declared.key && field.type == declared.type) {
                return &field;
            }
        }
    }
    return nullptr;
}

std::unique_ptr<Widget> EnginePage::LoadBar(const Engine &engine) {
    bool failed = engine.load.state == LoadState::Failed;
    if (!failed && engine.load.state != LoadState::Stale) {
        return nullptr;
    }
    auto reload = std::make_unique<Button>(LoadResourceString(IDS_RELOAD),
                                           false, [this] { Reload(); });
    // Off until the host has served the reload asked for.
    reload->enabled = engine.reloadRequest == 0;
    _reload = reload.get();
    return std::make_unique<InfoBar>(
        failed ? Look::InfoBarSeverity::Error
               : Look::InfoBarSeverity::Informational,
        LoadResourceString(failed ? IDS_LOAD_FAILED : IDS_FILES_CHANGED),
        failed ? engine.load.error : std::wstring(), std::move(reload));
}

void EnginePage::Reload() {
    if (RequestReload(_engineId)) {
        _reload->enabled = false;
        Invalidate();
    }
}

std::unique_ptr<Widget> EnginePage::FontSizeCard(const Engine &engine) {
    std::vector<int> sizes = FontSizes(engine);
    std::vector<std::wstring> labels;
    for (int size : sizes) {
        labels.push_back(std::to_wstring(size));
    }
    int chosen = static_cast<int>(
        std::find(sizes.begin(), sizes.end(), engine.fontSize) - sizes.begin());
    return std::make_unique<SettingsCard>(
        L'\xE8D2', LoadResourceString(IDS_FONT_SIZE), L"",
        std::make_unique<ComboBox>(
            std::move(labels), chosen, [this, sizes](int index) {
                Written(WriteFontSize(_engineId,
                                      sizes[static_cast<size_t>(index)]));
            }));
}

std::unique_ptr<Widget> EnginePage::PredictionCard(const Engine &engine) {
    return std::make_unique<SettingsCard>(
        L'\0', LoadResourceString(IDS_PREDICTIONS), PredictionKeysText(engine),
        std::make_unique<ToggleSwitch>(
            engine.associatedMode, [this](bool on) {
                if (const Engine *now = FindEngine(Engines(), _engineId)) {
                    Written(WriteAssociatedMode(_engineId, on,
                                                now->associatedDefault));
                }
            }));
}

std::unique_ptr<Widget>
EnginePage::ChoiceExpander(const Engine &engine, FieldView &view,
                           std::vector<std::unique_ptr<Widget>> controls) {
    auto expander = std::make_unique<SettingsExpander>(
        L'\0', nullptr, Widen(view.field->label),
        Widen(view.field->description), nullptr, false);
    for (auto &control : controls) {
        view.rows.push_back(control.get());
        expander->AddItem(
            std::make_unique<ExpanderItem>(L"", L"", std::move(control), true));
    }
    expander->language = engine.language;
    return expander;
}

std::unique_ptr<Widget> EnginePage::FieldWidget(const Engine &engine,
                                                FieldView &view) {
    // _declared's, so the controls can hold on to it.
    const SettingsField &field = *view.field;
    // The only system field the manifest parser keeps, drawn in the UI's
    // language.
    if (field.type == "system") {
        return engine.associatedAvailable ? PredictionCard(engine) : nullptr;
    }
    std::vector<std::unique_ptr<Widget>> controls;
    if (field.type == "multiSelect") {
        std::vector<size_t> chosen = ChosenOptions(engine, field);
        std::vector<std::wstring> labels = OptionLabels(field);
        for (size_t i = 0; i < labels.size(); i++) {
            bool checked =
                std::find(chosen.begin(), chosen.end(), i) != chosen.end();
            controls.push_back(std::make_unique<CheckBox>(
                std::move(labels[i]), checked, [this, &field, i](bool on) {
                    const Engine *now = FindEngine(Engines(), _engineId);
                    const SettingsField *current = CurrentField(field);
                    const std::string &toggled = field.options[i].valueJson;
                    if (now == nullptr || current == nullptr ||
                        std::ranges::find(
                            current->options, toggled,
                            &MacishType::SettingsFieldOption::valueJson) ==
                            current->options.end()) {
                        return;
                    }
                    // Kept in the order chosen, a new choice last.
                    std::vector<std::string> held;
                    for (size_t option : ChosenOptions(*now, *current)) {
                        held.push_back(current->options[option].valueJson);
                    }
                    std::erase(held, toggled);
                    if (on) {
                        held.push_back(toggled);
                    }
                    std::string json = "[";
                    for (const std::string &value : held) {
                        if (json.size() > 1) {
                            json += ',';
                        }
                        json += value;
                    }
                    WriteField(field, json + ']');
                }));
        }
        return ChoiceExpander(engine, view, std::move(controls));
    }
    if (field.type == "picker" &&
        field.style == MacishType::PickerStyle::RadioGroup) {
        if (!field.options.empty()) {
            controls.push_back(std::make_unique<RadioButtons>(
                OptionLabels(field), ChosenOption(engine, field),
                [this, &field](int index) { WriteOption(field, index); }));
            controls.back()->name = Widen(field.label);
        }
        return ChoiceExpander(engine, view, std::move(controls));
    }
    std::unique_ptr<Widget> control;
    if (field.type == "toggle") {
        const bool *on = ValueAs<bool>(engine, field.key);
        control = std::make_unique<ToggleSwitch>(
            on != nullptr && *on, [this, &field](bool now) {
                WriteField(field, now ? "true" : "false");
            });
    } else if (field.type == "textField") {
        const std::string *text = ValueAs<std::string>(engine, field.key);
        auto box = std::make_unique<TextBox>(
            text != nullptr ? Widen(*text) : std::wstring(),
            Widen(field.placeholder), 200.0f, false);
        box->onCommit = [this, &field, box = box.get()] {
            std::string json;
            AppendJsonString(json, Narrow(box->Text()));
            WriteField(field, json);
        };
        control = std::move(box);
    } else if (field.type == "number") {
        constexpr double c_Unbounded = std::numeric_limits<double>::max();
        const double *number = ValueAs<double>(engine, field.key);
        JsonValue fallback;
        ParseJson(field.defaultJson, &fallback);
        auto box = std::make_unique<TextBox>(
            Widen(NumberJson(number != nullptr ? *number : 0)), L"", 120.0f,
            true, field.min.value_or(-c_Unbounded),
            field.max.value_or(c_Unbounded), field.step.value_or(1),
            fallback.number);
        box->onCommit = [this, &field, box = box.get()] {
            WriteField(field, NumberJson(box->CommittedNumber()));
        };
        control = std::move(box);
    } else if (field.type == "picker") {
        control = std::make_unique<ComboBox>(
            OptionLabels(field), ChosenOption(engine, field),
            [this, &field](int index) { WriteOption(field, index); });
    } else {
        return nullptr;
    }
    auto card = std::make_unique<SettingsCard>(
        L'\0', Widen(field.label), Widen(field.description), std::move(control));
    card->language = engine.language;
    return card;
}

void EnginePage::WriteField(const SettingsField &field,
                            const std::string &valueJson) {
    if (const SettingsField *current = CurrentField(field)) {
        Written(WriteManifestSetting(_engineId, *current, valueJson));
    }
}

void EnginePage::WriteOption(const SettingsField &field, int index) {
    WriteField(field, field.options[static_cast<size_t>(index)].valueJson);
}

void EnginePage::Written(bool written) {
    SettingsWritten(written);
    if (written && ApplyConditions()) {
        Invalidate();
        RaiseStructureChanged(OwnerWindow());
    }
}

bool EnginePage::ApplyConditions() {
    const Engine *engine = FindEngine(Engines(), _engineId);
    if (engine == nullptr) {
        return false;
    }
    bool changed = false;
    for (SectionView &section : _sections) {
        bool shown = false;
        for (FieldView &view : section.fields) {
            const SettingsField &field = *view.field;
            bool hidden = Holds(*engine, field.hiddenWhen);
            bool disabled = Fixed(field) || Holds(*engine, field.disabledWhen);
            changed |= SetShown(view.widget, !hidden);
            // An expander keeps opening to show the choice; its rows gray.
            std::vector<Widget *> grayed = view.rows;
            if (grayed.empty()) {
                grayed.push_back(view.widget);
            }
            for (Widget *widget : grayed) {
                changed |= widget->enabled == disabled;
                widget->enabled = !disabled;
            }
            shown = shown || !hidden;
        }
        // A section with every field hidden collapses.
        changed |= SetShown(section.header, shown);
        if (section.footer != nullptr) {
            changed |= SetShown(section.footer, shown);
        }
    }
    return changed;
}

} // namespace

std::unique_ptr<Widget> BuildEnginePage(const Engine &engine) {
    return std::make_unique<EnginePage>(engine);
}

} // namespace MacishType::Windows
