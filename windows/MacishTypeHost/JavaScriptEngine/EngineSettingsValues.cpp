#include "EngineSettingsValues.h"

#include <charconv>
#include <cmath>
#include <iterator>
#include <map>
#include <set>
#include <string_view>

#include "../../Common/JsonWriter.h"
#include "../../Common/Log.h"

namespace MacishType::Windows {

namespace {

using Type = JsonValue::Type;

// The option of `field` whose value is `value`; null when none is.
const MacishType::SettingsFieldOption *
MatchingOption(const MacishType::SettingsField &field,
               const MacishType::JsonValue &value) {
    std::optional<size_t> index = OptionIndex(field, value);
    return index ? &field.options[*index] : nullptr;
}

// The value JSON.parse keeps for `key`: the last of any repeats.
const JsonValue *LastField(const JsonValue &object, std::string_view key) {
    for (auto it = object.fields.rbegin(); it != object.fields.rend(); ++it) {
        if (it->first == key) {
            return &it->second;
        }
    }
    return nullptr;
}

// The JSON the engine receives for `stored` as the value of `field`; empty
// when it does not fit the field. A multiSelect keeps the elements an
// option holds, and does not fit when it has elements but none of those.
std::string StoredValueJson(const MacishType::SettingsField &field,
                            const JsonValue &stored,
                            const std::string &engineId) {
    if (field.type == "toggle" && stored.type == Type::Boolean) {
        return stored.boolean ? "true" : "false";
    }
    if (field.type == "textField" && stored.type == Type::String) {
        std::string json = "\"";
        AppendJsonEscaped(json, stored.text);
        json += '"';
        return json;
    }
    if (field.type == "number" && stored.type == Type::Number &&
        std::isfinite(stored.number) &&
        (!field.min || stored.number >= *field.min) &&
        (!field.max || stored.number <= *field.max)) {
        char buffer[32];
        auto result = std::to_chars(std::begin(buffer), std::end(buffer),
                                    stored.number);
        return std::string(std::begin(buffer), result.ptr);
    }
    if (field.type == "picker") {
        const auto *option = MatchingOption(field, ComparableJson(stored));
        return option != nullptr ? option->valueJson : std::string();
    }
    if (field.type == "multiSelect" && stored.IsArray()) {
        std::string json = "[";
        size_t dropped = 0;
        for (const JsonValue &item : stored.items) {
            const auto *option = MatchingOption(field, ComparableJson(item));
            if (option == nullptr) {
                ++dropped;
                continue;
            }
            if (json.size() > 1) {
                json += ',';
            }
            json += option->valueJson;
        }
        json += ']';
        if (dropped > 0 && dropped == stored.items.size()) {
            return {};
        }
        if (dropped > 0) {
            MACISHTYPE_NOTICE() << engineId << ": settings: " << field.key
                                << " drops " << dropped
                                << " value(s) no option holds";
        }
        return json;
    }
    return {};
}

} // namespace

MacishType::JsonValue ComparableJson(const JsonValue &value) {
    MacishType::JsonValue result;
    switch (value.type) {
    case Type::Null:
        break;
    case Type::Boolean:
        result.data = value.boolean;
        break;
    case Type::Number:
        result.data = value.number;
        break;
    case Type::String:
        result.data = value.text;
        break;
    case Type::Array: {
        std::vector<MacishType::JsonValue> items;
        for (const JsonValue &item : value.items) {
            items.push_back(ComparableJson(item));
        }
        result.data = std::move(items);
        break;
    }
    case Type::Object: {
        std::map<std::string, MacishType::JsonValue> sorted;
        for (const auto &[key, field] : value.fields) {
            sorted.insert_or_assign(key, ComparableJson(field));
        }
        result.data = std::vector<std::pair<std::string, MacishType::JsonValue>>(
            std::make_move_iterator(sorted.begin()),
            std::make_move_iterator(sorted.end()));
        break;
    }
    }
    return result;
}

std::optional<size_t> OptionIndex(const MacishType::SettingsField &field,
                                  const MacishType::JsonValue &value) {
    for (size_t i = 0; i < field.options.size(); ++i) {
        JsonValue parsed;
        if (ParseJson(field.options[i].valueJson, &parsed) &&
            ComparableJson(parsed) == value) {
            return i;
        }
    }
    return std::nullopt;
}

bool ResolvedAssociatedMode(const MacishType::ManifestData &manifest,
                            bool associatedAvailable,
                            std::optional<bool> stored) {
    if (!associatedAvailable) {
        return false;
    }
    for (const auto &section : manifest.settingsSections) {
        for (const auto &field : section.fields) {
            // The only system field the manifest parser keeps.
            if (field.type == "system") {
                return stored.value_or(field.defaultJson == "true");
            }
        }
    }
    return false;
}

std::string SettingsValuesJson(const MacishType::ManifestData &manifest,
                               const std::string &storedJson,
                               std::optional<bool> associatedMode,
                               const std::string &engineId) {
    JsonValue stored;
    if (!storedJson.empty() &&
        (!ParseJson(storedJson, &stored) || !stored.IsObject())) {
        MACISHTYPE_NOTICE() << engineId
                            << ": settings: ignoring manifestSettings, not "
                               "a JSON object";
        stored = {};
    }
    std::set<std::string_view> declared;
    std::string json = "{";
    for (const auto &section : manifest.settingsSections) {
        for (const auto &field : section.fields) {
            declared.insert(field.key);
            std::string value;
            if (field.type == "system") {
                // Its value lives on the engine's key, not in the object.
                if (!associatedMode) {
                    continue;
                }
                value = *associatedMode ? "true" : "false";
            } else if (const JsonValue *entry = LastField(stored, field.key)) {
                value = StoredValueJson(field, *entry, engineId);
                if (value.empty()) {
                    MACISHTYPE_NOTICE() << engineId << ": settings: ignoring "
                                        << field.key << ", not a value for a "
                                        << field.type << " field";
                }
            }
            if (value.empty()) {
                value = field.defaultJson;
            }
            if (json.size() > 1) {
                json += ',';
            }
            json += '"';
            AppendJsonEscaped(json, field.key);
            json += "\":";
            json += value;
        }
    }
    json += '}';
    for (const auto &entry : stored.fields) {
        // Added once logged, so a repeated key logs once.
        if (declared.insert(entry.first).second) {
            MACISHTYPE_INFO() << engineId << ": settings: ignoring "
                              << entry.first << ", no field declares it";
        }
    }
    return json;
}

ResolvedEngineSettings
ResolveEngineSettings(const MacishType::ManifestData &manifest,
                      bool associatedAvailable,
                      std::optional<bool> storedAssociatedMode,
                      const std::string &storedJson,
                      const std::string &engineId) {
    ResolvedEngineSettings resolved;
    resolved.associatedMode = ResolvedAssociatedMode(
        manifest, associatedAvailable, storedAssociatedMode);
    resolved.valuesJson = SettingsValuesJson(
        manifest, storedJson,
        associatedAvailable ? std::optional(resolved.associatedMode)
                            : std::nullopt,
        engineId);
    return resolved;
}

} // namespace MacishType::Windows
