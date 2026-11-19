#include "EngineWatcher.h"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "JavaScriptEngine/EngineDiscovery.h"

namespace MacishType::Windows {

namespace {

constexpr DWORD c_NotifyFilter =
    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
    FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
// The most a watch on a network share takes.
constexpr DWORD c_BufferBytes = 64 * 1024;
constexpr auto c_SettleDelay = std::chrono::milliseconds(300);
constexpr auto c_RetryDelay = std::chrono::seconds(5);

std::vector<std::wstring> PathParts(const std::wstring &name) {
    std::vector<std::wstring> parts;
    for (const std::filesystem::path &part : std::filesystem::path(name)) {
        parts.push_back(part.wstring());
    }
    return parts;
}

// Whether `path` has all of `wanted` among its attributes.
bool HasAttributes(const std::filesystem::path &path, DWORD wanted) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & wanted) == wanted;
}

bool IsFolder(const std::filesystem::path &path) {
    return HasAttributes(path, FILE_ATTRIBUTE_DIRECTORY);
}

bool IsLinkToFolder(const std::filesystem::path &path) {
    return HasAttributes(path,
                         FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT);
}

// `name`, reported under `prefix`, with 8.3 short names spelled out where
// the file is still there to ask.
std::wstring LongName(const std::filesystem::path &prefix,
                      const std::wstring &name) {
    if (name.find(L'~') == std::wstring::npos) {
        return name;
    }
    std::wstring full = (prefix / name).wstring();
    DWORD size = GetLongPathNameW(full.c_str(), nullptr, 0);
    if (size == 0) {
        return name;
    }
    std::wstring expanded(size, L'\0');
    DWORD length = GetLongPathNameW(full.c_str(), expanded.data(), size);
    if (length == 0 || length >= size) {
        return name;
    }
    expanded.resize(length);
    std::wstring base = prefix.wstring();
    if (expanded.size() <= base.size() + 1 ||
        !SameIgnoringCase(std::wstring_view(expanded).substr(0, base.size()),
                          base)) {
        return name;
    }
    return expanded.substr(base.size() + 1);
}

} // namespace

struct EngineWatcher::Watch {
    Watch(EngineWatcher *owner, EventLoop *loop, WatchKind watchKind,
          std::wstring folderName)
        : kind(watchKind), folder(std::move(folderName)),
          signal(loop, [owner, this] { owner->OnSignaled(*this); }) {}
    // The request still out has to complete before its buffer goes, and
    // the signal must stop first: a wait taking the completion would leave
    // GetOverlappedResult waiting for one that never comes.
    ~Watch() {
        signal.Stop();
        if (pending) {
            CancelIoEx(directory, &overlapped);
            DWORD bytes = 0;
            GetOverlappedResult(directory, &overlapped, &bytes, TRUE);
        }
        if (directory != INVALID_HANDLE_VALUE) {
            CloseHandle(directory);
        }
    }
    Watch(const Watch &) = delete;
    Watch &operator=(const Watch &) = delete;

    // Only on the loop thread: a request ends with the thread that made it.
    bool Issue() {
        HANDLE event = overlapped.hEvent;
        overlapped = OVERLAPPED{};
        overlapped.hEvent = event;
        pending =
            ReadDirectoryChangesW(directory, buffer.data(), c_BufferBytes,
                                  kind != WatchKind::Storage, c_NotifyFilter,
                                  nullptr, &overlapped, nullptr) != FALSE;
        return pending;
    }

    WatchKind kind;
    // The engine folder the changes belong to; empty for the directory's
    // own watch, whose names start with the folder.
    std::wstring folder;
    std::filesystem::path prefix;
    HANDLE directory = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped{};
    bool pending = false;
    // DWORD-aligned, as the notifications require.
    std::vector<DWORD> buffer =
        std::vector<DWORD>(c_BufferBytes / sizeof(DWORD));
    LoopWait signal;
};

EngineWatcher::EngineWatcher(EventLoop *loop, FolderListener folderChanged,
                             StorageListener storageChanged,
                             std::function<void()> rescan)
    : _loop(loop), _folderChanged(std::move(folderChanged)),
      _storageChanged(std::move(storageChanged)), _rescan(std::move(rescan)) {}

EngineWatcher::~EngineWatcher() = default;

bool EngineWatcher::Start() {
    _directory = EnginesDirectory(EngineLayer::User);
    if (_directory.empty()) {
        MACISHTYPE_ERROR() << "cannot watch the engine folders: no local "
                              "app data folder";
        return false;
    }
    DWORD error = 0;
    if (!StartRoot(&error)) {
        MACISHTYPE_ERROR() << "cannot watch the engine folders, error "
                           << error;
        return false;
    }
    return true;
}

