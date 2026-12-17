#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>

#include "EngineFolderChange.h"
#include "EventLoop.h"
#include "JavaScriptEngine/EngineId.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

class EngineCatalog;
class InputEngine;
struct EngineRefresh;
struct FolderChangeFacts;

// When the JS engines are read again: on a change to their folders, once
// the session holding a stale one back ends, when automatic reloads come
// back on, and on a request from the settings app. What a change calls for
// is ReloadPolicy's; this carries it out. Loop thread only.
class EngineReloads {
public:
    // What the reloads need of the sessions and the rest of the host.
    struct Hooks {
        // Whether a session is typing on the engine.
        std::function<bool(const InputEngine &)> inUse;
        // Ends every session on the engine, which is about to go, and drops
        // what a lookup prepared; their TIPs activate again onto what
        // replaces it.
        std::function<void(const InputEngine &)> endSessions;
        std::function<void()> rotationChanged;
        // An engine folder was read again: its manifest may have turned
        // associated mode on.
        std::function<void()> folderRead;
        // What engineStates reports changed: an engine went stale, or a
        // request was served.
        std::function<void()> statesChanged;
        // An engine folder was read again, with what came of it.
        std::function<void(const EngineRefresh &)> refreshed;
        // `file` changed of what engine `id`, named `name`, reads; `waits`
        // as EngineNotices::Updated takes it.
        std::function<void(const std::string &id, const std::string &name,
                           const std::string &file, bool waits)>
            edited;
        // Engine `id` no longer waits for a reload.
        std::function<void(const std::string &id)> staleCleared;
    };

    // `settings` is the snapshot last applied, read as it changes.
    EngineReloads(EventLoop *loop, EngineCatalog *engines,
                  const SettingsSnapshot *settings, Hooks hooks);
    EngineReloads(const EngineReloads &) = delete;
    EngineReloads &operator=(const EngineReloads &) = delete;

    // Discovers the JS engines at startup. The requests made so far are
    // served by that discovery: a read that fails leaves none served, so the
    // next one reloads every engine with a counter, a reload too many rather
    // than one reported done that never ran.
    void Start();
    // Rediscovers the JS engines (EngineCatalog::LoadJsEngines); none is
    // stale after. Every session on them must be gone first.
    void Rediscover();
    // The watcher saw folder `folder` of the user's engine directory change.
    void FolderChanged(const std::wstring &folder, EngineFolderChange change,
                       const std::set<std::string> &paths);
    // Fetches that failed for the user's engine in folder `folder` resolve
    // now, `path` the first of them (JavaScriptEngine's `fetchRecovered`):
    // what the engine reads changed.
    void FetchRecovered(const std::wstring &folder, const std::string &path);
    // The watch on the user's engine directory lost track of what changed:
    // every engine of the user's whose folder is gone goes, and every
    // folder there is read as if everything in it changed. So is the folder
    // of an engine a failed listing leaves out, which may still be there.
    void Rescan();
    // The active session ended, or a lookup let go of its engine. A stale
    // engine it used may reload, on a later turn: the caller may still hold
    // the engine.
    void SessionLeft();
    // Reloads each stale engine whose reload no longer waits.
    void ReloadPending();
    // What the engines missed while automatic reloads were off: a stale
    // engine reloads as it would have, and one of the user's never tried
    // reads its folder again.
    void AutomaticTurnedOn();
    // Reloads each engine whose counter moved since the last one served. A
    // counter the read missed (the app writing while it listed, or deleting
    // it) keeps the value served, so it cannot come back as a change.
    void ServeRequests();
    // Reloads engine `id` now if it waits for a reload, as a request from
    // the settings app would, without the counter. Runs from a posted task.
    void ReloadStale(const std::string &id);
    // The counters served, which engineStates reports.
    const ReloadRequests &Requests() const { return _requests; }
    // Whether `engine` waits for a reload: its files changed while a
    // session held it back, or while automatic reloads were off. It clears
    // with the next reload of the folder, whether that succeeds or not.
    bool Stale(const InputEngine &engine) const;

private:
    // What ReloadPolicy weighs of a change of kind `change` to a folder of
    // the user's whose engine is `engine` (null when none has it), all but
    // what the changed paths say.
    FolderChangeFacts Facts(const InputEngine *engine,
                            EngineFolderChange change) const;
    // Does what `facts` call for in folder `folder` of the user's, whose
    // engine is `engine`; `what` changed, for the log, and `file` is the
    // path that changed of what the engine reads, empty when none is known.
    void CarryOut(const std::wstring &folder, const InputEngine *engine,
                  const FolderChangeFacts &facts, const std::string &what,
                  const std::string &file);
    // Reads folder `folder` of `layer` again, ending the sessions on its
    // engine first; loads what replaces it at once when `loadTried` and it
    // had been tried. Runs from a posted task, never inside a call into the
    // engine, or from the runtime's report of a fetch recovery, after which
    // jshost touches nothing of that runtime.
    EngineRefresh Reload(EngineLayer layer, std::wstring_view folder,
                         bool loadTried);
    bool Waits(const InputEngine &engine) const;

    EventLoop *_loop;
    EngineCatalog *_engines;
    const SettingsSnapshot *_settings;
    Hooks _hooks;
    ReloadRequests _requests;
    // The stale engines, by id. Reading a folder again takes its engine
    // off, whatever replaces it.
    std::set<std::string> _stale;
    // The pass over the stale engines, due once a session ends.
    EventLoop::Handle _pendingPass;
};

} // namespace MacishType::Windows
