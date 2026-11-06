#include "SettingsEdits.h"

#include <utility>

#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"

namespace MacishType::Windows {

std::string WithManifestSetting(const std::string &stored,
                                const std::string &key,
                                const std::optional<std::string> &valueJson) {
    JsonValue object;
    if (!ParseJson(stored, &object) || !object.IsObject()) {
        object = JsonValue();
        object.type = JsonValue::Type::Object;
    }
    std::optional<JsonValue> value;
    if (valueJson) {
        value.emplace();
        if (!ParseJson(*valueJson, &*value)) {
            return stored;
        }
    }
    // The key keeps its place, its repeats folded into one.
    std::vector<std::pair<std::string, JsonValue>> fields;
    for (auto &field : object.fields) {
        if (field.first != key) {
            fields.push_back(std::move(field));
        } else if (value) {
            fields.emplace_back(key, std::move(*value));
            value.reset();
        }
    }
    if (value) {
        fields.emplace_back(key, std::move(*value));
    }
    object.fields = std::move(fields);
    std::string json;
    AppendJson(json, object);
    return json;
}

} // namespace MacishType::Windows