void EngineWatcher::WatchBuiltInStorage(const std::wstring &folder,
                                        const std::filesystem::path &root) {
    if (root.empty()) {
        auto found = _storageWatches.find(folder);
        if (found != _storageWatches.end()) {
            if (found->second.watch) {
                Retire(std::move(found->second.watch));
            }
            _storageWatches.erase(found);
        }
        return;
    }
    StorageWatch &entry = _storageWatches[folder];
    entry.root = root;
    DWORD error = 0;
    if (!OpenStorage(folder, entry, &error)) {
        MACISHTYPE_ERROR() << "cannot watch the storage of built-in engine "
                           << Narrow(folder) << ", error " << error
                           << "; retrying";
        RetryStorageLater(folder, entry);
    }
}

std::unique_ptr<EngineWatcher::Watch>
EngineWatcher::Open(const std::filesystem::path &path, WatchKind kind,
                    std::wstring folder, DWORD *error) {
    auto watch = std::make_unique<Watch>(this, _loop, kind, std::move(folder));
    // jshost names the key files from the storage root as it was given.
    if (kind == WatchKind::Storage) {
        watch->prefix = path;
    } else {
        std::error_code canonicalError;
        watch->prefix = std::filesystem::canonical(path, canonicalError);
        if (canonicalError) {
            *error = static_cast<DWORD>(canonicalError.value());
            return nullptr;
        }
    }
    watch->directory =
        CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (watch->directory == INVALID_HANDLE_VALUE || !watch->signal.Start()) {
        *error = GetLastError();
        return nullptr;
    }
    watch->overlapped.hEvent = watch->signal.Event();
    if (!watch->Issue()) {
        *error = GetLastError();
        return nullptr;
    }
    return watch;
}

bool EngineWatcher::StartRoot(DWORD *error) {
    std::error_code createError;
    std::filesystem::create_directories(_directory, createError);
    _root = Open(_directory, WatchKind::Directory, {}, error);
    if (!_root) {
        return false;
    }
    SyncLinks();
    return true;
}

bool EngineWatcher::OpenStorage(const std::wstring &folder, StorageWatch &entry,
                                DWORD *error) {
    std::error_code createError;
    std::filesystem::create_directories(entry.root, createError);
    entry.watch = Open(entry.root, WatchKind::Storage, folder, error);
    return entry.watch != nullptr;
}

void EngineWatcher::OnSignaled(Watch &watch) {
    DWORD bytes = 0;
    DWORD error = GetOverlappedResult(watch.directory, &watch.overlapped,
                                      &bytes, FALSE)
                      ? ERROR_SUCCESS
                      : GetLastError();
    if (error == ERROR_IO_INCOMPLETE) {
        return;
    }
    watch.pending = false;
    if (error != ERROR_SUCCESS && error != ERROR_NOTIFY_ENUM_DIR) {
        Lost(watch, error);
        return;
    }
    // More changed than the buffer held when it says so, or hands back
    // nothing.
    bool overflowed = error == ERROR_NOTIFY_ENUM_DIR || bytes == 0;
    // Copied out before the next request takes the buffer back.
    std::vector<std::pair<DWORD, std::wstring>> entries;
    const auto *base = reinterpret_cast<const BYTE *>(watch.buffer.data());
    for (DWORD offset = 0; !overflowed;) {
        const auto *info =
            reinterpret_cast<const FILE_NOTIFY_INFORMATION *>(base + offset);
        entries.emplace_back(
            info->Action,
            std::wstring(info->FileName,
                         info->FileNameLength / sizeof(WCHAR)));
        if (info->NextEntryOffset == 0) {
            break;
        }
        offset += info->NextEntryOffset;
    }
    bool reissued = watch.Issue();
    DWORD issueError = reissued ? ERROR_SUCCESS : GetLastError();
    // A watch that goes on the way is retired, not destroyed, so these
    // stay good to the end.
    const std::wstring &folder = watch.folder;
    const std::filesystem::path &prefix = watch.prefix;
    switch (watch.kind) {
    case WatchKind::Storage:
        if (overflowed) {
            RedeliverStorage(watch);
        }
        for (const auto &entry : entries) {
            std::wstring name = LongName(prefix, entry.second);
            ScheduleStorage(EngineLayer::BuiltIn, folder,
                            Narrow((prefix / name).wstring()));
        }
        break;
    case WatchKind::Directory:
        if (overflowed) {
            SyncLinks();
            ScheduleRescan();
        }
        for (const auto &[action, name] : entries) {
            RouteRootEntry(prefix, action, LongName(prefix, name));
        }
        break;
    case WatchKind::Link: {
        // A link whose target moved away reports nothing of it; this watch
        // then follows a folder the engine no longer has.
        std::error_code resolveError;
        std::filesystem::path resolved =
            std::filesystem::canonical(_directory / folder, resolveError);
        if (resolveError || resolved != prefix) {
            MACISHTYPE_INFO() << "engine folder " << Narrow(folder)
                              << " no longer leads to the folder watched";
            CloseLink(folder);
            Schedule(folder, EngineFolderChange::Everything);
            return;
        }
        if (overflowed) {
            Schedule(folder, EngineFolderChange::Everything);
        }
        for (const auto &[action, reported] : entries) {
            std::wstring name = LongName(prefix, reported);
            RouteInFolder(folder, PathParts(name), action, prefix / name);
        }
        break;
    }
    }
    if (!reissued) {
        Lost(watch, issueError);
    }
}

