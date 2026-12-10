#include "../MacishTypeHost/JavaScriptEngine/EngineId.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

// Whether `id` parses to folder `folder` of `layer`.
bool Names(std::wstring_view id, EngineLayer layer, std::wstring_view folder) {
    std::optional<JsEngineRef> engine = ParseJsEngineId(id);
    return engine && engine->layer == layer && engine->folder == folder;
}

void TestComposeAndParse(Checks &checks) {
    checks.Expect(JsEngineIdOf(EngineLayer::User, "array30") == "js:array30",
                  "a user engine's id is the prefix and its folder");
    checks.Expect(JsEngineIdOf(EngineLayer::BuiltIn, "array30") ==
                      "js:builtin:array30",
                  "a built-in engine's id puts the qualifier in between");
    checks.Expect(Names(L"js:array30", EngineLayer::User, L"array30"),
                  "a user engine's id parses back");
    checks.Expect(
        Names(L"js:builtin:array30", EngineLayer::BuiltIn, L"array30"),
        "a built-in engine's id parses back");
    checks.Expect(
        Names(L"JS:BuiltIn:array30", EngineLayer::BuiltIn, L"array30"),
        "the prefix and the qualifier match without regard to case");
    checks.Expect(Names(L"js:行列 30", EngineLayer::User, L"行列 30"),
                  "any ordinary file name is a folder name");
    checks.Expect(
        Names(L"js:builtin:行列 30", EngineLayer::BuiltIn, L"行列 30"),
        "any ordinary file name is a built-in folder name");
}

void TestQualifierBoundary(Checks &checks) {
    checks.Expect(Names(L"js:builtin", EngineLayer::User, L"builtin"),
                  "a user folder named builtin is not the qualifier");
    checks.Expect(Names(L"js:builtins", EngineLayer::User, L"builtins"),
                  "a user folder starting with builtin is not the qualifier");
    checks.Expect(!ParseJsEngineId(L"js:builtin:"),
                  "the qualifier alone names no engine");
    checks.Expect(!ParseJsEngineId(L"js:a:b"), "a folder name holds no colon");
    checks.Expect(!ParseJsEngineId(L"js:builtin:a:b"),
                  "a built-in folder name holds no colon");
    checks.Expect(!ParseJsEngineId(L"js:"), "the prefix alone names no engine");
    checks.Expect(!ParseJsEngineId(L"example"),
                  "an id without the prefix is no JS engine's");
    checks.Expect(!ParseJsEngineId(L"js:.hidden"),
                  "a hidden folder's name is no engine's");
}

void TestLengthLimits(Checks &checks) {
    const size_t userLimit = MaxEngineFolderNameLength(EngineLayer::User);
    const size_t builtInLimit = MaxEngineFolderNameLength(EngineLayer::BuiltIn);
    checks.Expect(userLimit == RegistryKey::c_MaxKeyNameLength - 3 &&
                      builtInLimit == RegistryKey::c_MaxKeyNameLength - 11,
                  "each layer's limit leaves room for its id's prefix");
    const std::wstring longest(userLimit, L'a');
    checks.Expect(IsEngineFolderName(EngineLayer::User, longest),
                  "a user folder name may reach its limit");
    checks.Expect(!IsEngineFolderName(EngineLayer::User, longest + L'a'),
                  "a user folder name may not pass its limit");
    checks.Expect(!IsEngineFolderName(EngineLayer::BuiltIn, longest),
                  "the built-in limit is the shorter");
    checks.Expect(IsEngineFolderName(EngineLayer::BuiltIn,
                                     std::wstring(builtInLimit, L'a')),
                  "a built-in folder name may reach its limit");
    checks.Expect(Widen(JsEngineIdOf(EngineLayer::BuiltIn,
                                     std::string(builtInLimit, 'a')))
                          .size() == RegistryKey::c_MaxKeyNameLength,
                  "the longest built-in id still names a registry key");
}

void TestDiscoveryOrder(Checks &checks) {
    checks.Expect(DiscoveredBefore(EngineLayer::BuiltIn, "zhuyin",
                                   EngineLayer::User, "array30"),
                  "built-in engines come before the user's");
    checks.Expect(!DiscoveredBefore(EngineLayer::User, "array30",
                                    EngineLayer::BuiltIn, "zhuyin"),
                  "the user's engines come after the built-in ones");
    checks.Expect(DiscoveredBefore(EngineLayer::User, "array30",
                                   EngineLayer::User, "example"),
                  "within a layer, folders go by name");
    checks.Expect(DiscoveredBefore(EngineLayer::BuiltIn, "array30",
                                   EngineLayer::User, "array30"),
                  "a folder in both lists the built-in one first");
    checks.Expect(!DiscoveredBefore(EngineLayer::User, "array30",
                                    EngineLayer::User, "array30"),
                  "a folder is not before itself");
}

void TestEnabledByDefault(Checks &checks) {
    checks.Expect(!EngineEnabledByDefault(L"js:array30"),
                  "a user engine starts off");
    checks.Expect(!EngineEnabledByDefault(L"js:builtin"),
                  "a user folder named builtin starts off");
    checks.Expect(EngineEnabledByDefault(L"js:builtin:array30"),
                  "a built-in engine starts on");
    checks.Expect(EngineEnabledByDefault(L"JS:BuiltIn:array30"),
                  "the built-in qualifier matches without regard to case");
    checks.Expect(!EngineEnabledByDefault(L"cin:array30"),
                  "a user engine of any format starts off");
    checks.Expect(EngineEnabledByDefault(L"cin:builtin:array30"),
                  "a built-in engine of any format starts on");
    checks.Expect(EngineEnabledByDefault(L"example"),
                  "a native engine starts on");
}

} // namespace

void TestEngineId(Checks &checks) {
    TestComposeAndParse(checks);
    TestQualifierBoundary(checks);
    TestLengthLimits(checks);
    TestDiscoveryOrder(checks);
    TestEnabledByDefault(checks);
}

} // namespace MacishType::Windows
