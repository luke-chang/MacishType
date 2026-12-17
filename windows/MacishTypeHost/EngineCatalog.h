#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Intl.h"

#include "ExampleEngine/ExampleEngine.h"
#include "JavaScriptEngine/EngineId.h"

namespace MacishType::Windows {

class FullwidthStore;
class SimplifiedOutput;
class JavaScriptEngine;
class JsHostEventLoop;
struct JsEngineInfo;
struct SettingsSnapshot;

// What EngineCatalog::RefreshJsEngine made of a folder.
struct EngineRefresh {
    enum class Change {
        // No engine had the folder, and none was taken in.
        None,
        // An engine was taken in from a folder no engine had.
        Added,
        // The engine was replaced in place by what its folder holds now.
        Replaced,
        // The folder could not be read again: the engine stays, failed.
        Failed,
        // The engine was dropped, its folder gone.
        FolderGone,
        // The engine was dropped, its manifest now targeting another
        // language.
        OtherLanguage,
    };
    Change change = Change::None;
    // The engine taken in, or the one replaced, failed or dropped, as it
    // was.
    std::string id;
    std::string name;
    bool rotationChanged = false;
};

// The engines this host runs, in discovery order (the native engine first,
// in a build that has one, then the built-in JS engines and the user's,
// each by folder name), and the rotation the user steps through. It knows
// nothing of the sessions running on them.
class EngineCatalog {
public:
    // What hears that the engine in folder `folder`, whose storage is
    // outside the user's engine directory (a built-in one's), has storage
    // listeners, with its storage `root`, or with an empty `root` that it
    // has none, was unloaded, or goes. The user's engines need no such
    // watch: the engine directory's own covers their storage.
    using StorageWatchHook = std::function<void(
        const std::wstring &folder, const std::filesystem::path &root)>;
    // What hears that fetches of the user's engine in folder `folder` that
    // failed resolve now, with `path` as JavaScriptEngine's `fetchRecovered`
    // has it.
    using FetchRecoveryHook = std::function<void(const std::wstring &folder,
                                                 const std::string &path)>;
    // What hears that the LoadStatus of JS engine `engine` changed, or that
    // a reload failed it again.
    using EngineStatusHook = std::function<void(const InputEngine &engine)>;

    // `statusChanged` hears whenever an engine's LoadStatus may read
    // differently: one loaded or failed, or the engines were rediscovered.
    // `fullwidth` holds the JS engines' full-width modes and `simplified`
    // their Simplified Chinese output, which they read and write; both must
    // outlive the catalog.
    EngineCatalog(JsHostEventLoop *jsHostLoop, MacishType::IntlCache *intl,
                  FullwidthStore *fullwidth, SimplifiedOutput *simplified,
                  std::function<void()> statusChanged,
                  StorageWatchHook watchStorage,
                  FetchRecoveryHook fetchRecovered,
                  EngineStatusHook engineStatusChanged);
    ~EngineCatalog();
    EngineCatalog(const EngineCatalog &) = delete;
    EngineCatalog &operator=(const EngineCatalog &) = delete;

    // Rediscovers the JS engines, giving them their part of `settings`, the
    // snapshot last applied. The previous ones are destroyed, so every
    // session on them must be gone first. Called through EngineReloads,
    // which keeps the list of stale engines in step.
    void LoadJsEngines(const SettingsSnapshot &settings);

    // The JS engine in folder `folder` of `layer`, matched as the file
    // system matches names; null when no engine has it.
    InputEngine *FindJsEngine(EngineLayer layer,
                              std::wstring_view folder) const;
    // Rereads folder `folder` of `layer` and brings its engine in line. What it
    // finds replaces the engine in place, unloaded unless `loadTried` and the
    // engine had been tried, as a session would have it. A manifest that
    // no longer parses, or a folder that cannot be read, fails the reload:
    // the engine keeps its old identity but stays unloaded until a later
    // one. A folder gone, or no longer this host's, drops its engine; one
    // no engine has is taken in, unloaded like a discovered one. Every
    // session on the engine must be gone first. Called through
    // EngineReloads, as LoadJsEngines is.
    EngineRefresh RefreshJsEngine(EngineLayer layer, std::wstring_view folder,
                                  bool loadTried,
                                  const SettingsSnapshot &settings);