void EngineWatcher::Lost(Watch &watch, DWORD error) {
    if (watch.kind == WatchKind::Storage) {
        std::wstring folder = watch.folder;
        MACISHTYPE_ERROR() << "lost the watch on the storage of built-in "
                              "engine "
                           << Narrow(folder) << ", error " << error
                           << "; retrying";
        auto found = _storageWatches.find(folder);
        if (found != _storageWatches.end()) {
            Retire(std::move(found->second.watch));
            RetryStorageLater(folder, found->second);
        }
        return;
    }
    if (watch.kind == WatchKind::Directory) {
        MACISHTYPE_ERROR() << "lost the engine folder watch, error " << error
                           << "; retrying";
        // The links may have gone with the directory; the retry watches
        // the ones still there.
        for (auto &entry : _links) {
            Retire(std::move(entry.second));
        }
        _links.clear();
        Retire(std::move(_root));
        _retry = _loop->PostDelayed(c_RetryDelay, [this] { RetryRoot(); });
        return;
    }
    // The folder may well still be there (a share that dropped for a
    // moment): its engine counts as changed, not gone, so the reread that
    // finds out waits while a session uses it.
    MACISHTYPE_INFO() << "lost the watch on engine folder "
                      << Narrow(watch.folder) << ", error " << error;
    CloseLink(watch.folder);
    Schedule(watch.folder, EngineFolderChange::Everything);
}

void EngineWatcher::Retire(std::unique_ptr<Watch> watch) {
    watch->signal.Stop();
    _retired.push_back(std::move(watch));
    _reap = _loop->PostDeferred([this] { _retired.clear(); });
}

void EngineWatcher::RetryRoot() {
    DWORD error = 0;
    if (!StartRoot(&error)) {
        _retry = _loop->PostDelayed(c_RetryDelay, [this] { RetryRoot(); });
        return;
    }
    MACISHTYPE_NOTICE() << "engine folder watch restored";
    ScheduleRescan();
}

void EngineWatcher::RetryStorage(const std::wstring &folder) {
    auto found = _storageWatches.find(folder);
    if (found == _storageWatches.end()) {
        return;
    }
    DWORD error = 0;
    if (!OpenStorage(folder, found->second, &error)) {
        RetryStorageLater(folder, found->second);
        return;
    }
    MACISHTYPE_NOTICE() << "storage watch of built-in engine " << Narrow(folder)
                        << " restored";
    RedeliverStorage(*found->second.watch);
}

void EngineWatcher::RetryStorageLater(const std::wstring &folder,
                                      StorageWatch &entry) {
    entry.retry = _loop->PostDelayed(c_RetryDelay,
                                     [this, folder] { RetryStorage(folder); });
}

void EngineWatcher::RedeliverStorage(const Watch &watch) {
    std::error_code error;
    std::filesystem::directory_iterator file(watch.prefix, error);
    for (; !error && file != std::filesystem::directory_iterator();
         file.increment(error)) {
        ScheduleStorage(EngineLayer::BuiltIn, watch.folder,
                        Narrow(file->path().wstring()));
    }
}

void EngineWatcher::SyncLinks() {
    bool complete = false;
    std::set<std::wstring, LessIgnoringCase> links;
    for (const std::wstring &name :
         EngineFolderNames(EngineLayer::User, &complete)) {
        if (IsLinkToFolder(_directory / name)) {
            links.insert(name);
        }
    }
    // A link a failed listing leaves out may still be there.
    for (auto it = _links.begin(); complete && it != _links.end();) {
        if (links.count(it->first) == 0) {
            Retire(std::move(it->second));
            it = _links.erase(it);
        } else {
            ++it;
        }
    }
    for (const std::wstring &name : links) {
        WatchLink(name);
    }
}

void EngineWatcher::WatchLink(const std::wstring &folder) {
    if (_links.count(folder) != 0) {
        return;
    }
    DWORD error = 0;
    std::unique_ptr<Watch> watch =
        Open(_directory / folder, WatchKind::Link, folder, &error);
    if (!watch) {
        MACISHTYPE_INFO() << "cannot watch where engine folder "
                          << Narrow(folder) << " leads, error " << error;
        return;
    }
    _linkTargets.insert(watch->prefix.wstring());
    _links.emplace(folder, std::move(watch));
}

