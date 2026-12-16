#include "EngineWatcher.h"

#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <string_view>
#include <system_error>
#include <vector>

#include "Log.h"
#include "OneShotTimer.h"

namespace MacishType::Fcitx5 {

namespace {

constexpr uint64_t kDebounceMicroseconds = 300 * 1000;
constexpr uint32_t kWatchMask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM |
                                IN_CREATE | IN_DELETE | IN_DONT_FOLLOW;
// A chmod raises only IN_ATTRIB, and it can make an engine file readable.
// IN_ONLYDIR (with IN_DONT_FOLLOW) refuses a directory that was replaced by a
// symlink before its event got handled.
constexpr uint32_t kEngineWatchMask = kWatchMask | IN_ATTRIB | IN_ONLYDIR;
// A file being copied raises nothing else between its creation and its
// close, which can outlast the debounce.
constexpr uint32_t kIncomingWatchMask = kEngineWatchMask | IN_MODIFY;

// Engine-private persistence; its traffic feeds storage events, not reloads.
constexpr std::string_view kStorageName = "_storage";

// Dot folders such as `.git` would exhaust the inotify budget.
bool isUnwatchedDirectoryName(const std::string &name) {
    return name.empty() || name[0] == '.';
}

// Engine files keep any name, since reloads are scoped to the files the
// engine loaded. Folder and storage-key names never start with a dot or end
// with a tilde, so those are editor droppings.
bool isIgnoredName(bool engineFile, const std::string &name) {
    if (engineFile) {
        return name.empty();
    }
    return name.empty() || name[0] == '.' || name.back() == '~';
}

} // namespace

EngineWatcher::EngineWatcher(fcitx::EventLoop *eventLoop, Callback callback,
                             Callback storageCallback, Callback rootCallback)
    : eventLoop_(eventLoop), callback_(std::move(callback)),
      storageCallback_(std::move(storageCallback)),
      rootCallback_(std::move(rootCallback)) {
    inotifyFd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotifyFd_ < 0) {
        MACISHTYPE_NOTICE() << "inotify unavailable; hot reload disabled";
        return;
    }
    ioSource_ = eventLoop_->addIOEvent(
        inotifyFd_, fcitx::IOEventFlag::In,
        [this](fcitx::EventSourceIO *, int, fcitx::IOEventFlags) {
            handleEvents();
            return true;
        });
}

EngineWatcher::~EngineWatcher() {
    ioSource_.reset();
    if (inotifyFd_ >= 0) {
        close(inotifyFd_);
    }
}

void EngineWatcher::watchEngine(const std::string &engineId,
                                const std::filesystem::path &root,
                                bool incoming) {
    if (inotifyFd_ < 0) {
        return;
    }
    std::error_code errorCode;
    auto canonicalRoot = std::filesystem::canonical(root, errorCode);
    if (errorCode) {
        return;
    }
    engineRoots_.insert(canonicalRoot);
    engineEntries_[engineId] =
        std::filesystem::canonical(root.parent_path(), errorCode) /
        root.filename();
    const auto earlier = takeEngineWatches(engineId);
    watchDirectoryTree(engineId, canonicalRoot, incoming);
    // A watch follows its directory: one the walk did not take up again is
    // on a folder moved away, and would report under the paths of the one
    // now in its place.
    for (int descriptor : earlier) {
        releaseWatch(descriptor);
    }
    unwatchFolder(engineId);
    if (incoming) {
        // The storage went with the folder moved away: what happens to it
        // there would read as the engine's data changing.
        unwatchStorage(engineId);
        pending_.erase(PendingKey{WatchKind::Storage, engineId});
        scheduleCallback(engineId, canonicalRoot, WatchKind::Engine);
    }
}

void EngineWatcher::unwatchEngine(const std::string &engineId) {
    for (int descriptor : takeEngineWatches(engineId)) {
        releaseWatch(descriptor);
    }
}

