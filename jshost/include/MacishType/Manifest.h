#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Condition.h"

namespace MacishType {

// One choice of a picker field. `token` identifies the option in host
// storage and in the configtool enum: the manifest tag when declared, else
// a plain string value, else the plain text literal, else the value's
// canonical JSON. `valueJson` is what the engine receives when chosen.
struct SettingsFieldOption {
    std::string token;
    std::string label;
    std::string valueJson;

    bool operator==(const SettingsFieldOption &) const = default;
};

// How a picker shows its options; the manifest's "auto" is already
// resolved by the option count.
enum class PickerStyle { Menu, RadioGroup };

// One manifest settings field, labels already locale-resolved. Numeric
// properties stay raw doubles; integrality checks and rounding are the
// consumer's concern.
struct SettingsField {
    std::string key;
    std::string type;
    std::string label;
    std::string description;
    std::string placeholder;
    // What the engine reads while the user has changed nothing: the
    // declared default, or the type's fallback, with option references
    // (index or tag) replaced by those options' values.
    std::string defaultJson;
    // The options a picker or multiSelect default names, as indices into
    // `options`; a picker with options always has exactly one.
    std::vector<size_t> defaultOptions;
    // For evaluateCondition over the current settings values, which it
    // looks up by settings key.
    std::optional<Condition> disabledWhen;
    std::optional<Condition> hiddenWhen;
    // The same conditions as sentences, for a host that shows them instead
    // of evaluating them (fcitx5's option tooltip).
    std::string disabledWhenText;
    std::string hiddenWhenText;
    std::vector<SettingsFieldOption> options;
    // For a picker only.
    PickerStyle style = PickerStyle::Menu;
    std::optional<double> min;
    std::optional<double> max;
    std::optional<double> step;

    bool operator==(const SettingsField &) const = default;
};

struct SettingsSection {
    std::string title;
    // Shown below the section; empty when absent.
    std::string description;
    std::vector<SettingsField> fields;

    bool operator==(const SettingsSection &) const = default;
};

// One manifest `menu` item. A divider carries only `hiddenWhen`, so it can
// disappear with the group it separates.
struct MenuItemData {
    bool divider = false;
    std::string key;
    // Locale-resolved at parse time, like settings labels.
    std::string label;
    bool defaultValue = false;
    std::optional<Condition> disabledWhen;
    std::optional<Condition> hiddenWhen;

    bool operator==(const MenuItemData &) const = default;
};

// One manifest `credits` entry, its texts already locale-resolved.
struct CreditData {
    std::string name;
    // Empty when absent.
    std::string description;
    std::string license;
    // What opens for the terms, safe to hand to the system: an https URL, or
    // the full path of a .txt file in the engine folder. Empty when the
    // manifest gives none, or one that is neither.
    std::string target;

    bool operator==(const CreditData &) const = default;
};

// The subset of manifest.json the C++ side needs. The JS host re-parses the
// raw JSON in the engine's own context for everything bridge-visible.
struct ManifestData {
    // Entry module path relative to the engine folder. Required by the
    // contract (macOS rejects a manifest without it); parseManifest fails
    // when it is missing, so it is never empty here.
    std::string entry;
    // Locale-resolved manifest name; empty when the manifest omits it.
    std::string displayName;
    // Optional short panel text from manifest `label`; empty means derive
    // one from the display name.
    std::string label;
    // Optional panel icon base name (extensionless, relative to the
    // engine folder) from manifest `icon`; empty means the default base
    // "icon". Hosts append platform-appropriate suffixes.
    std::string icon;
    // Manifest intendedLanguage (BCP 47, e.g. zh-Hant), trimmed; a host may
    // fill in its default when it is empty. Keys the per-language module
    // data files.
    std::string intendedLanguage;
    // Fcitx-style language code derived from intendedLanguage (e.g. zh_TW).
    std::string languageCode;
    // Full manifest settings schema; drives the per-IM configuration UI
    // and the values pushed to the engine.
    std::vector<SettingsSection> settingsSections;
    // Module names enabled via the manifest `modules` object.
    std::vector<std::string> enabledModules;
    // Raw JSON object of manifest `candidateWindow`; empty when absent.
    std::string candidateWindowJson;
    // Whether `candidateWindow.layoutDirection` is declared. When it is not,
    // the addon auto-generates a per-input-method orientation setting (macOS
    // parity), so the user picks the candidate direction.
    bool candidateWindowHasLayoutDirection = false;
    // Whether `candidateWindow.fontSize` declares a valid size, which wins
    // over the user's. Only when it does not does a host with a font size
    // setting offer it for the input method (macOS parity).
    bool candidateWindowHasFontSize = false;
    // Manifest `menu` items in declaration order, broken ones already
    // dropped and duplicate keys collapsed to the first declaration.
    std::vector<MenuItemData> menuItems;
    // Manifest `credits` entries in declaration order, broken ones already
    // dropped. Host-only.
    std::vector<CreditData> credits;
    // Whether manifest `capabilities.fullwidthInput` is declared. Host-only
    // (not exposed on the JS `manifest`); the host owns the full-width
    // behavior and its trigger.
    bool fullwidthInput = false;
    // Whether manifest `capabilities.reverseLookup` is declared. Host-only;
    // lists the engine's static reverseLookup in the Find Input Code surface.
    bool reverseLookup = false;
    // Tri-state manifest `capabilities.outputToSimplified`: true force-
    // enables, false force-disables, nullopt (absent or malformed) falls
    // back to the language gate. Host-only; see outputToSimplifiedRequested()
    // in shared's TraditionalToSimplified.h.
    std::optional<bool> outputToSimplified;

    bool operator==(const ManifestData &) const = default;
};

// The fcitx-style code for a BCP 47 `intendedLanguage` (zh-Hant is zh_TW).
std::string fcitxLanguageCode(const std::string &intendedLanguage);

// The character set every host accepts for an engine folder name. Also the
// set any name derived from an id must accept, so derived-name parsers
// cannot drift from discovery.
bool isValidEngineId(std::string_view name);

// Parses and validates manifest.json using a throwaway QuickJS context. The
// files `credits` names are looked up in its folder.
// `languages` are BCP 47 preferences used to resolve localized names.
// `error`, when given, receives why the manifest was rejected: the text of
// the notice logged.
std::optional<ManifestData>
parseManifest(const std::filesystem::path &manifestPath,
              const std::vector<std::string> &languages,
              std::string *error = nullptr);

// BCP 47 preferences via the installed PlatformInfo seam, most preferred
// first; empty when none is installed.
std::vector<std::string> preferredLanguages();

} // namespace MacishType
