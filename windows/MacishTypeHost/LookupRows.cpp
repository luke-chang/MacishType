#include "LookupRows.h"

#include "../Common/JsonWriter.h"

namespace MacishType::Windows {

void AppendLookupRows(
    std::string &json, const std::vector<std::string> &characters, size_t from,
    const std::function<std::vector<ReverseCode>(const std::string &)> &codesOf,
    size_t limit, const std::function<bool()> &timeUp) {
    json += R"("rows":[)";
    size_t next = from;
    for (; next < characters.size() && (next == from || !timeUp()); ++next) {
        const size_t beforeRow = json.size();
        if (next > from) {
            json += ',';
        }
        json += R"({"text":)";
        AppendJsonString(json, characters[next]);
        json += R"(,"codes":[)";
        bool cut = false;
        for (const ReverseCode &code : codesOf(characters[next])) {
            const size_t beforeCode = json.size();
            json += json.back() == '[' ? R"({"code":)" : R"(,{"code":)";
            AppendJsonString(json, code.code);
            if (!code.annotation.empty()) {
                json += R"(,"annotation":)";
                AppendJsonString(json, code.annotation);
            }
            json += '}';
            if (json.size() > limit) {
                json.resize(beforeCode);
                cut = true;
                break;
            }
        }
        if (cut && next > from) {
            json.resize(beforeRow);
            break;
        }
        json += "]}";
    }
    json += ']';
    if (next < characters.size()) {
        json += R"(,"next":)";
        json += std::to_string(next);
    }
}

} // namespace MacishType::Windows
