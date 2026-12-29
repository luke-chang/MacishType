#include "MacishType/Manifest.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <set>
#include <variant>

#include <quickjs.h>

#include "MacishType/EnginePath.h"
#include "MacishType/EventData.h"
#include "MacishType/LanguageTag.h"
#include "MacishType/Log.h"
#include "MacishType/HostSeams.h"
#include "MacishType/JsonUtil.h"
#include "MacishType/QjsUtil.h"
#include "MacishType/Utf8.h"

namespace MacishType {

namespace {

// Owns a throwaway QuickJS runtime+context for manifest parsing and frees both
// on any exit, including a C++ exception unwinding out of the parse (building
// the parsed data can drive std::bad_alloc on a hostile/oversized manifest).
struct ScopedRuntime {
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = JS_NewContext(runtime);
    ScopedRuntime() = default;
    ScopedRuntime(const ScopedRuntime &) = delete;
    ScopedRuntime &operator=(const ScopedRuntime &) = delete;
    ~ScopedRuntime() {
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
    }
};

constexpr size_t kManifestMaxBytes = 1024 * 1024;

// The manifest's bytes; nullopt, with `error` saying why, when they cannot be
// had. The type is checked before the open, which would block on a FIFO.
std::optional<std::string> readManifestFile(const std::filesystem::path &path,
                                            std::string &error) {
    std::error_code errorCode;
    auto status = std::filesystem::status(path, errorCode);
    if (std::filesystem::exists(status) &&
        !std::filesystem::is_regular_file(status)) {
        error = "Manifest is not a regular file: " + path.string();
        return std::nullopt;
    }
    std::ifstream stream(path, std::ios::binary);
    // One byte past the limit tells a file that ends there from a longer one,
    // whatever size the file system reports.
    std::string content(kManifestMaxBytes + 1, '\0');
    stream.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (!stream.is_open() || stream.bad()) {
        error = "Cannot read manifest: " + path.string();
        return std::nullopt;
    }
    content.resize(static_cast<size_t>(stream.gcount()));
    if (content.size() > kManifestMaxBytes) {
        error = "Manifest is larger than " + std::to_string(kManifestMaxBytes) +
                " bytes: " + path.string();
        return std::nullopt;
    }
    return content;
}

// Script aliases so a zh-TW preference can pick a zh-Hant manifest name and
// vice versa.
std::vector<std::string> lookupKeysForLanguage(const std::string &language) {
    std::vector<std::string> keys{language};
    auto dash = language.find('-');
    if (asciiLowered(std::string_view(language).substr(0, dash)) == "zh") {
        std::string script = likelyScript(language);
        if (script == "Hant") {
            keys.push_back("zh-Hant");
            keys.push_back("zh-TW");
        } else if (script == "Hans") {
            keys.push_back("zh-Hans");
            keys.push_back("zh-CN");
        }
    }
    if (dash != std::string::npos) {
        keys.push_back(language.substr(0, dash));
    }
    return keys;
}

std::string resolveLocalizedName(JSContext *ctx, JSValueConst nameValue,
                                 const std::vector<std::string> &languages) {
    if (JS_IsString(nameValue)) {
        return Qjs::toString(ctx, nameValue);
    }
    if (!JS_IsObject(nameValue)) {
        return {};
    }
    auto tryKey = [&](const std::string &key) -> std::optional<std::string> {
        Qjs::Value value(ctx,
                         JS_GetPropertyStr(ctx, nameValue, key.c_str()));
        if (JS_IsString(value.get())) {
            return Qjs::toString(ctx, value.get());
        }
        return std::nullopt;
    };
    std::vector<std::string> probed;
    for (const auto &language : languages) {
        // A redundant script ahead of a region goes, as macOS probes too; a
        // bare language-script tag is itself a key and stays.
        std::string tag = std::count(language.begin(), language.end(), '-') > 1
                              ? withoutRedundantScript(language)
                              : language;
        if (std::find(probed.begin(), probed.end(), tag) != probed.end()) {
            continue;
        }
        probed.push_back(tag);
        for (const auto &key : lookupKeysForLanguage(tag)) {
            if (auto name = tryKey(key)) {
                return *name;
            }
        }
    }
    if (auto name = tryKey("en")) {
        return *name;
    }
    // Fall back to the lowest-sorted declared localization (deterministic,
    // independent of declaration order).
    JSPropertyEnum *properties = nullptr;
    uint32_t count = 0;
    std::string result;
    if (JS_GetOwnPropertyNames(ctx, &properties, &count, nameValue,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
        std::optional<std::string> lowestKey;
        for (uint32_t i = 0; i < count; i++) {
            const char *key = JS_AtomToCString(ctx, properties[i].atom);
            if (key != nullptr) {
                if (!lowestKey || std::string(key) < *lowestKey) {
                    lowestKey = key;
                }
                JS_FreeCString(ctx, key);
            }
        }
        if (lowestKey) {
            if (auto name = tryKey(*lowestKey)) {
                result = *name;
            }
        }
        JS_FreePropertyEnum(ctx, properties, count);
    }
    return result;
}

std::string replaceFirst(std::string text, const char *placeholder,
                         const std::string &value) {
    auto position = text.find(placeholder);
    if (position != std::string::npos) {
        text.replace(position, 2, value);
    }
    return text;
}

const SettingsField *findField(const std::vector<SettingsSection> &sections,
                               const std::string &key) {
    for (const auto &section : sections) {
        for (const auto &field : section.fields) {
            if (field.key == key) {
                return &field;
            }
        }
    }
    return nullptr;
}

std::optional<JsonValue> parsedJsonValue(JSContext *ctx,
                                         const std::string &json) {
    Qjs::Value value(ctx, JS_ParseJSON(ctx, json.c_str(), json.size(),
                                       "option value"));
    if (value.isException()) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return std::nullopt;
    }
    return Qjs::toJsonValue(ctx, value.get());
}

// Display text for a condition's comparison value: the option label when
// the referenced field is a picker, else the bare string / JSON literal.
// Values match structurally, as evaluateCondition compares them.
std::string conditionValueText(JSContext *ctx, JSValueConst value,
                               const SettingsField *target) {
    std::string json = Qjs::jsonStringify(ctx, value);
    if (target != nullptr) {
        JsonValue operand = Qjs::toJsonValue(ctx, value);
        for (const auto &option : target->options) {
            if (parsedJsonValue(ctx, option.valueJson) == operand ||
                option.token == json) {
                return option.label;
            }
            // Tag references arrive as plain strings.
            if (json.size() >= 2 && json.front() == '"' &&
                option.token == json.substr(1, json.size() - 2)) {
                return option.label;
            }
        }
    }
    if (json.size() >= 2 && json.front() == '"' && json.back() == '"' &&
        json.find('\\') == std::string::npos) {
        return json.substr(1, json.size() - 2);
    }
    return json;
}

// Renders a disabledWhen/hiddenWhen condition as a sentence fragment. The
// host never evaluates conditions (the config dialog is a static form);
// the text keeps the rule visible to the user via the option tooltip.
std::string conditionToText(JSContext *ctx, JSValueConst condition,
                            const std::vector<SettingsSection> &sections) {
    if (!JS_IsObject(condition)) {
        return {};
    }
    auto joinChildren = [&](JSValueConst array, const std::string &glue) {
        std::string joined;
        uint32_t count = Qjs::arrayLength(ctx, array);
        for (uint32_t i = 0; i < count; i++) {
            Qjs::Value child(ctx, JS_GetPropertyUint32(ctx, array, i));
            std::string text = conditionToText(ctx, child.get(), sections);
            if (text.empty()) {
                continue;
            }
            if (!joined.empty()) {
                joined += glue;
            }
            joined += text;
        }
        return joined;
    };

    // A bare array at the top level is an implicit allOf.
    if (JS_IsArray(condition)) {
        return joinChildren(condition, translated(" and "));
    }
    Qjs::Value allOf(ctx, JS_GetPropertyStr(ctx, condition, "allOf"));
    if (JS_IsArray(allOf.get())) {
        return joinChildren(allOf.get(), translated(" and "));
    }
    Qjs::Value anyOf(ctx, JS_GetPropertyStr(ctx, condition, "anyOf"));
    if (JS_IsArray(anyOf.get())) {
        return joinChildren(anyOf.get(), translated(" or "));
    }
    Qjs::Value negated(ctx, JS_GetPropertyStr(ctx, condition, "not"));
    if (JS_IsObject(negated.get())) {
        return replaceFirst(translated("not (%1)"), "%1",
                            conditionToText(ctx, negated.get(), sections));
    }

    Qjs::Value key(ctx, JS_GetPropertyStr(ctx, condition, "key"));
    if (!JS_IsString(key.get())) {
        return {};
    }
    std::string keyText = Qjs::toString(ctx, key.get());
    const SettingsField *target = findField(sections, keyText);
    std::string label =
        target != nullptr && !target->label.empty() ? target->label : keyText;

    auto relation = [&](const char *name,
                        const std::string &sentence) -> std::string {
        Qjs::Value operand(ctx, JS_GetPropertyStr(ctx, condition, name));
        if (operand.isUndefined()) {
            return {};
        }
        std::string values;
        if (JS_IsArray(operand.get())) {
            uint32_t count = Qjs::arrayLength(ctx, operand.get());
            for (uint32_t i = 0; i < count; i++) {
                Qjs::Value item(ctx,
                                JS_GetPropertyUint32(ctx, operand.get(), i));
                if (!values.empty()) {
                    values += translated(", ");
                }
                values += conditionValueText(ctx, item.get(), target);
            }
        } else {
            values = conditionValueText(ctx, operand.get(), target);
        }
        return replaceFirst(replaceFirst(sentence, "%1", label), "%2",
                            values);
    };

    if (auto text = relation("equals", translated("“%1” is “%2”"));
        !text.empty()) {
        return text;
    }
    if (auto text = relation("notEquals", translated("“%1” is not “%2”"));
        !text.empty()) {
        return text;
    }
    if (auto text = relation("in", translated("“%1” is one of: %2"));
        !text.empty()) {
        return text;
    }
    if (auto text = relation("notIn", translated("“%1” is none of: %2"));
        !text.empty()) {
        return text;
    }
    return {};
}

// Copies a condition out into evaluatable form — the JSValues die with the
// throwaway parse runtime. Returns nullopt on any grammar violation; the
// caller drops the declaring item.
std::optional<Condition> parseCondition(JSContext *ctx, JSValueConst value);

// JSON null reads as an absent property, as macOS decodeIfPresent does.
bool isAbsent(JSValueConst value) {
    return JS_IsUndefined(value) || JS_IsNull(value);
}

// An optional condition property: absent leaves `out` empty, a malformed
// one returns false.
bool readCondition(JSContext *ctx, JSValueConst value,
                   std::optional<Condition> &out) {
    if (isAbsent(value)) {
        out.reset();
        return true;
    }
    out = parseCondition(ctx, value);
    return out.has_value();
}

// A string, or an object whose values are all strings.
bool isLocalizable(JSContext *ctx, JSValueConst value) {
    if (JS_IsString(value)) {
        return true;
    }
    if (!JS_IsObject(value) || JS_IsArray(value)) {
        return false;
    }
    JSPropertyEnum *properties = nullptr;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &properties, &count, value,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0) {
        return false;
    }
    bool allStrings = true;
    for (uint32_t i = 0; i < count && allStrings; i++) {
        Qjs::Value entry(ctx, JS_GetProperty(ctx, value, properties[i].atom));
        allStrings = JS_IsString(entry.get());
    }
    JS_FreePropertyEnum(ctx, properties, count);
    return allStrings;
}

// An option index or tag. An index must fit the 64-bit integer the macOS
// host decodes it into.
bool isPickerDefault(JSContext *ctx, JSValueConst value) {
    if (JS_IsString(value)) {
        return true;
    }
    constexpr double kIndexLimit = 9223372036854775808.0; // 2^63
    auto number = Qjs::numberValue(ctx, value);
    return number && *number == std::floor(*number) &&
           *number >= -kIndexLimit && *number < kIndexLimit;
}

struct ParsedOption {
    SettingsFieldOption option;
    // What a default names the option by: the declared tag, else a plain
    // text. An option with localized text and no tag has none.
    std::optional<std::string> tag;
};

// PickerOption: a shorthand string, or {text, value?, tag?}; nullopt when
// it is malformed. The token identity chain (tag → plain string value →
// plain text literal → value JSON) gives every option a stable storage
// identifier.
std::optional<ParsedOption>
parseSettingsOption(JSContext *ctx, JSValueConst optionValue,
                    const std::vector<std::string> &languages) {
    ParsedOption parsed;
    SettingsFieldOption &option = parsed.option;
    if (JS_IsString(optionValue)) {
        std::string text = Qjs::toString(ctx, optionValue);
        option.valueJson = Qjs::jsonStringify(ctx, optionValue);
        option.token = text.empty() ? option.valueJson : text;
        option.label = option.token;
        parsed.tag = std::move(text);
        return parsed;
    }
    if (!JS_IsObject(optionValue) || JS_IsArray(optionValue)) {
        return std::nullopt;
    }
    Qjs::Value text(ctx, JS_GetPropertyStr(ctx, optionValue, "text"));
    if (!isLocalizable(ctx, text.get())) {
        return std::nullopt;
    }
    std::optional<std::string> plainText;
    if (JS_IsString(text.get())) {
        plainText = Qjs::toString(ctx, text.get());
    }

    Qjs::Value value(ctx, JS_GetPropertyStr(ctx, optionValue, "value"));
    if (!JS_IsUndefined(value.get())) {
        option.valueJson = Qjs::jsonStringify(ctx, value.get());
    } else if (plainText) {
        // Value defaults to the text literal.
        option.valueJson = Qjs::jsonStringify(ctx, text.get());
    } else {
        // A localized text has no literal for the value to default to.
        return std::nullopt;
    }

    std::optional<std::string> tag =
        Qjs::stringProperty(ctx, optionValue, "tag");
    if (tag) {
        option.token = *tag;
    } else if (JS_IsString(value.get())) {
        option.token = Qjs::toString(ctx, value.get());
    } else if (plainText) {
        option.token = *plainText;
    }
    // An empty token still names a usable option; dropping it would shift
    // every index-based default after it.
    if (option.token.empty()) {
        option.token = option.valueJson;
    }
    option.label = resolveLocalizedName(ctx, text.get(), languages);
    if (option.label.empty()) {
        option.label = option.token;
    }
    parsed.tag = tag ? std::move(tag) : std::move(plainText);
    return parsed;
}

// The option a default reference (an index, or a tag — never a value)
// names; nullopt when it names none.
std::optional<size_t>
resolveOptionReference(JSContext *ctx, JSValueConst reference,
                       const std::vector<std::optional<std::string>> &tags) {
    if (JS_IsString(reference)) {
        std::string tag = Qjs::toString(ctx, reference);
        for (size_t i = 0; i < tags.size(); i++) {
            if (tags[i] == tag) {
                return i;
            }
        }
        return std::nullopt;
    }
    double index = Qjs::numberValue(ctx, reference).value_or(-1);
    if (index >= 0 && index < static_cast<double>(tags.size())) {
        return static_cast<size_t>(index);
    }
    return std::nullopt;
}

struct ParsedField {
    SettingsField field;
    // The declared conditions, for the sentences rendered once the whole
    // schema is known.
    Qjs::Value disabledWhen;
    Qjs::Value hiddenWhen;
};

// A settings field, or why it cannot be used. The rules are the macOS
// host's, except that an empty key is refused here. `notice` hears about
// default references that name no option.
std::variant<ParsedField, std::string>
parseSettingsField(JSContext *ctx, JSValueConst value,
                   const std::vector<std::string> &languages,
                   const std::function<void(const std::string &)> &notice) {
    if (!JS_IsObject(value) || JS_IsArray(value)) {
        return std::string("not an object");
    }
    auto property = [&](const char *name) {
        return Qjs::Value(ctx, JS_GetPropertyStr(ctx, value, name));
    };
    ParsedField parsed;
    SettingsField &field = parsed.field;
    std::optional<std::string> type = Qjs::stringProperty(ctx, value, "type");
    if (!type) {
        return std::string("missing type");
    }
    field.type = std::move(*type);
    field.key = Qjs::stringProperty(ctx, value, "key").value_or("");
    if (field.key.empty()) {
        return std::string("key must be a non-empty string");
    }
    Qjs::Value fallback = property("default");
    bool hasDefault = !isAbsent(fallback.get());

    if (field.type == "system") {
        if (field.key != "enableAssociatedMode") {
            return "unsupported system key: " + field.key;
        }
        if (hasDefault && !JS_IsBool(fallback.get())) {
            return std::string("invalid default");
        }
        field.defaultJson =
            hasDefault ? Qjs::jsonStringify(ctx, fallback.get()) : "false";
        return parsed;
    }
    if (field.type != "toggle" && field.type != "textField" &&
        field.type != "number" && field.type != "picker" &&
        field.type != "multiSelect") {
        return "unknown settings field type: " + field.type;
    }

    Qjs::Value label = property("label");
    if (!isLocalizable(ctx, label.get())) {
        return std::string("missing label");
    }
    field.label = resolveLocalizedName(ctx, label.get(), languages);
    // Empty when absent; nullopt when mistyped.
    auto optionalLocalized =
        [&](const char *name) -> std::optional<std::string> {
        Qjs::Value text = property(name);
        if (isAbsent(text.get())) {
            return std::string();
        }
        if (!isLocalizable(ctx, text.get())) {
            return std::nullopt;
        }
        return resolveLocalizedName(ctx, text.get(), languages);
    };
    std::optional<std::string> description = optionalLocalized("description");
    if (!description) {
        return std::string("invalid description");
    }
    field.description = std::move(*description);
    parsed.disabledWhen = property("disabledWhen");
    parsed.hiddenWhen = property("hiddenWhen");
    if (!readCondition(ctx, parsed.disabledWhen.get(), field.disabledWhen) ||
        !readCondition(ctx, parsed.hiddenWhen.get(), field.hiddenWhen)) {
        return std::string("invalid condition");
    }

    if (field.type == "toggle") {
        if (!JS_IsBool(fallback.get())) {
            return std::string("toggle requires a boolean default");
        }
        field.defaultJson = Qjs::jsonStringify(ctx, fallback.get());
    } else if (field.type == "textField") {
        std::optional<std::string> placeholder =
            optionalLocalized("placeholder");
        if (!placeholder) {
            return std::string("invalid placeholder");
        }
        field.placeholder = std::move(*placeholder);
        if (hasDefault && !JS_IsString(fallback.get())) {
            return std::string("invalid default");
        }
        field.defaultJson =
            hasDefault ? Qjs::jsonStringify(ctx, fallback.get()) : "\"\"";
    } else if (field.type == "number") {
        if (!JS_IsNumber(fallback.get())) {
            return std::string("number requires a numeric default");
        }
        field.defaultJson = Qjs::jsonStringify(ctx, fallback.get());
        for (auto [name, bound] : {std::pair{"min", &field.min},
                                   std::pair{"max", &field.max},
                                   std::pair{"step", &field.step}}) {
            Qjs::Value raw = property(name);
            if (isAbsent(raw.get())) {
                continue;
            }
            *bound = Qjs::numberValue(ctx, raw.get());
            if (!*bound) {
                return std::string("invalid ") + name;
            }
        }
    } else {
        Qjs::Value options = property("options");
        if (!JS_IsArray(options.get())) {
            return std::string("options must be an array");
        }
        std::vector<std::optional<std::string>> tags;
        uint32_t optionCount = Qjs::arrayLength(ctx, options.get());
        for (uint32_t oi = 0; oi < optionCount; oi++) {
            Qjs::Value optionValue(
                ctx, JS_GetPropertyUint32(ctx, options.get(), oi));
            auto option = parseSettingsOption(ctx, optionValue.get(), languages);
            if (!option) {
                return "invalid option " + std::to_string(oi);
            }
            field.options.push_back(std::move(option->option));
            tags.push_back(std::move(option->tag));
        }

        if (field.type == "picker") {
            Qjs::Value style = property("style");
            std::string styleName = "auto";
            if (!isAbsent(style.get())) {
                styleName = JS_IsString(style.get())
                                ? Qjs::toString(ctx, style.get())
                                : "";
                if (styleName != "auto" && styleName != "menu" &&
                    styleName != "radioGroup") {
                    return std::string("invalid style");
                }
            }
            // Auto shows up to three options as radio buttons.
            if (styleName == "radioGroup" ||
                (styleName == "auto" && field.options.size() <= 3)) {
                field.style = PickerStyle::RadioGroup;
            }
            if (hasDefault && !isPickerDefault(ctx, fallback.get())) {
                return std::string("invalid default");
            }
            if (field.options.empty()) {
                field.defaultJson = "null";
                return parsed;
            }
            size_t chosen = 0;
            if (hasDefault) {
                if (auto index =
                        resolveOptionReference(ctx, fallback.get(), tags)) {
                    chosen = *index;
                } else {
                    notice("default names no option, using the first");
                }
            }
            field.defaultOptions.push_back(chosen);
            field.defaultJson = field.options[chosen].valueJson;
            return parsed;
        }

        uint32_t referenceCount = 0;
        if (hasDefault) {
            if (!JS_IsArray(fallback.get())) {
                return std::string("invalid default");
            }
            referenceCount = Qjs::arrayLength(ctx, fallback.get());
            for (uint32_t di = 0; di < referenceCount; di++) {
                Qjs::Value reference(
                    ctx, JS_GetPropertyUint32(ctx, fallback.get(), di));
                if (!isPickerDefault(ctx, reference.get())) {
                    return std::string("invalid default");
                }
            }
        }
        field.defaultJson = "[";
        for (uint32_t di = 0; di < referenceCount; di++) {
            Qjs::Value reference(
                ctx, JS_GetPropertyUint32(ctx, fallback.get(), di));
            auto index = resolveOptionReference(ctx, reference.get(), tags);
            if (!index) {
                notice("default entry " + std::to_string(di) +
                       " names no option, skipped");
                continue;
            }
            if (!field.defaultOptions.empty()) {
                field.defaultJson += ',';
            }
            field.defaultOptions.push_back(*index);
            field.defaultJson += field.options[*index].valueJson;
        }
        field.defaultJson += ']';
    }
    return parsed;
}

std::vector<SettingsSection>
parseSettingsSections(JSContext *ctx, JSValueConst settingsValue,
                      const std::vector<std::string> &languages,
                      const std::filesystem::path &manifestPath) {
    std::vector<SettingsSection> sections;
    if (!JS_IsArray(settingsValue)) {
        if (!JS_IsUndefined(settingsValue)) {
            MACISHTYPE_NOTICE() << "manifest settings ignored (not an array): "
                                << manifestPath;
        }
        return sections;
    }

    // Condition sentences reference other fields' labels, so they render
    // in a second pass once the whole schema is assembled.
    struct PendingCondition {
        size_t section;
        size_t field;
        Qjs::Value disabledWhen;
        Qjs::Value hiddenWhen;
    };
    std::vector<PendingCondition> pendingConditions;
    // Keys are unique across sections. Only fields that pass validation
    // claim one, so the first usable declaration wins.
    std::set<std::string> seenKeys;

    uint32_t sectionCount = Qjs::arrayLength(ctx, settingsValue);
    for (uint32_t si = 0; si < sectionCount; si++) {
        auto droppedSection = [&](const char *reason) {
            MACISHTYPE_NOTICE() << "manifest settings section " << si
                                << " dropped (" << reason
                                << "): " << manifestPath;
        };
        Qjs::Value sectionValue(ctx,
                                JS_GetPropertyUint32(ctx, settingsValue, si));
        if (!JS_IsObject(sectionValue.get()) ||
            JS_IsArray(sectionValue.get())) {
            droppedSection("not an object");
            continue;
        }
        Qjs::Value title(ctx,
                         JS_GetPropertyStr(ctx, sectionValue.get(), "title"));
        if (!isLocalizable(ctx, title.get())) {
            droppedSection("missing title");
            continue;
        }
        Qjs::Value fields(ctx,
                          JS_GetPropertyStr(ctx, sectionValue.get(),
                                            "fields"));
        if (!JS_IsArray(fields.get())) {
            droppedSection("fields must be an array");
            continue;
        }
        SettingsSection section;
        section.title = resolveLocalizedName(ctx, title.get(), languages);
        // A mistyped caption is ignored rather than costing the section.
        Qjs::Value description(
            ctx, JS_GetPropertyStr(ctx, sectionValue.get(), "description"));
        if (isLocalizable(ctx, description.get())) {
            section.description =
                resolveLocalizedName(ctx, description.get(), languages);
        }

        uint32_t fieldCount = Qjs::arrayLength(ctx, fields.get());
        for (uint32_t fi = 0; fi < fieldCount; fi++) {
            auto fieldNotice = [&](const std::string &what) {
                MACISHTYPE_NOTICE() << "manifest settings field " << si << "."
                                    << fi << " " << what << ": "
                                    << manifestPath;
            };
            Qjs::Value fieldValue(
                ctx, JS_GetPropertyUint32(ctx, fields.get(), fi));
            auto parsed = parseSettingsField(ctx, fieldValue.get(), languages,
                                             fieldNotice);
            if (auto *problem = std::get_if<std::string>(&parsed)) {
                fieldNotice("dropped (" + *problem + ")");
                continue;
            }
            auto &[field, disabledWhen, hiddenWhen] =
                std::get<ParsedField>(parsed);
            if (!seenKeys.insert(field.key).second) {
                fieldNotice("dropped (duplicate key: " + field.key + ")");
                continue;
            }
            if (field.disabledWhen || field.hiddenWhen) {
                pendingConditions.push_back(
                    {sections.size(), section.fields.size(),
                     std::move(disabledWhen), std::move(hiddenWhen)});
            }
            section.fields.push_back(std::move(field));
        }
        sections.push_back(std::move(section));
    }

    for (const auto &pending : pendingConditions) {
        auto &field = sections[pending.section].fields[pending.field];
        // One wording for both condition kinds (hidden/disabled): the
        // practical meaning to the user is the same.
        auto render = [&](const Qjs::Value &condition) {
            std::string text = conditionToText(ctx, condition.get(), sections);
            return text.empty() ? std::string()
                                : replaceFirst(
                                      translated("Has no effect when %1."),
                                      "%1", text);
        };
        field.disabledWhenText = render(pending.disabledWhen);
        field.hiddenWhenText = render(pending.hiddenWhen);
    }
    return sections;
}

// Whether `url` is an https URL in RFC 3986's characters.
bool isHttpsUrl(std::string_view url) {
    constexpr std::string_view kScheme = "https://";
    return url.size() > kScheme.size() && url.starts_with(kScheme) &&
           std::all_of(url.begin(), url.end(), [](char ch) {
               return ch > ' ' && ch <= '~' &&
                      std::string_view("\"<>\\^`{|}").find(ch) ==
                          std::string_view::npos;
           });
}

// The CreditData::target a manifest `url` gives, or why it gives none.
std::variant<std::string, EnginePathError>
creditTarget(const std::string &url,
             const std::filesystem::path &engineFolder) {
    if (isHttpsUrl(url)) {
        return url;
    }
    const std::string quoted = loggableValue(url);
    if (url.find("://") != std::string::npos) {
        return EnginePathError{"not a valid https URL: " + quoted};
    }
    auto checked = checkEnginePath(url, quoted);
    if (std::holds_alternative<EnginePathError>(checked)) {
        return checked;
    }
    std::error_code errorCode;
    auto root = std::filesystem::canonical(engineFolder, errorCode);
    if (errorCode) {
        return EnginePathError{errorCode.message()};
    }
    auto resolved =
        statEnginePath(root, root / std::get<std::string>(checked), quoted);
    if (auto *error = std::get_if<EnginePathError>(&resolved)) {
        return std::move(*error);
    }
    // The file the system opens, which a link can name differently.
    const auto &file = std::get<std::filesystem::path>(resolved);
    if (asciiLowered(file.extension().string()) != ".txt") {
        return EnginePathError{"not a .txt file: " + quoted};
    }
    return file.string();
}

std::vector<CreditData>
parseCredits(JSContext *ctx, JSValueConst creditsValue,
             const std::vector<std::string> &languages,
             const std::filesystem::path &manifestPath) {
    std::vector<CreditData> credits;
    if (!JS_IsArray(creditsValue)) {
        if (!JS_IsUndefined(creditsValue)) {
            MACISHTYPE_NOTICE() << "manifest credits ignored (not an array): "
                                << manifestPath;
        }
        return credits;
    }
    uint32_t count = Qjs::arrayLength(ctx, creditsValue);
    for (uint32_t i = 0; i < count; i++) {
        auto notice = [&](const std::string &problem) {
            MACISHTYPE_NOTICE() << "manifest credits item " << i << " "
                                << problem << ": " << manifestPath;
        };
        Qjs::Value item(ctx, JS_GetPropertyUint32(ctx, creditsValue, i));
        if (!JS_IsObject(item.get())) {
            notice("dropped (not an object)");
            continue;
        }
        auto text = [&](const char *name) -> std::string {
            Qjs::Value value(ctx, JS_GetPropertyStr(ctx, item.get(), name));
            if (!isLocalizable(ctx, value.get())) {
                return {};
            }
            return std::string(trimmedWhitespace(
                resolveLocalizedName(ctx, value.get(), languages)));
        };
        CreditData credit;
        credit.name = text("name");
        credit.description = text("description");
        credit.license = text("license");
        if (credit.name.empty() || credit.license.empty()) {
            notice("dropped (requires name and license)");
            continue;
        }
        Qjs::Value url(ctx, JS_GetPropertyStr(ctx, item.get(), "url"));
        if (JS_IsString(url.get())) {
            auto target = creditTarget(Qjs::toString(ctx, url.get()),
                                       manifestPath.parent_path());
            if (auto *error = std::get_if<EnginePathError>(&target)) {
                notice("shown without a link (" + error->message + ")");
            } else {
                credit.target = std::move(std::get<std::string>(target));
            }
        } else if (!isAbsent(url.get())) {
            notice("shown without a link (url must be a string)");
        }
        credits.push_back(std::move(credit));
    }
    return credits;
}

std::optional<std::vector<Condition>> parseConditionArray(JSContext *ctx,
                                                          JSValueConst array) {
    std::vector<Condition> children;
    uint32_t count = Qjs::arrayLength(ctx, array);
    children.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        Qjs::Value child(ctx, JS_GetPropertyUint32(ctx, array, i));
        auto parsed = parseCondition(ctx, child.get());
        if (!parsed) {
            return std::nullopt;
        }
        children.push_back(std::move(*parsed));
    }
    return children;
}

