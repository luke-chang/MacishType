#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../Common/StringConvert.h"
#include "EngineFolderChange.h"
#include "EventLoop.h"
#include "JavaScriptEngine/EngineId.h"
#include "LoopWait.h"

namespace MacishType::Windows {

// Watches the user's engine directory: one recursive watch over it, and one
// more for each link to a folder in it, whose target the first does not see
// into. A changed path is the watched folder's canonical form joined with
// the name reported, in UTF-8, as jshost records the files an engine
// loaded. Dot folders are left out, and an engine's own _storage goes to
// the storage listener instead. It also watches the storage of each
// built-in engine it is told has storage listeners (WatchBuiltInStorage),
// whose changes go to the storage listener alone. Loop thread only.
class EngineWatcher {
public:
    // `folder` is an engine folder name, as the file system spells it.
    using FolderListener = std::function<void(
        const std::wstring &folder, EngineFolderChange change,
        const std::set<std::string> &paths)>;
    using StorageListener =
        std::function<void(EngineLayer layer, const std::wstring &folder,
                           const std::set<std::string> &paths)>;

    // Each listener runs once a burst of changes settles. `rescan` hears
    // that the directory's own watch lost track of what changed, so any
    // folder may have come, gone, or changed.
    EngineWatcher(EventLoop *loop, FolderListener folderChanged,
                  StorageListener storageChanged, std::function<void()> rescan);
    ~EngineWatcher();
    EngineWatcher(const EngineWatcher &) = delete;
    EngineWatcher &operator=(const EngineWatcher &) = delete;

    // Creates the directory when missing, so there is something to watch.
    bool Start();

    // Watches `root`, the storage of the built-in engine in folder
    // `folder`, creating it when missing; stops watching it when `root` is
    // empty. A watch that cannot open, or is lost, is tried again until it
    // opens.
    void WatchBuiltInStorage(const std::wstring &folder,
                             const std::filesystem::path &root);

private:
    enum class WatchKind {
        // The user's engine directory, recursively.
        Directory,
        // Where a link in it leads, recursively.
        Link,
        // A built-in engine's storage, whose key files sit right in it.
        Storage,
    };
    struct Watch;
    struct Pending {
        EngineFolderChange change = EngineFolderChange::Files;
        std::set<std::string> paths;
        EventLoop::Handle settle;
    };
    struct PendingStorage {
        std::set<std::string> paths;
        EventLoop::Handle settle;
    };
    struct StorageWatch {
        std::filesystem::path root;
        // Null while it waits to be opened again.
        std::unique_ptr<Watch> watch;
        EventLoop::Handle retry;
    };
    // Orders by layer, then by folder name matched as the file system
    // matches names.
    using StorageKey = std::pair<EngineLayer, std::wstring>;
    struct StorageKeyLess {
        bool operator()(const StorageKey &left, const StorageKey &right) const {
            if (left.first != right.first) {
                return left.first < right.first;
            }
            return LessIgnoringCase()(left.second, right.second);
        }
    };

    // A watch on `path`, whose changes belong to engine folder `folder`
    // (empty for the directory's own watch); null, with `error` saying
    // why, when it cannot start.
    std::unique_ptr<Watch> Open(const std::filesystem::path &path,
                                WatchKind kind, std::wstring folder,
                                DWORD *error);
    bool StartRoot(DWORD *error);
    // Opens `entry`, the watch on the storage of built-in engine folder
    // `folder`; false, with `error` saying why, when it cannot.
    bool OpenStorage(const std::wstring &folder, StorageWatch &entry,
                     DWORD *error);
    void OnSignaled(Watch &watch);
    // A watch that ended with `error`; retires it.
    void Lost(Watch &watch, DWORD error);
    // Stops `watch` at once but destroys it on a later turn: its own
    // callback may be the one running.
    void Retire(std::unique_ptr<Watch> watch);
    void RetryRoot();
    void RetryStorage(const std::wstring &folder);
    void RetryStorageLater(const std::wstring &folder, StorageWatch &entry);
    // Hands every key file in what storage watch `watch` watches to the
    // storage listener, for changes it may have missed: an overflow, or a
    // while without the watch. jshost passes over its own writes; a key
    // removed meanwhile goes unheard.
    void RedeliverStorage(const Watch &watch);
    // Opens a watch for every link in the directory, and closes the ones
    // whose link went.
    void SyncLinks();
    void WatchLink(const std::wstring &folder);
    void CloseLink(const std::wstring &folder);
    // Watches where `folder` leads when it is a link, and stops when it is
    // not, or leads somewhere new.
    void SyncLink(const std::wstring &folder);
    // `name` is reported by the directory's own watch, under `prefix`.
    void RouteRootEntry(const std::filesystem::path &prefix, DWORD action,
                        const std::wstring &name);
    // `parts` are the components of `path` below engine folder `folder`.
    void RouteInFolder(const std::wstring &folder,
                       const std::vector<std::wstring> &parts, DWORD action,
                       const std::filesystem::path &path);
    // Whether canonical `directory` is a user engine's folder, whichever
    // watch reaches it: where a link leads or once led, or a folder right
    // in the directory.
    bool IsEngineRoot(const std::filesystem::path &directory) const;
    void Schedule(const std::wstring &folder, EngineFolderChange change,
                  const std::string &path = {});
    void ScheduleStorage(EngineLayer layer, const std::wstring &folder,
                         const std::string &path);
    void ScheduleRescan();

    EventLoop *_loop;
    FolderListener _folderChanged;
    StorageListener _storageChanged;
    std::function<void()> _rescan;
    std::filesystem::path _directory;
    std::unique_ptr<Watch> _root;
    // By folder name, matched as the file system matches names.
    std::map<std::wstring, std::unique_ptr<Watch>, LessIgnoringCase> _links;
    // By built-in engine folder name, matched the same way.
    std::map<std::wstring, StorageWatch, LessIgnoringCase> _storageWatches;
    // Where every link watched has led, earlier targets too: an engine keeps
    // its storage there until it reloads, and a lost watch is not reopened
    // at once.
    std::set<std::wstring, LessIgnoringCase> _linkTargets;
    std::vector<std::unique_ptr<Watch>> _retired;
    std::map<std::wstring, Pending, LessIgnoringCase> _pending;
    std::map<StorageKey, PendingStorage, StorageKeyLess> _pendingStorage;
    EventLoop::Handle _reap;
    EventLoop::Handle _rescanSettle;
    EventLoop::Handle _retry;
};

} // namespace MacishType::Windows
