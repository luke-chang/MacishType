#include "EngineSettingsValues.h"

#include <cmath>
#include <optional>

#include "../../Common/JsonReader.h"
#include "../../Common/JsonWriter.h"

namespace MacishType::Windows {

namespace {

std::optional<JsonValue> ParseDefault(const MacishType::SettingsField &field) {
    if (field.defaultJson.empty()) {
        return std::nullopt;
    }
    JsonValue value;
    if (!ParseJson(field.defaultJson, &value)) {
        return std::nullopt;
    }
    return value;
}

bool BoolDefault(const MacishType::SettingsField &field) {
    std::optional<JsonValue> value = ParseDefault(field);
    return value && value->type == JsonValue::Type::Boolean && value->boolean;
}

// The option a picker default names, by index or by token; else the first.
const MacishType::SettingsFieldOption *
PickerDefault(const MacishType::SettingsField &field) {
    if (field.options.empty()) {
        return nullptr;
    }
    if (std::optional<JsonValue> value = ParseDefault(field)) {
        if (value->type == JsonValue::Type::Number) {
            double index = value->number;
            if (index >= 0 && index == std::floor(index) &&
                index < static_cast<double>(field.options.size())) {
                return &field.options[static_cast<size_t>(index)];
            }
        } else if (value->type == JsonValue::Type::String) {
            for (const auto &option : field.options) {
                if (option.token == value->text) {
                    return &option;
                }
            }
        }
    }
    return &field.options.front();
}

// The JSON the engine receives for `field`; empty leaves the key out.
std::string FieldValueJson(const MacishType::SettingsField &field,
                           bool associatedAvailable) {
    if (field.type == "system") {
        if (field.key != "enableAssociatedMode" || !associatedAvailable) {
            return {};
        }
        return BoolDefault(field) ? "true" : "false";
    }
    if (field.type == "toggle") {
        return BoolDefault(field) ? "true" : "false";
    }
    if (field.type == "textField") {
        std::optional<JsonValue> value = ParseDefault(field);
        std::string json = "\"";
        if (value && value->type == JsonValue::Type::String) {
            AppendJsonEscaped(json, value->text);
        }
        json += '"';
        return json;
    }
    if (field.type == "picker") {
        const MacishType::SettingsFieldOption *chosen = PickerDefault(field);
        return chosen != nullptr ? chosen->valueJson : std::string();
    }
    // number, multiSelect, and anything newer: the declared default as is.
    return field.defaultJson;
}

} // namespace

std::string
DefaultSettingsValuesJson(const MacishType::ManifestData &manifest,
                          bool associatedAvailable) {
    std::string json = "{";
    bool first = true;
    for (const auto &section : manifest.settingsSections) {
        for (const auto &field : section.fields) {
            std::string value = FieldValueJson(field, associatedAvailable);
            if (value.empty()) {
                continue;
            }
            if (!first) {
                json += ',';
            }
            first = false;
            json += '"';
            AppendJsonEscaped(json, field.key);
            json += "\":";
            json += value;
        }
    }
    json += '}';
    return json;
}

bool DefaultAssociatedModeEnabled(const MacishType::ManifestData &manifest,
                                  bool associatedAvailable) {
    if (!associatedAvailable) {
        return false;
    }
    for (const auto &section : manifest.settingsSections) {
        for (const auto &field : section.fields) {
            if (field.type == "system" &&
                field.key == "enableAssociatedMode") {
                return BoolDefault(field);
            }
        }
    }
    return false;
}

} // namespace MacishType::Windows