std::optional<Condition> parseCondition(JSContext *ctx, JSValueConst value) {
    // A bare array at the top level is an implicit allOf.
    if (JS_IsArray(value)) {
        auto children = parseConditionArray(ctx, value);
        if (!children) {
            return std::nullopt;
        }
        Condition condition;
        condition.kind = Condition::Kind::AllOf;
        condition.children = std::move(*children);
        return condition;
    }
    if (!JS_IsObject(value)) {
        return std::nullopt;
    }
    for (const auto &[name, kind] :
         {std::pair{"allOf", Condition::Kind::AllOf},
          std::pair{"anyOf", Condition::Kind::AnyOf}}) {
        Qjs::Value composite(ctx, JS_GetPropertyStr(ctx, value, name));
        if (composite.isUndefined()) {
            continue;
        }
        if (!JS_IsArray(composite.get())) {
            return std::nullopt;
        }
        auto children = parseConditionArray(ctx, composite.get());
        if (!children) {
            return std::nullopt;
        }
        Condition condition;
        condition.kind = kind;
        condition.children = std::move(*children);
        return condition;
    }
    Qjs::Value negated(ctx, JS_GetPropertyStr(ctx, value, "not"));
    if (!negated.isUndefined()) {
        auto child = parseCondition(ctx, negated.get());
        if (!child) {
            return std::nullopt;
        }
        Condition condition;
        condition.kind = Condition::Kind::Not;
        condition.children.push_back(std::move(*child));
        return condition;
    }

    Qjs::Value key(ctx, JS_GetPropertyStr(ctx, value, "key"));
    if (!JS_IsString(key.get())) {
        return std::nullopt;
    }
    Condition leaf;
    leaf.kind = Condition::Kind::Leaf;
    leaf.key = Qjs::toString(ctx, key.get());
    struct Operator {
        const char *name;
        Condition::Op op;
        bool wantsArray;
    };
    for (const auto &candidate :
         {Operator{"equals", Condition::Op::Equals, false},
          Operator{"notEquals", Condition::Op::NotEquals, false},
          Operator{"in", Condition::Op::In, true},
          Operator{"notIn", Condition::Op::NotIn, true}}) {
        Qjs::Value operand(ctx, JS_GetPropertyStr(ctx, value, candidate.name));
        if (operand.isUndefined()) {
            continue;
        }
        leaf.op = candidate.op;
        if (candidate.wantsArray) {
            if (!JS_IsArray(operand.get())) {
                return std::nullopt;
            }
            uint32_t count = Qjs::arrayLength(ctx, operand.get());
            leaf.operands.reserve(count);
            for (uint32_t i = 0; i < count; i++) {
                Qjs::Value element(
                    ctx, JS_GetPropertyUint32(ctx, operand.get(), i));
                leaf.operands.push_back(Qjs::toJsonValue(ctx, element.get()));
            }
        } else {
            leaf.operands.push_back(Qjs::toJsonValue(ctx, operand.get()));
        }
        return leaf;
    }
    return std::nullopt;
}

} // namespace

