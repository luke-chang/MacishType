#pragma once

#include "EngineFolderChange.h"

namespace MacishType::Windows {

// What a change to an engine folder calls for. The three ways of ignoring it
// are told apart for the log.
enum class ReloadVerdict {
    Ignore,
    IgnoreUntried,
    IgnoreUnread,
    // The engine goes stale, and reloads once nothing holds it back.
    Defer,
    Reload,
};

// What DecideFolderChange weighs. The engine fields matter only when an
// engine has the folder.
struct FolderChangeFacts {
    EngineFolderChange change = EngineFolderChange::Files;
    bool automatic = true;
    // Whether an engine has the folder.
    bool known = false;
    // For a folder no engine has: whether its manifest is among the
    // changed paths.
    bool manifestChanged = false;
    // Whether the engine was ever loaded, successfully or not.
    bool tried = false;
    bool folderPresent = true;
    // Whether a changed path is one the engine reads
    // (JavaScriptEngine::ReloadTrigger), a fetch that failed resolves now
    // (EngineReloads::FetchRecovered), or anything may have changed.
    bool readChanged = false;
    // Whether the engine's module is loaded (JavaScriptEngine::HasRuntime).
    bool hasRuntime = false;
    // Whether a session is typing on the engine.
    bool inUse = false;
};

// A folder that came, went, or was renamed is read again at once. One no
// engine has is read when its manifest changed or anything may have, its
// manifest alone deciding whether it is taken in. A change in an engine's
// folder reloads the engine when it touches what the engine reads; a loaded
// engine goes stale instead while a session types on it, or while automatic
// reloads are off. With them off, an engine never tried is left alone, as
// it reads its manifest again when it loads, unless its folder is gone: all
// a link's watch reports when its target goes is that anything may have
// changed.
ReloadVerdict DecideFolderChange(const FolderChangeFacts &facts);

// Whether an engine's reload waits, the engine stale meanwhile: for the
// session typing on it to end, or, with automatic reloads off, for a
// request. Only an engine whose module loaded has a runtime to keep.
bool ReloadWaits(bool hasRuntime, bool inUse, bool automatic);

} // namespace MacishType::Windows