std::vector<int>
EngineWatcher::takeEngineWatches(const std::string &engineId) {
    std::vector<int> descriptors;
    std::erase_if(watches_, [&](const auto &entry) {
        const auto &[descriptor, watch] = entry;
        if (watch.kind != WatchKind::Engine || watch.engineId != engineId) {
            return false;
        }
        descriptors.push_back(descriptor);
        return true;
    });
    pending_.erase(PendingKey{WatchKind::Engine, engineId});
    return descriptors;
}

bool EngineWatcher::watchFolder(const std::string &name,
                                const std::filesystem::path &folder) {
    if (inotifyFd_ < 0) {
        return false;
    }
    std::error_code errorCode;
    auto canonicalFolder = std::filesystem::canonical(folder, errorCode);
    if (errorCode) {
        return false;
    }
    int descriptor = inotify_add_watch(inotifyFd_, canonicalFolder.c_str(),
                                       kIncomingWatchMask);
    if (descriptor < 0) {
        return false;
    }
    auto watched = folderWatches_.find(name);
    if (watched != folderWatches_.end() && watched->second == descriptor) {
        return false;
    }
    unwatchFolder(name);
    folderWatches_[name] = descriptor;
    scheduleCallback(name, folder, WatchKind::Root);
    return true;
}

void EngineWatcher::unwatchFolder(const std::string &name) {
    auto found = folderWatches_.find(name);
    if (found == folderWatches_.end()) {
        return;
    }
    int descriptor = found->second;
    folderWatches_.erase(found);
    releaseWatch(descriptor);
}

void EngineWatcher::releaseWatch(int descriptor) {
    if (watches_.count(descriptor) == 0 &&
        std::none_of(folderWatches_.begin(), folderWatches_.end(),
                     [descriptor](const auto &folder) {
                         return folder.second == descriptor;
                     })) {
        inotify_rm_watch(inotifyFd_, descriptor);
    }
}

bool EngineWatcher::isEngineStorage(const std::filesystem::path &directory,
                                    const std::string &name) const {
    return name == kStorageName && engineRoots_.count(directory) != 0;
}

void EngineWatcher::watchStorage(const std::string &engineId,
                                 const std::filesystem::path &directory) {
    if (inotifyFd_ < 0) {
        return;
    }
    // A storage root can move across layers at runtime (folder recovery
    // may resolve a different layer); drop any previous watch first so a
    // stale one does not keep feeding events from the old directory.
    unwatchStorage(engineId);
    int descriptor =
        inotify_add_watch(inotifyFd_, directory.c_str(), kWatchMask);
    if (descriptor < 0) {
        MACISHTYPE_NOTICE() << "Cannot watch storage directory " << directory;
        return;
    }
    watches_[descriptor] = {engineId, directory, WatchKind::Storage};
    storageWatchDescriptors_[engineId] = descriptor;
    MACISHTYPE_INFO() << "Watching the storage of " << engineId;
}

void EngineWatcher::watchEnginesRoot(const std::filesystem::path &directory) {
    if (inotifyFd_ < 0) {
        return;
    }
    // Resolve symlinked layers: kWatchMask carries IN_DONT_FOLLOW, and a
    // watch on the symlink inode would never see folder churn.
    std::error_code errorCode;
    auto canonicalDirectory = std::filesystem::canonical(directory, errorCode);
    if (errorCode) {
        return;
    }
    int descriptor = inotify_add_watch(inotifyFd_, canonicalDirectory.c_str(),
                                       kWatchMask);
    if (descriptor < 0) {
        MACISHTYPE_NOTICE() << "Cannot watch engines directory "
                            << canonicalDirectory;
        return;
    }
    watches_[descriptor] = {std::string(), canonicalDirectory,
                            WatchKind::Root};
}

void EngineWatcher::unwatchStorage(const std::string &engineId) {
    auto found = storageWatchDescriptors_.find(engineId);
    if (found == storageWatchDescriptors_.end()) {
        return;
    }
    int descriptor = found->second;
    watches_.erase(descriptor);
    storageWatchDescriptors_.erase(found);
    releaseWatch(descriptor);
    MACISHTYPE_INFO() << "Stopped watching the storage of " << engineId;
}