    // What JavaScriptEngine::ReloadTrigger says of `engine`; nullopt for
    // the native engine.
    std::optional<std::string>
    ReloadTrigger(const InputEngine &engine,
                  const std::set<std::string> &changedPaths);
    void HandleStorageChanges(const InputEngine &engine,
                              const std::set<std::string> &changedPaths);
    // JavaScriptEngine::HasRuntime; false for the native engine.
    bool HasRuntime(const InputEngine &engine) const;
    // The folders of the JS engines of `layer` never tried, in discovery
    // order.
    std::vector<std::wstring> UntriedEngines(EngineLayer layer) const;
    // The folders of the JS engines of `layer`, in discovery order.
    std::vector<std::wstring> EngineFolders(EngineLayer layer) const;

    // Gives every engine its settings and arranges the rotation: the
    // engines engineOrder names first, the rest in discovery order, leaving
    // out the ones turned off; ids match as the registry keys they name do.
    // Returns whether the rotation changed.
    bool ApplySettings(const SettingsSnapshot &settings);

    // Every engine, in discovery order.
    const std::vector<InputEngine *> &All() const { return _engines; }
    // Every engine, the ones turned off included, in the rotation's order.
    const std::vector<InputEngine *> &Ordered() const { return _ordered; }
    // What the switcher lists, in order; empty when there is no engine or
    // every one is turned off.
    const std::vector<InputEngine *> &Rotation() const { return _rotation; }
    // The engine `id` names, the ones turned off included; null when there is
    // none.
    InputEngine *Find(const std::string &id) const;
    InputEngine *FindInRotation(const std::string &id) const;
    bool InRotation(const InputEngine *engine) const;

    // The engine last typed in or picked, else the rotation's head: where a
    // context the host has not seen starts. Null when the rotation is
    // empty. Kept in the registry, so it outlasts a restart.
    InputEngine *LastUsed() const;
    // For every key a session takes and every engine the user picks.
    void Use(const InputEngine &engine);

private:
    // Stores LastUsed() as lastUsedEngineState when it differs from what was
    // stored, broadcast while the input mode is shared.
    void PublishLastUsed();
    // The engines built into the host, which every listing starts with.
    std::vector<InputEngine *> NativeEngines();
    JavaScriptEngine *JsEngine(const InputEngine &engine) const;
    // The engine `info` describes, set up with `settings`.
    std::unique_ptr<JavaScriptEngine> Admit(JsEngineInfo info,
                                            const SettingsSnapshot &settings);
    // Puts the JS engines in discovery order and lists every engine and the
    // rotation from them, after any change to which engines there are.
    void Relist(const SettingsSnapshot &settings);
    // Logs when the rotation turns empty, or stays empty for another
    // reason, and publishes the engine last used, which may have changed.
    void RebuildRotation(const SettingsSnapshot &settings);
    // By id, which outlasts the pointer of an engine replaced in place.
    std::vector<std::string> RotationIds() const;

    JsHostEventLoop *_jsHostLoop;
    MacishType::IntlCache *_intl;
    FullwidthStore *_fullwidth;
    SimplifiedOutput *_simplified;
    std::function<void()> _statusChanged;
    StorageWatchHook _watchStorage;
    FetchRecoveryHook _fetchRecovered;
    EngineStatusHook _engineStatusChanged;
    // Read once: a reload keeps them.
    std::vector<std::string> _languages;
#ifndef MACISHTYPE_NO_EXAMPLE_ENGINE
    ExampleEngine _example;
#endif
    std::vector<std::unique_ptr<JavaScriptEngine>> _jsEngines;
    // Listed from the start, so settings applied before the first discovery
    // reach the native engines.
    std::vector<InputEngine *> _engines = NativeEngines();
    std::vector<InputEngine *> _ordered;
    std::vector<InputEngine *> _rotation;
    // Why the rotation was empty when last built; empty when it was not.
    std::string_view _emptyReason;
    // An id, because a reload rebuilds the lists.
    std::string _lastUsedId;
    // Whether the registry holds _lastUsedId: false from a failed write
    // until one succeeds.
    bool _lastUsedStored = true;
    // What lastUsedEngineState holds, and whether it holds LastUsed(): false
    // from a failed write until one succeeds.
    std::string _publishedLastUsed;
    bool _lastUsedPublished = true;
    // The settings' shareInputMode, as last applied.
    bool _sharing = false;
    bool _settingsApplied = false;
};

// The fields an activate reply and lastUsedEngineState name `engine` with,
// without the braces; `fullwidthInput` says whether its full-width mode
// works for whoever the fields go to.
void AppendEngineStateJson(std::string &json, const InputEngine *engine,
                           bool fullwidthInput);

} // namespace MacishType::Windows
