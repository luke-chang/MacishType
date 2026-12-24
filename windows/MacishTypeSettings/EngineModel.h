#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "MacishType/JsonValue.h"

#include "../Common/HostLocale.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineDiscovery.h"
#include "../MacishTypeHost/SettingsStore.h"
#include "HostStates.h"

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
    // The user's candidate font size, the host's default while unset.
    int fontSize = SettingsNames::c_CandidateWindowFontSizeDefault;
    // The manifest.settings values the engine reads, by key, in the form
    // conditions compare.
    std::map<std::string, MacishType::JsonValue> values;
    // The locale the engine's text is drawn in: the host takes engines in
    // its own language only.
    std::wstring language = c_HostLocale;
    // What the host says of loading the engine when the app shows it, a
    // failure or a stale engine; Unknown otherwise.
    EngineLoad load;
    // The reload counter last written for the engine, until the host
    // reports it served; 0 for none.
    uint64_t reloadRequest = 0;

    bool operator==(const Engine &) const = default;
};

// The engine `id` names, matched the way the registry matches names; null
// when none does.
const Engine *FindEngine(const std::vector<Engine> &engines,
                         const std::wstring &id);
// Reads the settings and the engines, in the order the host lists them.
void LoadEngines();
// Whether the engine folders or their manifests changed since the engines
// were read; true takes the change as seen, so RereadEngines must follow.
// An engine directory that cannot be listed in full counts as unchanged.
bool EngineFoldersChanged();
// What a change to the model changed of what the app shows.
struct ShownChange {
    bool pane = false;
    // The ids of the pages that show something else.
    std::vector<std::wstring> pages;

    void Add(const ShownChange &more) {
        pane = pane || more.pane;
        pages.insert(pages.end(), more.pages.begin(), more.pages.end());
    }
};
// Reads the engines again, keeping what the host said of each. With
// `hostRunning`, also keeps those the host keeps although their folder no
// longer reads; a host that starts later drops them.
ShownChange RereadEngines(bool hostRunning);
// Reads the settings again and gives the engines what changed; nothing
// changes when they cannot be read.
ShownChange ReloadSettings();
// Gives the engines what the host says of them, nothing when no host
// answered.
ShownChange ApplyHostStates(const HostStates &states);
// Asks the host to reload the engine, which it reports done in a later
// reply; false when the request could not be written, which is logged.
bool RequestReload(const std::wstring &id);
std::vector<Engine> &Engines();
const SettingsSnapshot &Settings();

} // namespace MacishType::Windows