void EngineWatcher::watchDirectoryTree(const std::string &engineId,
                                       const std::filesystem::path &directory,
                                       bool incoming, bool skipWatched) {
    const uint32_t mask = incoming ? kIncomingWatchMask : kEngineWatchMask;
    int descriptor = inotify_add_watch(inotifyFd_, directory.c_str(), mask);
    if (descriptor < 0) {
        return;
    }
    // inotify reuses the descriptor when the directory is already watched.
    watches_[descriptor] = {engineId, directory, WatchKind::Engine, incoming};

    std::error_code errorCode;
    std::filesystem::directory_iterator entry(directory, errorCode);
    for (; !errorCode && entry != std::filesystem::directory_iterator();
         entry.increment(errorCode)) {
        // Never follow a symlink: a bundled directory symlink could escape the
        // engine folder (exhausting the inotify budget) or point back inside
        // it and recurse forever. Only real subdirectories are watched.
        std::error_code fileError;
        if (entry->is_symlink(fileError)) {
            continue;
        }
        auto name = entry->path().filename().string();
        if (!entry->is_directory(fileError) || isUnwatchedDirectoryName(name) ||
            isEngineStorage(directory, name)) {
            continue;
        }
        if (skipWatched) {
            int existing =
                inotify_add_watch(inotifyFd_, entry->path().c_str(), mask);
            if (existing >= 0 && watches_.count(existing) != 0) {
                continue;
            }
        }
        watchDirectoryTree(engineId, entry->path(), incoming, skipWatched);
    }
}

void EngineWatcher::unwatchDirectoryTree(
    const std::filesystem::path &directory) {
    for (auto it = watches_.begin(); it != watches_.end();) {
        const auto &watched = it->second.directory;
        auto [prefixEnd, watchedEnd] =
            std::mismatch(directory.begin(), directory.end(),
                          watched.begin(), watched.end());
        if (it->second.kind == WatchKind::Engine &&
            prefixEnd == directory.end()) {
            int descriptor = it->first;
            it = watches_.erase(it);
            releaseWatch(descriptor);
        } else {
            ++it;
        }
    }
}

