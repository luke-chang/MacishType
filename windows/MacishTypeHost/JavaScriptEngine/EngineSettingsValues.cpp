#include "EngineSettingsValues.h"

#include "../../Common/JsonWriter.h"

namespace MacishType::Windows {

namespace {

// The JSON the engine receives for `field`; empty leaves the key out. The
// only system field the manifest parser keeps is enableAssociatedMode,
// which needs the language's dictionary.
std::string FieldValueJson(const MacishType::SettingsField &field,
                           bool associatedAvailable) {
    if (field.type == "system" && !associatedAvailable) {
        return {};
    }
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
            if (field.type == "system") {
                return field.defaultJson == "true";
            }
        }
    }
    return false;
}

} // namespace MacishType::Windows
