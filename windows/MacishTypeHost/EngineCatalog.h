#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "MacishType/Intl.h"

#include "ExampleEngine/ExampleEngine.h"

namespace MacishType::Windows {

class JavaScriptEngine;
class JsHostEventLoop;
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
