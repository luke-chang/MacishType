#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "../../Common/RegistryKey.h"
#include "../../Common/StringConvert.h"

namespace MacishType::Windows {

// The engine directory an engine comes from. The same folder name in both
// is two engines, told apart by their ids.
enum class EngineLayer {
    // Beside the executables, installed with them.
    BuiltIn,
    // The user's own.
    User,
};

// Every layer, in the order discovery lists them.
inline constexpr EngineLayer c_EngineLayers[] = {EngineLayer::BuiltIn,
                                                 EngineLayer::User};

// What a JS engine's id puts before the rest.
inline constexpr char c_JsEngineIdPrefix[] = "js:";
// What a built-in engine's id puts between its format's prefix and its
// folder name, for every format.
inline constexpr char c_BuiltInIdQualifier[] = "builtin:";

// The id of the JS engine in folder `folder` of `layer`.
inline std::string JsEngineIdOf(EngineLayer layer, std::string_view folder) {
    std::string id = c_JsEngineIdPrefix;
    if (layer == EngineLayer::BuiltIn) {
        id += c_BuiltInIdQualifier;
    }
    id += folder;
    return id;
}

// The longest folder name in `layer` whose JS engine id can still name the
// engine's settings key. What comes before the name is ASCII, so its bytes
// are the UTF-16 units the registry counts.
inline size_t MaxEngineFolderNameLength(EngineLayer layer) {
    return RegistryKey::c_MaxKeyNameLength - JsEngineIdOf(layer, {}).size();
}

// Whether `name` can be the folder of an engine in `layer`: a file name
// that is not a hidden folder's, holds nothing Win32 paths drop or read as
// separators or wildcards, survives the trip to UTF-8 the id takes, and is
// short enough for the id to name the engine's settings key.
inline bool IsEngineFolderName(EngineLayer layer, std::wstring_view name) {
    // A dot first is a hidden folder's (and "." and ".."); a dot or space
    // last is dropped from Win32 paths, which then name another folder.
    if (name.empty() || name.size() > MaxEngineFolderNameLength(layer) ||
        name.front() == L'.' || name.back() == L'.' || name.back() == L' ') {
        return false;
    }
    // Ids also come from the registry: separators would leave the engines
    // folder, wildcards would match others. A colon also ends each part of
    // an id before the folder name.
    constexpr std::wstring_view c_Reserved = L"<>:\"/\\|?*";
    if (std::ranges::any_of(name, [&](wchar_t ch) {
            return ch < L' ' || c_Reserved.find(ch) != std::wstring_view::npos;
        })) {
        return false;
    }
    // The id is the name in UTF-8, which an unpaired surrogate does not
    // survive.
    return Widen(Narrow(name)) == name;
}

// What follows a format's prefix in an id: the layer, and what names the
// engine in it. The qualifier matches as the registry matches names.
inline std::pair<EngineLayer, std::wstring_view>
SplitEngineLayer(std::wstring_view rest) {
    const std::wstring qualifier = Widen(c_BuiltInIdQualifier);
    if (rest.size() >= qualifier.size() &&
        SameIgnoringCase(rest.substr(0, qualifier.size()), qualifier)) {
        return {EngineLayer::BuiltIn, rest.substr(qualifier.size())};
    }
    return {EngineLayer::User, rest};
}

// The engine a JS engine id names.
struct JsEngineRef {
    EngineLayer layer = EngineLayer::User;
    std::wstring_view folder;
};

// The engine JS engine id `id` names; nullopt for any other id. The prefix
// matches as the registry matches names.
inline std::optional<JsEngineRef> ParseJsEngineId(std::wstring_view id) {
    const std::wstring prefix = Widen(c_JsEngineIdPrefix);
    if (id.size() < prefix.size() ||
        !SameIgnoringCase(id.substr(0, prefix.size()), prefix)) {
        return std::nullopt;
    }
    auto [layer, folder] = SplitEngineLayer(id.substr(prefix.size()));
    if (!IsEngineFolderName(layer, folder)) {
        return std::nullopt;
    }
    return JsEngineRef{layer, folder};
}

// Whether engine `id` is on while its settings say nothing. An engine from
// the user's engine directory, in any format, starts off, so one that turns
// up there is not switched to until the user turns it on; the native
// engines, whose ids have no format prefix, and the built-in ones start on.
inline bool EngineEnabledByDefault(std::wstring_view id) {
    size_t prefixEnd = id.find(L':');
    return prefixEnd == std::wstring_view::npos ||
           SplitEngineLayer(id.substr(prefixEnd + 1)).first ==
               EngineLayer::BuiltIn;
}

// The order discovery lists JS engines in, after the native engine and
// before engineOrder rearranges them: the built-in ones first, then by
// folder name, bytewise. Ids do not sort this way: a user folder's can fall
// between two built-in ones'.
inline bool DiscoveredBefore(EngineLayer leftLayer, std::string_view leftFolder,
                             EngineLayer rightLayer,
                             std::string_view rightFolder) {
    if (leftLayer != rightLayer) {
        return leftLayer == EngineLayer::BuiltIn;
    }
    return leftFolder < rightFolder;
}

} // namespace MacishType::Windows
