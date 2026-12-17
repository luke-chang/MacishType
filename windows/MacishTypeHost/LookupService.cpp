#include "LookupService.h"

#include <chrono>
#include <string_view>
#include <utility>
#include <vector>

#include "MacishType/GraphemeIndex.h"
#include "MacishType/LookupCharacters.h"
#include "MacishType/Utf8.h"

#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"
#include "AppLauncher.h"
#include "EngineCatalog.h"
#include "InputEngine.h"
#include "LookupRows.h"

namespace MacishType::Windows {

namespace {

// How long an engine may take to ready its codes. The engine's own code is
// cut off far sooner; this is for a promise it never settles.
constexpr std::chrono::seconds c_PrepareTimeout{25};

// How long the TIP may take to read the selection: one from before an
// upgrade never answers.
constexpr std::chrono::milliseconds c_SelectionTimeout{500};

// How long what the window is to show waits for it, so that a window that
// failed to start leaves nothing to one the user opens later.
constexpr std::chrono::seconds c_OpeningLifetime{30};

// Where the rows of a lookup reply stop, short of the message they share
// with what follows them.
constexpr size_t c_LookupRowsLimit = c_MaxMessageBytes * 3 / 4;

// How long one reply may look characters up: every application's keys wait
// meanwhile.
constexpr std::chrono::milliseconds c_LookupTime{50};

constexpr char c_Unavailable[] = R"({"ok":false,"error":"unavailable"})";

} // namespace

LookupService::EngineLookup::~EngineLookup() {
    if (engine != nullptr) {
        engine->CancelReverseLookupWait(wait);
    }
}

LookupService::LookupService(EventLoop *loop, EngineCatalog *engines,
                             MacishType::IntlCache *intl, Hooks hooks)
    : _loop(loop), _engines(engines), _intl(intl), _hooks(std::move(hooks)),
      _callers(loop, LookupChangedMessage(),
               [this](DWORD pid) { CallerGone(pid); }) {}

LookupService::~LookupService() {
    for (const auto &[pid, window] : _callers.All()) {
        _hooks.unwatchProcess(pid);
    }
}

std::string LookupService::EnginesReply(DWORD pid, HWND callback) {
    AddCaller(pid, callback);
    const InputEngine *lastUsed = _engines->LastUsed();
    std::string json = R"({"ok":true,"lastUsed":)";
    AppendJsonString(json, lastUsed != nullptr ? lastUsed->Id() : "");
    json += R"(,"engines":[)";
    for (const InputEngine *engine : _engines->Ordered()) {
        if (!engine->ReverseLookup()) {
            continue;
        }
        if (json.back() != '[') {
            json += ',';
        }
        json += R"({"id":)";
        AppendJsonString(json, engine->Id());
        json += R"(,"name":)";
        AppendJsonString(json, engine->Name());
        json += R"(,"label":)";
        AppendJsonString(json, engine->Label());
        json += '}';
    }
    json += ']';
    if (_opening && _opening->asked == nullptr) {
        json += R"(,"open":{"engine":)";
        AppendJsonString(json, _opening->engineId);
        json += R"(,"text":)";
        AppendJsonString(json, _opening->text);
        json += '}';
        _opening.reset();
    }
    json += '}';
    return json;
}

std::string LookupService::LookupReply(DWORD pid, HWND callback,
                                       const std::string &engineId,
                                       const std::string &text, size_t from) {
    if (!MacishType::isStrictUtf8(text)) {
        return R"({"ok":false,"error":"bad-text"})";
    }
    InputEngine *engine = _engines->Find(engineId);
    if (engine == nullptr || !engine->ReverseLookup()) {
        return c_Unavailable;
    }
    AddCaller(pid, callback);
    auto [found, added] = _lookups.try_emplace(engineId, engine);
    EngineLookup &lookup = found->second;
    lookup.holders.insert(pid);
    if (added || lookup.engine == nullptr) {
        lookup.engine = engine;
        lookup.pending =
            _loop->PostDeferred([this, &lookup] { Load(lookup); });
    } else if (lookup.state == EngineLookup::State::Answered && from == 0) {
        // Settings the user changed since reach the engine before it answers,
        // unless a session on it is running. Over them, or for reasons of its
        // own, it may have dropped its codes, so it gets to ready them before
        // every lookup.
        engine->ApplySettingsWhileIdle();
        Prepare(lookup);
    }
    switch (lookup.state) {
    case EngineLookup::State::Preparing:
        lookup.waiting.insert(pid);
        return R"({"ok":true,"state":"preparing"})";
    case EngineLookup::State::Failed:
        return R"({"ok":true,"state":"failed"})";
    case EngineLookup::State::Ready:
    case EngineLookup::State::Answered:
        break;
    }
    lookup.state = EngineLookup::State::Answered;
    MacishType::GraphemeIndex index(*_intl, text);
    const auto deadline = std::chrono::steady_clock::now() + c_LookupTime;
    std::string json = R"({"ok":true,"state":"ready",)";
    AppendLookupRows(
        json, MacishType::lookupCharacters(index), from,
        [engine](const std::string &character) {
            return engine->ReverseLookupCodes(character);
        },
        c_LookupRowsLimit,
        [deadline] { return std::chrono::steady_clock::now() >= deadline; });
    json += '}';
    return json;
}

void LookupService::OpenWindow(const std::string &engineId, HWND asked) {
    _opening.emplace();
    _opening->engineId = engineId;
    if (asked == nullptr) {
        StartWindow({});
        return;
    }
    _opening->asked = asked;
    _opening->pending = _loop->PostDelayed(c_SelectionTimeout, [this] {
        MACISHTYPE_INFO() << "no word of the selection, looking up nothing";
        StartWindow({});
    });
}

bool LookupService::SelectionRead(HWND callback, const std::string &text) {
    if (!_opening || _opening->asked == nullptr ||
        _opening->asked != callback) {
        return false;
    }
    // A unit takes three bytes of UTF-8 at most. The text stays out of the
    // log, whatever it is.
    bool sound = text.size() <= c_MaxSelectedUnits * 3 &&
                 MacishType::isStrictUtf8(text);
    StartWindow(sound ? text : std::string());
    return true;
}

void LookupService::StartWindow(const std::string &text) {
    _opening->asked = nullptr;
    _opening->text = text;
    _opening->pending = _loop->PostDelayed(c_OpeningLifetime,
                                           [this] { _opening.reset(); });
    OpenLookupApp();
}

void LookupService::EngineGoes(const InputEngine &engine) {
    auto found = _lookups.find(engine.Id());
    if (found == _lookups.end()) {
        return;
    }
    // What it prepared goes with the engine; one that no lookup took up
    // since the engine before it went prepared nothing.
    EngineLookup &lookup = found->second;
    if (lookup.engine != nullptr) {
        lookup.engine->CancelReverseLookupWait(lookup.wait);
    }
    // Who holds it passes on to what replaces it, which the next lookup takes
    // up. So may the lookups' say over unloading it, where they alone had the
    // engine loaded, their callers' own sessions aside (see EngineRefreshed).
    lookup.loaded =
        lookup.loaded && !_hooks.hasSession(engine, lookup.holders);
    lookup.engine = nullptr;
    lookup.state = EngineLookup::State::Preparing;
    lookup.waiting.clear();
    lookup.held = false;
    lookup.wait = 0;
    lookup.pending = {};
    NotifyCallers();
}

void LookupService::EngineRefreshed(const std::string &engineId) {
    auto found = _lookups.find(engineId);
    if (found == _lookups.end() || found->second.engine != nullptr) {
        return;
    }
    // A reload loads what replaces a loaded engine at once, the one lookups
    // loaded included; what else loads it does so for a session.
    InputEngine *replacement = _engines->Find(engineId);
    if (replacement == nullptr ||
        replacement->LoadStatus().state != EngineLoadStatus::State::Loaded) {
        found->second.loaded = false;
    }
}

void LookupService::AllEnginesGo() {
    _lookups.clear();
    NotifyCallers();
}

void LookupService::ProcessExited(DWORD pid) {
    if (_callers.Remove(pid)) {
        CallerGone(pid);
    }
}

void LookupService::AddCaller(DWORD pid, HWND callback) {
    if (_callers.Add(pid, callback)) {
        MACISHTYPE_INFO() << "input codes looked up by pid " << pid;
        _hooks.watchProcess(pid);
    }
}

void LookupService::CallerGone(DWORD pid) {
    _hooks.unwatchProcess(pid);
    for (auto it = _lookups.begin(); it != _lookups.end();) {
        auto current = it++;
        std::set<DWORD> &holders = current->second.holders;
        if (holders.erase(pid) != 0 && holders.empty()) {
            Release(current);
        }
    }
}

void LookupService::Load(EngineLookup &lookup) {
    InputEngine &engine = *lookup.engine;
    const bool untried =
        engine.LoadStatus().state == EngineLoadStatus::State::NotTried;
    if (!engine.EnsureLoaded()) {
        Settle(lookup, false);
        return;
    }
    // Or loaded the engine this one replaced.
    lookup.loaded = lookup.loaded || untried;
    // Loading reads the manifest again, which may no longer declare it.
    if (!engine.ReverseLookup()) {
        Release(_lookups.find(engine.Id()));
        NotifyCallers();
        return;
    }
    engine.ApplySettingsWhileIdle();
    engine.HoldReverseLookup();
    lookup.held = true;
    Prepare(lookup);
}

void LookupService::Prepare(EngineLookup &lookup) {
    lookup.state = EngineLookup::State::Preparing;
    lookup.wait = lookup.engine->PrepareReverseLookup(
        [this, &lookup](bool ready) { Settle(lookup, ready); });
    if (lookup.state != EngineLookup::State::Preparing) {
        return;
    }
    lookup.pending = _loop->PostDelayed(c_PrepareTimeout, [this, &lookup] {
        MACISHTYPE_ERROR() << lookup.engine->Id()
                           << ": prepareReverseLookup did not settle";
        lookup.engine->CancelReverseLookupWait(lookup.wait);
        Settle(lookup, false);
    });
}

void LookupService::Settle(EngineLookup &lookup, bool ready) {
    lookup.state =
        ready ? EngineLookup::State::Ready : EngineLookup::State::Failed;
    lookup.pending = {};
    if (!ready) {
        MACISHTYPE_INFO() << lookup.engine->Id()
                          << ": input codes unavailable";
    }
    for (DWORD pid : std::exchange(lookup.waiting, {})) {
        _callers.Tell(pid);
    }
}

void LookupService::Release(Lookups::iterator found) {
    // Off the list first: letting go runs the engine's code.
    auto released = _lookups.extract(found);
    EngineLookup &lookup = released.mapped();
    // One whose engine went holds nothing of what replaced it, which it may
    // still have to unload.
    InputEngine *engine = lookup.engine != nullptr
                              ? lookup.engine
                              : _engines->Find(released.key());
    if (engine == nullptr) {
        return;
    }
    engine->CancelReverseLookupWait(lookup.wait);
    if (lookup.held) {
        engine->ReleaseReverseLookup();
    }
    if (lookup.loaded && !_hooks.hasSession(*engine, {})) {
        engine->UnloadAfterLookup();
        _hooks.unloaded();
    }
}

} // namespace MacishType::Windows