void EngineWatcher::handleEvents() {
    if (inotifyFd_ < 0) {
        return;
    }
    alignas(inotify_event) char buffer[4096];
    for (;;) {
        ssize_t length = read(inotifyFd_, buffer, sizeof(buffer));
        if (length <= 0) {
            return;
        }
        ssize_t offset = 0;
        while (offset < length) {
            const auto *event =
                reinterpret_cast<const inotify_event *>(buffer + offset);
            offset += sizeof(inotify_event) + event->len;

            // The kernel auto-removes a watch when its directory is deleted,
            // emitting IN_IGNORED (empty name). Reclaim the bookkeeping so a
            // descriptor freed by a folder deletion cannot later be matched
            // to a reused wd (inotify allocates them cyclically). This must
            // precede the name filters, which would otherwise drop it.
            if (event->mask & IN_IGNORED) {
                for (auto it = storageWatchDescriptors_.begin();
                     it != storageWatchDescriptors_.end();) {
                    it = it->second == event->wd
                             ? storageWatchDescriptors_.erase(it)
                             : std::next(it);
                }
                std::erase_if(folderWatches_, [event](const auto &folder) {
                    return folder.second == event->wd;
                });
                watches_.erase(event->wd);
                continue;
            }
            std::string name = event->len > 0 ? event->name : "";
            // Hidden names count: rsync writes each file under one first.
            if (!isIgnoredName(true, name)) {
                for (const auto &[folder, descriptor] : folderWatches_) {
                    if (descriptor == event->wd) {
                        scheduleCallback(folder, name, WatchKind::Root);
                    }
                }
            }
            auto watch = watches_.find(event->wd);
            if (watch == watches_.end()) {
                continue;
            }
            const auto &[engineId, directory, kind, incoming] = watch->second;
            // A folder watch on the same directory may have asked for it.
            if ((event->mask & IN_MODIFY) && !incoming) {
                continue;
            }
            if (isIgnoredName(kind == WatchKind::Engine, name) ||
                isEngineStorage(directory, name)) {
                continue;
            }
            if (kind == WatchKind::Root) {
                // Folder-level churn only. No IN_ISDIR gate: symlinked
                // engine folders (the dev workflow) raise these events
                // without it; the receiver reconciles against disk state,
                // so stray file names are harmless no-ops there.
                if ((event->mask & (IN_CREATE | IN_MOVED_TO | IN_DELETE |
                                    IN_MOVED_FROM)) == 0) {
                    continue;
                }
                // The reconcile this schedules reads the engine's folder
                // anew, which settles what is pending from inside it, or from
                // inside one moved away from this name. A folder of the name
                // in another engines root settles nothing.
                if (auto entry = engineEntries_.find(name);
                    entry != engineEntries_.end() &&
                    entry->second == directory / name) {
                    pending_.erase(PendingKey{WatchKind::Engine, name});
                }
                scheduleCallback(name, directory / name, kind);
                continue;
            }
            if (kind == WatchKind::Engine && (event->mask & IN_ISDIR) &&
                !isUnwatchedDirectoryName(name)) {
                if (event->mask & (IN_CREATE | IN_MOVED_TO)) {
                    watchDirectoryTree(engineId, directory / name, incoming);
                } else if (event->mask & IN_MOVED_FROM) {
                    // A watch follows its directory, which would keep
                    // reporting from outside the engine folder.
                    unwatchDirectoryTree(directory / name);
                } else if (event->mask & IN_ATTRIB) {
                    // A chmod may open up a directory, or subdirectories of
                    // one, that the walk could not enter before.
                    watchDirectoryTree(engineId, directory / name, incoming,
                                       true);
                }
            }
            scheduleCallback(engineId, directory / name, kind);
        }
    }
}

void EngineWatcher::dropRootChanges(const std::string &name) {
    pending_.erase(PendingKey{WatchKind::Root, name});
}

void EngineWatcher::scheduleCallback(const std::string &engineId,
                                     const std::filesystem::path &changedPath,
                                     WatchKind kind) {
    // Editors burst several events per save; (re)arming a one-shot timer
    // coalesces them into one callback carrying every touched path.
    PendingKey key{kind, engineId};
    auto &changes = pending_[key];
    changes.paths.insert(changedPath.string());
    changes.sequence = nextSequence_++;
    changes.timer = scheduleOneShot(*eventLoop_, kDebounceMicroseconds,
                                    [this, key] { deliverDue(key); });
}

void EngineWatcher::deliverDue(const PendingKey &fired) {
    // A timer may fire a hair before its deadline, and its batch has no
    // other timer to wait for.
    uint64_t cutoff = fcitx::now(CLOCK_MONOTONIC);
    if (auto found = pending_.find(fired); found != pending_.end()) {
        cutoff = std::max(cutoff, found->second.timer->time());
    }
    std::vector<std::pair<uint64_t, PendingKey>> due;
    for (const auto &[key, changes] : pending_) {
        if (changes.timer->time() <= cutoff) {
            due.emplace_back(changes.sequence, key);
        }
    }
    std::sort(due.begin(), due.end());
    for (const auto &[sequence, key] : due) {
        // A callback before this one may have dropped the batch, or started
        // another under its key, which waits out a debounce of its own.
        auto found = pending_.find(key);
        if (found == pending_.end() || found->second.sequence != sequence) {
            continue;
        }
        // Out of the map before the callback, which may watch or unwatch.
        auto paths = std::move(found->second.paths);
        pending_.erase(found);
        const auto &[kind, engineId] = key;
        (kind == WatchKind::Storage ? storageCallback_
         : kind == WatchKind::Root  ? rootCallback_
                                    : callback_)(engineId, paths);
    }
}

} // namespace MacishType::Fcitx5
