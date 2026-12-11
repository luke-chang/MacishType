#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/WebKeyEvent.h"


namespace MacishType {

// Host seam interfaces: the platform capabilities the core engine host
// needs from whichever process embeds it. Implementations are installed
// process-wide once at startup via setHostServices(), before any other
// core call — several consumers are free functions with no instance to
// hang a reference on.
//
// Threading contract: the host runs on a single loop thread. Every seam
// method is invoked on that thread only.

class ResourceLocator {
public:
    virtual ~ResourceLocator() = default;

    // Shared runtime script installed by the platform package
    // ("hostglue.js", "globals.js"). Empty path = not installed.
    virtual std::filesystem::path
    locateRuntimeScript(std::string_view fileName) = 0;

    // Per-language host data table ("SymbolNames", "WordFrequency",
    // "AssociatedDictionary") keyed by the manifest's intended language.
    // Empty path = no table for this language.
    virtual std::filesystem::path
    locateDataTable(std::string_view fileBase, std::string_view language) = 0;
};

class PlatformInfo {
public:
    virtual ~PlatformInfo() = default;

    // "MacishType/<version> (<platform tokens>) <host>/<version>" — core
    // appends the JS engine token itself (only core knows the
    // interpreter and its version).
    virtual std::string userAgentPrefix() = 0;

    // BCP-47 language preferences, most preferred first, spelled as the
    // platform has them; core drops the scripts a tag's language and region
    // already imply. Feeds navigator.languages and manifest name
    // localization.
    virtual std::vector<std::string> preferredLanguages() = 0;
};

class Translator {
public:
    virtual ~Translator() = default;

    // msgid -> localized text in the host UI language; returns the msgid
    // unchanged when no translation exists.
    virtual std::string translate(const char *text) = 0;
};

class FontCoverageProvider {
public:
    virtual ~FontCoverageProvider() = default;

    // Base64 codepoint-coverage bitmap for the manifest fontCoverage
    // module. Cached by the provider; the reference stays valid until the
    // bitmap changes. A provider that follows font changes while engines
    // run announces each change that alters the bitmap with
    // JsEngineHost::notifyFontCoverageChanged().
    virtual const std::string &coverageBitmapBase64() = 0;
};

class NavigationRule {
public:
    virtual ~NavigationRule() = default;

    // The candidate window navigation the host dispatches `event` with,
    // which navigationIntent hands engines; nullopt for a key the host
    // does not navigate on. The direction is a static contract string.
    virtual std::optional<NavigationIntent>
    navigationIntent(const WebKeyEvent &event) = 0;
};

struct HostServices {
    ResourceLocator *resources = nullptr;
    PlatformInfo *platform = nullptr;
    Translator *translator = nullptr;
    // Optional: null falls back to full coverage (no candidate filtering).
    FontCoverageProvider *fontCoverage = nullptr;
    // Optional: null answers navigationIntent by the shared rule
    // (navigationIntent in WebKeyEvent.h).
    NavigationRule *navigation = nullptr;
};

// Pointers are borrowed; the host keeps them alive for the process
// lifetime. A missing translator degrades gracefully (the msgid comes back
// untranslated); resources and platform are required before any engine
// loads. The log sink is installed separately with MacishType::setLogger(),
// so it has exactly one owner.
void setHostServices(const HostServices &services);
const HostServices &hostServices();

// Translation through the installed Translator; the msgid unchanged when
// none is installed. Free function so call sites keep the shape they had
// against the addon-side helper.
std::string translated(const char *text);

// The associated-mode dictionary bundled for `language`; empty when there is
// none.
std::filesystem::path associatedDictionaryPath(const std::string &language);

} // namespace MacishType
