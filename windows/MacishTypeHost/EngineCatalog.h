#pragma once

#include <memory>
#include <string>
#include <vector>

#include "MacishType/Intl.h"

#include "ExampleEngine/ExampleEngine.h"

namespace MacishType::Windows {

class JavaScriptEngine;
class JsHostEventLoop;

// The engines this host runs, in discovery order (the native engine first,
// then the JS engines by folder name), and the rotation the user steps
// through. It knows nothing of the sessions running on them.
class EngineCatalog {
public:
    EngineCatalog(JsHostEventLoop *jsHostLoop, MacishType::IntlCache *intl);
    ~EngineCatalog();
    EngineCatalog(const EngineCatalog &) = delete;
    EngineCatalog &operator=(const EngineCatalog &) = delete;

    // Rediscovers the JS engines. The previous ones are destroyed, so every
    // session on them must be gone first.
    void LoadJsEngines();

    // What the switcher lists, in order; never empty.
    const std::vector<InputEngine *> &Rotation() const { return _rotation; }
    InputEngine *FindInRotation(const std::string &id) const;

    // The engine last typed in, else the rotation's head: where a context
    // the host has not seen starts.
    InputEngine *LastUsed() const;
    void Use(const InputEngine &engine) { _lastUsedId = engine.Id(); }

private:
    void RebuildRotation();

    JsHostEventLoop *_jsHostLoop;
    MacishType::IntlCache *_intl;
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
