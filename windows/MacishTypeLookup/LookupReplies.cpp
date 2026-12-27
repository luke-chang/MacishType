#include "LookupReplies.h"

#include <algorithm>
#include <cwctype>

#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

// In UTF-16 code units: far past the characters a lookup answers, and within
// a pipe message however they are escaped.
constexpr size_t c_MaxTextUnits = 4096;

const std::vector<JsonValue> &Items(const JsonValue &object,
                                    std::string_view name) {
    static const std::vector<JsonValue> c_None;
    const JsonValue *field = object.Field(name);
    return field != nullptr && field->IsArray() ? field->items : c_None;
}

// Spaces and controls, and what stands for an object, such as a picture, amid
// selected text.
bool IsBlank(wchar_t unit) {
    return std::iswspace(unit) != 0 || unit < 0x20 ||
           (unit >= 0x7F && unit < 0xA0) || unit == 0xFFFC;
}

std::wstring OneLine(std::wstring text) {
    std::ranges::replace_if(
        text, [](wchar_t unit) { return unit != 0x3000 && IsBlank(unit); },
        L' ');
    constexpr wchar_t c_Blank[] = L" \x3000";
    text.erase(text.find_last_not_of(c_Blank) + 1);
    text.erase(0, text.find_first_not_of(c_Blank));
    return text;
}

} // namespace

std::string LookupEnginesRequest(HWND window) {
    return CallbackRequest("lookupEngines", window) + '}';
}

std::string LookupRequest(HWND window, std::wstring_view engineId,
                          std::wstring_view text, uint32_t from) {
    if (text.size() > c_MaxTextUnits) {
        text = text.substr(0, c_MaxTextUnits);
        if (IS_HIGH_SURROGATE(text.back())) {
            text.remove_suffix(1);
        }
    }
    std::string json = CallbackRequest("lookup", window);
    json += R"(,"engine":)";
    AppendJsonString(json, Narrow(engineId));
    json += R"(,"text":)";
    AppendJsonString(json, Narrow(text));
    json += R"(,"from":)";
    json += std::to_string(from);
    json += '}';
    return json;
}

std::optional<LookupEngines> ParseLookupEngines(const std::string &json) {
    JsonValue reply;
    if (!ParseJson(json, &reply) || !reply.BoolField("ok")) {
        return std::nullopt;
    }
    LookupEngines list;
    list.lastUsed = Widen(reply.StringField("lastUsed"));
    for (const JsonValue &engine : Items(reply, "engines")) {
        list.engines.push_back({Widen(engine.StringField("id")),
                                Widen(engine.StringField("name")),
                                Widen(engine.StringField("label"))});
    }
    if (const JsonValue *open = reply.Field("open");
        open != nullptr && open->IsObject()) {
        list.open = {Widen(open->StringField("engine")),
                     OneLine(Widen(open->StringField("text")))};
    }
    return list;
}

std::optional<LookupAnswer> ParseLookupAnswer(const std::string &json) {
    JsonValue reply;
    if (!ParseJson(json, &reply)) {
        return std::nullopt;
    }
    LookupAnswer answer;
    if (!reply.BoolField("ok")) {
        if (reply.StringField("error") != "unavailable") {
            return std::nullopt;
        }
        return answer;
    }
    const std::string &state = reply.StringField("state");
    if (state == "preparing") {
        answer.state = LookupAnswer::State::Preparing;
    } else if (state == "failed") {
        answer.state = LookupAnswer::State::Failed;
    } else if (state == "ready") {
        answer.state = LookupAnswer::State::Ready;
    } else {
        return std::nullopt;
    }
    for (const JsonValue &item : Items(reply, "rows")) {
        LookupRow row;
        row.text = Widen(item.StringField("text"));
        for (const JsonValue &code : Items(item, "codes")) {
            row.codes.push_back({WidenLine(code.StringField("code")),
                                 WidenLine(code.StringField("annotation"))});
        }
        answer.rows.push_back(std::move(row));
    }
    if (reply.Field("next") != nullptr) {
        answer.next = reply.Uint32Field("next");
    }
    return answer;
}

} // namespace MacishType::Windows
