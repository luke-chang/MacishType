#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Intl.h"

#include "ExampleEngine/ExampleEngine.h"

namespace MacishType::Windows {

class JavaScriptEngine;
class JsHostEventLoop;
struct JsEngineInfo;
struct SettingsSnapshot;

// The engines this host runs, in discovery order (the native engine first,
// then the JS engines by folder name), and the rotation the user steps
// through. It knows nothing of the sessions running on them.
class EngineCatalog {
public:
    // `statusChanged` hears whenever an engine's LoadStatus may read
    // differently: one loaded, or the engines were rediscovered.
    EngineCatalog(JsHostEventLoop *jsHostLoop, MacishType::IntlCache *intl,
                  std::function<void()> statusChanged);
    ~EngineCatalog();
    EngineCatalog(const EngineCatalog &) = delete;
    EngineCatalog &operator=(const EngineCatalog &) = delete;

    // Rediscovers the JS engines, giving them their part of `settings`, the
    // snapshot last applied. The previous ones are destroyed, so every
    // session on them must be gone first.
    void LoadJsEngines(const SettingsSnapshot &settings);

    // The JS engine `id` names, matched as a registry key name is; null for
    // the native engine or an id no engine has.
    InputEngine *FindJsEngine(std::wstring_view id) const;
    // Rereads `engine`'s folder and puts what it finds in its place, loaded
    // when the engine had been tried, as a session would have it; drops it
    // when the folder is gone or its language is no longer this host's. A
    // manifest that no longer parses, or a folder that cannot be read, fails
    // the reload: the engine keeps its old identity but stays unloaded until
    // a later reload. Every session on it must be gone first.
    void ReloadJsEngine(const InputEngine *engine,
                        const SettingsSnapshot &settings);
    // Takes in the folder JS engine id `id` names, which no engine here
    // has, unloaded like a discovered one; false when there is no such
    // folder or this host does not take it.
    bool AdmitJsEngine(std::wstring_view id, const SettingsSnapshot &settings);

    // Gives every engine its settings and arranges the rotation: the
    // engines engineOrder names first, the rest in discovery order, leaving
    // out the ones turned off; ids match as the registry keys they name do.
    // Returns whether the rotation changed.
    bool ApplySettings(const SettingsSnapshot &settings);

    // Every engine, in discovery order.
    const std::vector<InputEngine *> &All() const { return _engines; }
    // What the switcher lists, in order; empty when every engine is turned
    // off.
    const std::vector<InputEngine *> &Rotation() const { return _rotation; }
    InputEngine *FindInRotation(const std::string &id) const;
    bool InRotation(const InputEngine *engine) const;

    // The engine last typed in, else the rotation's head: where a context
    // the host has not seen starts. Null when the rotation is empty.
    InputEngine *LastUsed() const;
    void Use(const InputEngine &engine) { _lastUsedId = engine.Id(); }

private:
    // The engine `info` describes, set up with `settings`; null when this
    // host does not take it.
    std::unique_ptr<JavaScriptEngine> Admit(JsEngineInfo info,
                                            const SettingsSnapshot &settings);
    // Puts the JS engines in discovery order and lists every engine and the
    // rotation from them, after any change to which engines there are.
    void Relist(const SettingsSnapshot &settings);
    void RebuildRotation(const SettingsSnapshot &settings);

    JsHostEventLoop *_jsHostLoop;
    MacishType::IntlCache *_intl;
    std::function<void()> _statusChanged;
    // Read once: a reload keeps them.
    std::vector<std::string> _languages;
    ExampleEngine _example;
    std::vector<std::unique_ptr<JavaScriptEngine>> _jsEngines;
    std::vector<InputEngine *> _engines{&_example};
    std::vector<InputEngine *> _rotation{&_example};
    // An id, because a reload rebuilds the lists.
    std::string _lastUsedId;
};

} // namespace MacishType::Windows
