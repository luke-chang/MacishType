#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "MacishType/JsonValue.h"

#include "../Common/HostLocale.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineDiscovery.h"
#include "../MacishTypeHost/SettingsStore.h"

namespace MacishType::Windows {

// An engine as the host lists it, with the user's settings for it.
struct Engine {
    // As the registry names the engine's key.
    std::wstring id;
    std::wstring name;
    std::wstring badge;
    bool native = false;
    bool enabled = true;
    // The JS engine's folder and manifest; nullopt for the native engine.
    std::optional<JsEngineInfo> js;
    // Whether the host has an associated-mode dictionary for the engine's
    // language; its switch shows only then.
    bool associatedAvailable = false;
    bool associatedMode = false;
    // What associatedMode is while the user has not set it.
    bool associatedDefault = false;
    // The manifest.settings values the engine reads, by key, in the form
    // conditions compare.
    std::map<std::string, MacishType::JsonValue> values;
    // The locale the engine's text is drawn in: the host takes engines in
    // its own language only.
    std::wstring language = c_HostLocale;
};

// Reads the settings and the engines, in the order the host lists them.
void LoadEngines();
// Reads the settings again and gives the engines what changed; false when
// nothing did or they cannot be read.
bool ReloadSettings();
std::vector<Engine> &Engines();
const SettingsSnapshot &Settings();

} // namespace MacishType::Windows