void EngineWatcher::SyncLink(const std::wstring &folder) {
    std::error_code error;
    std::filesystem::path target =
        std::filesystem::canonical(_directory / folder, error);
    bool link = !error && IsLinkToFolder(_directory / folder);
    auto found = _links.find(folder);
    if (found != _links.end() && link && found->second->prefix == target) {
        return;
    }
    CloseLink(folder);
    if (link) {
        WatchLink(folder);
    }
}

void EngineWatcher::CloseLink(const std::wstring &folder) {
    auto found = _links.find(folder);
    if (found != _links.end()) {
        Retire(std::move(found->second));
        _links.erase(found);
    }
}

void EngineWatcher::RouteRootEntry(const std::filesystem::path &prefix,
                                   DWORD action, const std::wstring &name) {
    std::vector<std::wstring> parts = PathParts(name);
    std::wstring folder = parts.front();
    if (!IsEngineFolderName(EngineLayer::User, folder)) {
        return;
    }
    if (parts.size() > 1) {
        parts.erase(parts.begin());
        RouteInFolder(folder, parts, action, prefix / name);
        return;
    }
    // A folder's own write time moves with what it holds, whose changes
    // arrive on their own. A link is watched once its change settles.
    if (action != FILE_ACTION_MODIFIED) {
        Schedule(folder, EngineFolderChange::Folder);
    }
}

void EngineWatcher::RouteInFolder(const std::wstring &folder,
                                  const std::vector<std::wstring> &parts,
                                  DWORD action,
                                  const std::filesystem::path &path) {
    // Paths go out in the UTF-8 form jshost gets from path::string() under
    // this process's code page, without its throw on a name no code page
    // can hold.
    if (SameIgnoringCase(parts.front(), c_StorageFolderName)) {
        // Key files sit right in it.
        if (parts.size() == 2) {
            ScheduleStorage(EngineLayer::User, folder, Narrow(path.wstring()));
        }
        return;
    }
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        if (parts[i].starts_with(L'.')) {
            return;
        }
    }
    // A link may put another engine's folder inside this one; that engine's
    // own _storage is its storage, not this engine's files.
    std::filesystem::path above = path.parent_path();
    for (size_t i = parts.size() - 1; i > 0; i--) {
        if (SameIgnoringCase(parts[i], c_StorageFolderName) &&
            IsEngineRoot(above)) {
            return;
        }
        above = above.parent_path();
    }
    // A folder's own write time moves with what it holds, whose changes
    // arrive on their own; a dot folder's would otherwise get through.
    if (action == FILE_ACTION_MODIFIED && IsFolder(path)) {
        return;
    }
    Schedule(folder, EngineFolderChange::Files, Narrow(path.wstring()));
}

bool EngineWatcher::IsEngineRoot(const std::filesystem::path &directory) const {
    if (_linkTargets.count(directory.wstring()) != 0) {
        return true;
    }
    return _root != nullptr &&
           SameIgnoringCase(directory.parent_path().wstring(),
                            _root->prefix.wstring()) &&
           IsEngineFolderName(EngineLayer::User,
                              directory.filename().wstring());
}

void EngineWatcher::Schedule(const std::wstring &folder,
                             EngineFolderChange change,
                             const std::string &path) {
    Pending &pending = _pending[folder];
    pending.change = std::max(pending.change, change);
    if (!path.empty()) {
        pending.paths.insert(path);
    }
    // The entry holds the handle, so the entry is there when this runs.
    pending.settle = _loop->PostDelayed(c_SettleDelay, [this, folder] {
        auto settled = _pending.extract(folder);
        // A link is made a folder first and a link after, so whether it is
        // one is only certain once the burst settles; a lost watch is
        // opened again here too.
        if (settled.mapped().change != EngineFolderChange::Files) {
            SyncLink(folder);
        }
        _folderChanged(folder, settled.mapped().change,
                       settled.mapped().paths);
    });
}

void EngineWatcher::ScheduleStorage(EngineLayer layer,
                                    const std::wstring &folder,
                                    const std::string &path) {
    StorageKey key(layer, folder);
    PendingStorage &pending = _pendingStorage[key];
    pending.paths.insert(path);
    pending.settle = _loop->PostDelayed(c_SettleDelay, [this, key] {
        auto settled = _pendingStorage.extract(key);
        _storageChanged(key.first, key.second, settled.mapped().paths);
    });
}

void EngineWatcher::ScheduleRescan() {
    _rescanSettle = _loop->PostDelayed(c_SettleDelay, [this] { _rescan(); });
}

} // namespace MacishType::Windows
