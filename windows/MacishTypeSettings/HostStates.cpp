#include "HostStates.h"

#include "../Common/JsonReader.h"
#include "../Common/SettingsNames.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

std::optional<LoadState> StateNamed(const std::string &name) {
    if (name == "loaded") {
        return LoadState::Loaded;
    }
    if (name == "stale") {
        return LoadState::Stale;
    }
    if (name == "failed") {
        return LoadState::Failed;
    }
    return std::nullopt;
}

} // namespace

std::optional<HostStates> ParseHostStates(const std::string &json) {
    JsonValue reply;
    if (!ParseJson(json, &reply) || !reply.BoolField("ok")) {
        return std::nullopt;
    }
    HostStates states;
    if (const JsonValue *requests = reply.Field("requests");
        requests != nullptr && requests->IsObject()) {
        for (const auto &[name, counter] : requests->fields) {
            if (counter.type == JsonValue::Type::Number &&
                counter.number >= 0 &&
                counter.number <
                    static_cast<double>(SettingsNames::c_RequestLimit)) {
                states.requests[Widen(name)] =
                    static_cast<uint64_t>(counter.number);
            }
        }
    }
    if (const JsonValue *engines = reply.Field("engines");
        engines != nullptr && engines->IsArray()) {
        for (const JsonValue &engine : engines->items) {
            std::optional<LoadState> state =
                StateNamed(engine.StringField("state"));
            if (!state) {
                continue;
            }
            EngineLoad &load = states.engines[Widen(engine.StringField("id"))];
            load.state = *state;
            if (*state == LoadState::Failed) {
                load.error = Widen(engine.StringField("error"));
            }
        }
    }
    return states;
}

} // namespace MacishType::Windows
