#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "MacishType/Intl.h"

#include "EventLoop.h"
#include "WindowWatchers.h"

namespace MacishType::Windows {

class EngineCatalog;
class InputEngine;

// Opens the Find Input Code window for the menu and answers it
// (lookupEngines and lookup in PipeProtocol.h): which engines can look
// characters up, and the codes they have for some text. An engine is loaded
// on its first lookup, on a later turn of the loop, and readies its codes
// before each one; a call waits for neither, as the window asks again once
// it is told. Every engine a caller looked up is held until the caller's
// process exits, so going back to one is instant, and one loaded for lookups
// alone is unloaded with the last hold. Loop thread only.
class LookupService {
public:
    struct Hooks {
        // Whether a context of a process other than `besides` has a session
        // on the engine, running or not.
        std::function<bool(const InputEngine &, const std::set<DWORD> &besides)>
            hasSession;
        // Follow a caller's process, whose exit comes to ProcessExited, and
        // stop following it.
        std::function<void(DWORD pid)> watchProcess;
        std::function<void(DWORD pid)> unwatchProcess;
        // An engine loaded for lookups alone was unloaded.
        std::function<void()> unloaded;
    };

    LookupService(EventLoop *loop, EngineCatalog *engines,
                  MacishType::IntlCache *intl, Hooks hooks);
    ~LookupService();
    LookupService(const LookupService &) = delete;
    LookupService &operator=(const LookupService &) = delete;

    // The replies to the two methods, for the process `pid`; `callback`, its
    // window, hears when asking again may answer differently.
    std::string EnginesReply(DWORD pid, HWND callback);
    std::string LookupReply(DWORD pid, HWND callback,
                            const std::string &engineId,
                            const std::string &text, size_t from);

    // Opens the window on an engine, for the menu. `asked` is the callback
    // window of the TIP asked for the text selected in its application, which
    // comes to SelectionRead; null opens the window without text at once, as
    // does a TIP that does not answer in time.
    void OpenWindow(const std::string &engineId, HWND asked);
    // False when nobody asked the TIP behind `callback`, or not any more.
    bool SelectionRead(HWND callback, const std::string &text);

    // Has every caller ask again, once the loop turn ends: which engines
    // there are, their names, order or switches may have changed.
    void NotifyCallers() { _callers.Ring(); }
    // `engine` is about to be replaced, dropped or unloaded, its sessions
    // still there: what it prepared goes with it, and the next lookup starts
    // over on what replaces it, held as the engine was.
    void EngineGoes(const InputEngine &engine);
    // The engine of `engineId` was read again, replaced or dropped, before
    // anything else could load what replaced it.
    void EngineRefreshed(const std::string &engineId);
    void AllEnginesGo();
    void ProcessExited(DWORD pid);

private:
    struct EngineLookup {
        enum class State {
            Preparing,
            // The codes are ready, and no lookup was answered since.
            Ready,
            // One was, so the engine readies them again before the next.
            Answered,
            Failed,
        };

        explicit EngineLookup(InputEngine *engine) : engine(engine) {}
        // An entry that goes hears no more of its prepare.
        ~EngineLookup();
        EngineLookup(const EngineLookup &) = delete;
        EngineLookup &operator=(const EngineLookup &) = delete;

        // Null once the engine went, until a lookup takes up what replaced
        // it; EngineGoes lets go of the engine before it goes.
        InputEngine *engine;
        State state = State::Preparing;
        // The processes that looked the engine up.
        std::set<DWORD> holders;
        // The ones told the codes are not ready yet, who ask again once they
        // settle. Nobody else is told: one that has its answer would look up
        // again, and an engine that readies its codes anew each time would
        // keep two windows asking in turn.
        std::set<DWORD> waiting;
        // Whether the engine, or one it replaced, was loaded for the lookup,
        // and whether what it prepared is held.
        bool loaded = false;
        bool held = false;
        // Names the wait for the prepare last started.
        uint64_t wait = 0;
        // Loads the engine, then ends a prepare that never settles.
        EventLoop::Handle pending;
    };

    // What the window opens on: while `asked` is set the text is still to
    // come, after that the window's lookupEngines takes it.
    struct Opening {
        std::string engineId;
        HWND asked = nullptr;
        std::string text;
        // Goes on without the text, then forgets what no window took.
        EventLoop::Handle pending;
    };

    void StartWindow(const std::string &text);
    void AddCaller(DWORD pid, HWND callback);
    void CallerGone(DWORD pid);
    void Load(EngineLookup &lookup);
    // Has the engine ready its codes, which may settle inside the call.
    void Prepare(EngineLookup &lookup);
    // Tells whoever waits.
    void Settle(EngineLookup &lookup, bool ready);
    using Lookups = std::map<std::string, EngineLookup>;
    // Lets go of an engine nobody looks up any more.
    void Release(Lookups::iterator found);

    EventLoop *_loop;
    EngineCatalog *_engines;
    MacishType::IntlCache *_intl;
    Hooks _hooks;
    // One whose window is gone is dropped here too, as its process may be
    // one that cannot be watched.
    WindowWatchers _callers;
    // By engine id.
    Lookups _lookups;
    std::optional<Opening> _opening;
};

} // namespace MacishType::Windows
