#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <fcitx-utils/event.h>

namespace MacishType::Fcitx5 {

// inotify watcher over engine folders. File changes fire the callback once
// per engine after a short debounce, carrying the affected canonical paths
// so the reload policy can scope its reaction; the engine folder's own
// `_storage/` and dot folders are ignored. Watches the resolved folder, so
// symlinked engine folders (the dev workflow) see edits at the link target.
class EngineWatcher {
public:
    using Callback = std::function<void(
        const std::string &engineId, const std::set<std::string> &changed)>;

    // `callback` serves reload decisions; `storageCallback` receives
    // changes inside a storage directory armed via watchStorage;
    // `rootCallback` receives folder-level churn inside an engines root
    // armed via watchEnginesRoot (first argument is the folder name).
    EngineWatcher(fcitx::EventLoop *eventLoop, Callback callback,
                  Callback storageCallback, Callback rootCallback);
    ~EngineWatcher();
    EngineWatcher(const EngineWatcher &) = delete;
    EngineWatcher &operator=(const EngineWatcher &) = delete;

    // Idempotent; re-watching an engine refreshes its directory set, and
    // leaves the directories its folder no longer leads to. With `incoming`,
    // for a folder still being copied in, writes count as changes until the
    // next watchEngine without it, and one change is reported once the
    // folder is quiet, whether or not anything more lands. The storage watch
    // ends, until the engine loaded next asks for one.
    void watchEngine(const std::string &engineId,
                     const std::filesystem::path &root, bool incoming = false);
    void unwatchEngine(const std::string &engineId);

    // Watches an engines parent directory (one XDG layer) for folders
    // appearing and vanishing. Flat, non-recursive; the directory must
    // exist. Receivers reconcile against disk state, so events are not
    // typed and symlinked folders (no IN_ISDIR) count too.
    void watchEnginesRoot(const std::filesystem::path &directory);

    // Watches folder `name` of an engines root, which holds no engine yet,
    // at its top level only: its manifest.json or its one table, which
    // decide whether it holds one, lie there. Its changes reach the root
    // callback as `name`'s, like its churn in the engines root; writes count
    // too, so a copy is not taken for finished halfway through a file.
    // True when the watch is new: it then reports one change once the folder
    // is quiet, for what landed before it. Idempotent; ends when watchEngine
    // is given the name.
    bool watchFolder(const std::string &name,
                     const std::filesystem::path &folder);
    // A watch follows its directory, so a folder moved away would go on
    // reporting under its old name.
    void unwatchFolder(const std::string &name);

    // Storage watches are armed on demand (the engine has `storage`
    // listeners) and flat — key files only, no subdirectories. The
    // directory must exist (JsEngineHost::ensureStorageRoot).
    void watchStorage(const std::string &engineId,
                      const std::filesystem::path &directory);
    void unwatchStorage(const std::string &engineId);

    // Schedules the changes inotify has queued, without waiting for the loop
    // to wake for them.
    void handleEvents();

    // Discards the folder-level changes pending for `name`.
    void dropRootChanges(const std::string &name);

private:
    // Which stream a watch feeds: engine trees debounce into the reload
    // callback, storage dirs into the storage callback, and engines roots
    // (keyed by folder name, empty engineId) into the root callback.
    enum class WatchKind { Engine, Storage, Root };

    struct Watch {
        std::string engineId;
        std::filesystem::path directory;
        WatchKind kind = WatchKind::Engine;
        bool incoming = false;
    };

    // Changes waiting out their debounce timer, and where the last of them
    // stands among all the changes scheduled. Keyed by kind and engine id,
    // so the streams stay separate.
    using PendingKey = std::pair<WatchKind, std::string>;
    struct PendingChanges {
        std::set<std::string> paths;
        uint64_t sequence = 0;
        std::unique_ptr<fcitx::EventSourceTime> timer;
    };

    // Takes the engine's watches out of watches_ and returns them, for the
    // caller to release those it does not record again. Its pending changes
    // go: they came before whoever re-watches it read the folder, and may
    // be of a directory moved away.
    std::vector<int> takeEngineWatches(const std::string &engineId);
    // With skipWatched, subdirectories that already have a watch are not
    // walked again.
    void watchDirectoryTree(const std::string &engineId,
                            const std::filesystem::path &directory,
                            bool incoming, bool skipWatched = false);
    void unwatchDirectoryTree(const std::filesystem::path &directory);
    // Removes an inotify watch neither watches_ nor folderWatches_ records
    // any more.
    void releaseWatch(int descriptor);
    // Whether `name` inside `directory` is an engine folder's own storage,
    // whichever engine's walk reaches it.
    bool isEngineStorage(const std::filesystem::path &directory,
                         const std::string &name) const;
    void scheduleCallback(const std::string &engineId,
                          const std::filesystem::path &changedPath,
                          WatchKind kind);
    // Delivers the batch whose timer woke the loop, and every other batch
    // whose debounce has run out, in the order their last changes came:
    // timers due in the same wakeup run in no set order, and a folder's
    // removal must not reach the addon ahead of the storage changes that
    // came before it.
    void deliverDue(const PendingKey &fired);

    fcitx::EventLoop *eventLoop_;
    Callback callback_;
    Callback storageCallback_;
    Callback rootCallback_;
    int inotifyFd_ = -1;
    std::unique_ptr<fcitx::EventSourceIO> ioSource_;
    std::map<int, Watch> watches_;
    // Every canonical engine folder watchEngine has resolved, earlier ones
    // too.
    std::set<std::filesystem::path> engineRoots_;
    // Where each engine's folder, or the link to it, sits in its engines
    // root, spelled as the watch on that root spells it.
    std::map<std::string, std::filesystem::path> engineEntries_;
    std::map<std::string, int> storageWatchDescriptors_;
    // By folder name. Apart from watches_, since inotify has one watch per
    // directory and several names can lead to one, a listed engine's
    // included.
    std::map<std::string, int> folderWatches_;
    std::map<PendingKey, PendingChanges> pending_;
    uint64_t nextSequence_ = 0;
};

} // namespace MacishType::Fcitx5