std::string fcitxLanguageCode(const std::string &intendedLanguage) {
    std::string lower = asciiLowered(intendedLanguage);
    if (lower == "zh-hant") {
        return "zh_TW";
    }
    if (lower == "zh-hans") {
        return "zh_CN";
    }
    std::string code = intendedLanguage;
    std::replace(code.begin(), code.end(), '-', '_');
    return code;
}

bool isValidEngineId(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    });
}

std::vector<std::string> preferredLanguages() {
    PlatformInfo *platform = hostServices().platform;
    return platform != nullptr ? platform->preferredLanguages()
                               : std::vector<std::string>{};
}

std::optional<ManifestData>
parseManifest(const std::filesystem::path &manifestPath,
              const std::vector<std::string> &languages,
              std::string *error) {
    if (error != nullptr) {
        error->clear();
    }
    auto rejected = [&](std::string reason,
                        std::source_location where =
                            std::source_location::current()) {
        if (logEnabled(Logger::Level::Notice)) {
            LogLine(Logger::Level::Notice, where) << reason;
        }
        if (error != nullptr && error->empty()) {
            *error = std::move(reason);
        }
    };
    std::string readError;
    auto content = readManifestFile(manifestPath, readError);
    if (!content) {
        rejected(std::move(readError));
        return std::nullopt;
    }

    ScopedRuntime scoped;
    JSContext *ctx = scoped.context;
    std::optional<ManifestData> result;

    {
        const std::string manifestPathText = manifestPath.string();
        Qjs::Value root(ctx, JS_ParseJSON(ctx, content->c_str(),
                                          content->size(),
                                          manifestPathText.c_str()));
        if (root.isException()) {
            rejected("Invalid manifest JSON " + manifestPathText + ": " +
                     Qjs::exceptionText(ctx));
        } else if (!JS_IsObject(root.get())) {
            rejected("Manifest is not a JSON object: " + manifestPathText);
        } else {
            ManifestData data;

            Qjs::Value entry(ctx,
                             JS_GetPropertyStr(ctx, root.get(), "entry"));
            if (JS_IsString(entry.get())) {
                data.entry = Qjs::toString(ctx, entry.get());
            }

            Qjs::Value name(ctx, JS_GetPropertyStr(ctx, root.get(), "name"));
            data.displayName = resolveLocalizedName(ctx, name.get(), languages);

            Qjs::Value label(ctx,
                             JS_GetPropertyStr(ctx, root.get(), "label"));
            if (JS_IsString(label.get())) {
                data.label = Qjs::toString(ctx, label.get());
            }

            Qjs::Value icon(ctx, JS_GetPropertyStr(ctx, root.get(), "icon"));
            if (JS_IsString(icon.get())) {
                data.icon = Qjs::toString(ctx, icon.get());
            }

            Qjs::Value intendedLanguage(
                ctx, JS_GetPropertyStr(ctx, root.get(), "intendedLanguage"));
            if (JS_IsString(intendedLanguage.get())) {
                data.intendedLanguage = trimmedWhitespace(
                    Qjs::toString(ctx, intendedLanguage.get()));
                data.languageCode = fcitxLanguageCode(data.intendedLanguage);
                if (!data.intendedLanguage.empty() &&
                    !isLanguageWithOptionalScript(data.intendedLanguage)) {
                    MACISHTYPE_NOTICE()
                        << "manifest intendedLanguage \""
                        << loggableValue(data.intendedLanguage)
                        << "\" is not in the language or language-script "
                           "form (such as zh-Hant) that hosts match "
                           "exactly: "
                        << manifestPathText;
                }
            }

            Qjs::Value settings(
                ctx, JS_GetPropertyStr(ctx, root.get(), "settings"));
            data.settingsSections =
                parseSettingsSections(ctx, settings.get(), languages,
                                      manifestPath);

            // modules: {name: true, ...}
            Qjs::Value modules(ctx,
                               JS_GetPropertyStr(ctx, root.get(), "modules"));
            if (JS_IsObject(modules.get())) {
                JSPropertyEnum *properties = nullptr;
                uint32_t count = 0;
                if (JS_GetOwnPropertyNames(ctx, &properties, &count,
                                           modules.get(),
                                           JS_GPN_STRING_MASK |
                                               JS_GPN_ENUM_ONLY) == 0) {
                    for (uint32_t i = 0; i < count; i++) {
                        Qjs::Value enabled(
                            ctx, JS_GetProperty(ctx, modules.get(),
                                                properties[i].atom));
                        if (JS_ToBool(ctx, enabled.get()) != 1) {
                            continue;
                        }
                        const char *moduleName =
                            JS_AtomToCString(ctx, properties[i].atom);
                        if (moduleName != nullptr) {
                            data.enabledModules.emplace_back(moduleName);
                            JS_FreeCString(ctx, moduleName);
                        }
                    }
                    JS_FreePropertyEnum(ctx, properties, count);
                }
            }

            Qjs::Value candidateWindow(
                ctx, JS_GetPropertyStr(ctx, root.get(), "candidateWindow"));
            if (JS_IsObject(candidateWindow.get())) {
                data.candidateWindowJson =
                    Qjs::jsonStringify(ctx, candidateWindow.get());
                Qjs::Value direction(
                    ctx, JS_GetPropertyStr(ctx, candidateWindow.get(),
                                           "layoutDirection"));
                data.candidateWindowHasLayoutDirection =
                    JS_IsString(direction.get());
                Qjs::Value fontSize(
                    ctx, JS_GetPropertyStr(ctx, candidateWindow.get(),
                                           "fontSize"));
                std::optional<double> size =
                    Qjs::numberValue(ctx, fontSize.get());
                data.candidateWindowHasFontSize =
                    size && isValidFontSize(*size);
            }

            // A flat array of toggle/divider items kept in declaration
            // order; the contract has each broken one drop on its own.
            Qjs::Value menu(ctx, JS_GetPropertyStr(ctx, root.get(), "menu"));
            if (JS_IsArray(menu.get())) {
                uint32_t items = Qjs::arrayLength(ctx, menu.get());
                for (uint32_t i = 0; i < items; i++) {
                    Qjs::Value item(ctx,
                                    JS_GetPropertyUint32(ctx, menu.get(), i));
                    auto dropped = [&](const std::string &reason) {
                        MACISHTYPE_NOTICE()
                            << "manifest menu item " << i << " dropped ("
                            << reason << "): " << manifestPath;
                    };
                    if (!JS_IsObject(item.get())) {
                        dropped("not an object");
                        continue;
                    }
                    Qjs::Value type(
                        ctx, JS_GetPropertyStr(ctx, item.get(), "type"));
                    if (!JS_IsString(type.get())) {
                        dropped("missing type");
                        continue;
                    }
                    std::string typeName = Qjs::toString(ctx, type.get());

                    auto parseItemCondition =
                        [&](const char *name,
                            bool &valid) -> std::optional<Condition> {
                        Qjs::Value condition(
                            ctx, JS_GetPropertyStr(ctx, item.get(), name));
                        std::optional<Condition> parsed;
                        valid = readCondition(ctx, condition.get(), parsed);
                        return parsed;
                    };

                    MenuItemData menuItem;
                    bool disabledValid = true;
                    bool hiddenValid = true;
                    if (typeName == "divider") {
                        menuItem.divider = true;
                        menuItem.hiddenWhen =
                            parseItemCondition("hiddenWhen", hiddenValid);
                        if (!hiddenValid) {
                            dropped("invalid condition");
                            continue;
                        }
                    } else if (typeName == "toggle") {
                        Qjs::Value key(
                            ctx, JS_GetPropertyStr(ctx, item.get(), "key"));
                        Qjs::Value itemLabel(
                            ctx, JS_GetPropertyStr(ctx, item.get(), "label"));
                        Qjs::Value defaultValue(
                            ctx,
                            JS_GetPropertyStr(ctx, item.get(), "default"));
                        if (!JS_IsString(key.get()) ||
                            !isLocalizable(ctx, itemLabel.get()) ||
                            !JS_IsBool(defaultValue.get())) {
                            dropped(
                                "toggle requires key, label, and a boolean "
                                "default");
                            continue;
                        }
                        menuItem.key = Qjs::toString(ctx, key.get());
                        if (menuItem.key.empty()) {
                            dropped("key must not be empty");
                            continue;
                        }
                        if (menuItem.key.rfind("settings.", 0) == 0) {
                            dropped("key prefix `settings.` is reserved");
                            continue;
                        }
                        if (std::any_of(data.menuItems.begin(),
                                        data.menuItems.end(),
                                        [&](const MenuItemData &existing) {
                                            return !existing.divider &&
                                                   existing.key ==
                                                       menuItem.key;
                                        })) {
                            dropped("duplicate key: " + menuItem.key);
                            continue;
                        }
                        menuItem.label = resolveLocalizedName(
                            ctx, itemLabel.get(), languages);
                        menuItem.defaultValue =
                            JS_ToBool(ctx, defaultValue.get()) == 1;
                        menuItem.disabledWhen =
                            parseItemCondition("disabledWhen", disabledValid);
                        menuItem.hiddenWhen =
                            parseItemCondition("hiddenWhen", hiddenValid);
                        if (!disabledValid || !hiddenValid) {
                            dropped("invalid condition");
                            continue;
                        }
                    } else {
                        dropped("unknown menu item type: " + typeName);
                        continue;
                    }
                    data.menuItems.push_back(std::move(menuItem));
                }
            } else if (!menu.isUndefined()) {
                MACISHTYPE_NOTICE()
                    << "manifest menu ignored (not an array): "
                    << manifestPath;
            }

            Qjs::Value credits(
                ctx, JS_GetPropertyStr(ctx, root.get(), "credits"));
            data.credits =
                parseCredits(ctx, credits.get(), languages, manifestPath);

            // capabilities: {fullwidthInput: true, ...} — host-only behavior
            // flags, not surfaced on the JS `manifest`. A declared non-
            // boolean value is treated as undeclared (spec: back to the
            // default/language gate) and warned about.
            Qjs::Value capabilities(
                ctx, JS_GetPropertyStr(ctx, root.get(), "capabilities"));
            if (JS_IsObject(capabilities.get())) {
                auto capabilityFlag =
                    [&](const char *name) -> std::optional<bool> {
                    Qjs::Value flag(
                        ctx, JS_GetPropertyStr(ctx, capabilities.get(), name));
                    if (JS_IsBool(flag.get())) {
                        return JS_ToBool(ctx, flag.get()) == 1;
                    }
                    if (!JS_IsUndefined(flag.get())) {
                        MACISHTYPE_NOTICE()
                            << "capabilities." << name
                            << " must be a boolean, treated as undeclared: "
                            << manifestPath;
                    }
                    return std::nullopt;
                };
                data.fullwidthInput =
                    capabilityFlag("fullwidthInput").value_or(false);
                data.reverseLookup =
                    capabilityFlag("reverseLookup").value_or(false);
                data.outputToSimplified = capabilityFlag("outputToSimplified");
            }

            if (data.entry.empty()) {
                rejected("Manifest `entry` must be a non-empty string "
                         "(required): " +
                         manifestPathText);
            } else {
                result = std::move(data);
            }
        }
    }

    return result;
}

} // namespace MacishType
