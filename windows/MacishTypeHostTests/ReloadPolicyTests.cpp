#include "../MacishTypeHost/ReloadPolicy.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

// A change to the folder of an engine that loaded and that no session
// types on, with automatic reloads on; each case adjusts it.
FolderChangeFacts LoadedEngine(EngineFolderChange change) {
    return {
        .change = change,
        .known = true,
        .tried = true,
        .readChanged = true,
        .hasRuntime = true,
    };
}

FolderChangeFacts UntriedEngine(EngineFolderChange change) {
    FolderChangeFacts facts = LoadedEngine(change);
    facts.tried = false;
    facts.hasRuntime = false;
    return facts;
}

// Tried, with nothing loaded: its load failed.
FolderChangeFacts FailedEngine(EngineFolderChange change) {
    FolderChangeFacts facts = LoadedEngine(change);
    facts.hasRuntime = false;
    return facts;
}

FolderChangeFacts UnknownFolder(EngineFolderChange change) {
    return {.change = change};
}

void TestUnknownFolders(Checks &checks) {
    checks.Expect(DecideFolderChange(UnknownFolder(EngineFolderChange::Files)) ==
                      ReloadVerdict::Ignore,
                  "a folder no engine has: a file other than its manifest");
    FolderChangeFacts manifest = UnknownFolder(EngineFolderChange::Files);
    manifest.manifestChanged = true;
    checks.Expect(DecideFolderChange(manifest) == ReloadVerdict::Reload,
                  "a folder no engine has: its manifest is read");
    checks.Expect(
        DecideFolderChange(UnknownFolder(EngineFolderChange::Everything)) ==
            ReloadVerdict::Reload,
        "a folder no engine has: anything may have changed");
    checks.Expect(DecideFolderChange(UnknownFolder(EngineFolderChange::Folder)) ==
                      ReloadVerdict::Reload,
                  "a folder that came is read at once");
    manifest.automatic = false;
    checks.Expect(DecideFolderChange(manifest) == ReloadVerdict::Reload,
                  "a folder no engine has is read with automatic reloads off");
}

void TestFolderItself(Checks &checks) {
    FolderChangeFacts busy = LoadedEngine(EngineFolderChange::Folder);
    busy.inUse = true;
    checks.Expect(DecideFolderChange(busy) == ReloadVerdict::Reload,
                  "a folder that went is read at once, in use or not");
    busy.automatic = false;
    checks.Expect(DecideFolderChange(busy) == ReloadVerdict::Reload,
                  "a folder that went is read with automatic reloads off");
    FolderChangeFacts untried = UntriedEngine(EngineFolderChange::Folder);
    untried.automatic = false;
    checks.Expect(DecideFolderChange(untried) == ReloadVerdict::Reload,
                  "an untried engine's folder that went is read when off");
}

void TestAutomaticOn(Checks &checks) {
    checks.Expect(
        DecideFolderChange(LoadedEngine(EngineFolderChange::Files)) ==
            ReloadVerdict::Reload,
        "a loaded engine nobody uses reloads at once");
    FolderChangeFacts busy = LoadedEngine(EngineFolderChange::Files);
    busy.inUse = true;
    checks.Expect(DecideFolderChange(busy) == ReloadVerdict::Defer,
                  "a loaded engine in use waits for its session");
    FolderChangeFacts unknown = LoadedEngine(EngineFolderChange::Everything);
    unknown.inUse = true;
    checks.Expect(DecideFolderChange(unknown) == ReloadVerdict::Defer,
                  "content unknown under a session waits like any change");
    FolderChangeFacts unread = LoadedEngine(EngineFolderChange::Files);
    unread.readChanged = false;
    checks.Expect(DecideFolderChange(unread) == ReloadVerdict::IgnoreUnread,
                  "a file the runtime never read is ignored");
    unread.inUse = true;
    checks.Expect(DecideFolderChange(unread) == ReloadVerdict::IgnoreUnread,
                  "a file the runtime never read is ignored in use too");
    checks.Expect(
        DecideFolderChange(UntriedEngine(EngineFolderChange::Files)) ==
            ReloadVerdict::Reload,
        "an untried engine's manifest or entry reads the folder again");
    FolderChangeFacts failed = FailedEngine(EngineFolderChange::Files);
    failed.inUse = true;
    checks.Expect(DecideFolderChange(failed) == ReloadVerdict::Reload,
                  "an engine whose load failed has no runtime: retried at once");
}

void TestAutomaticOff(Checks &checks) {
    FolderChangeFacts untried = UntriedEngine(EngineFolderChange::Files);
    untried.automatic = false;
    checks.Expect(DecideFolderChange(untried) == ReloadVerdict::IgnoreUntried,
                  "off: an untried engine is left to read its manifest later");
    untried.change = EngineFolderChange::Everything;
    checks.Expect(DecideFolderChange(untried) == ReloadVerdict::IgnoreUntried,
                  "off: content unknown, an untried engine's folder still there");
    untried.folderPresent = false;
    checks.Expect(DecideFolderChange(untried) == ReloadVerdict::Reload,
                  "off: an untried engine whose folder is gone is read");

    FolderChangeFacts loaded = LoadedEngine(EngineFolderChange::Files);
    loaded.automatic = false;
    checks.Expect(DecideFolderChange(loaded) == ReloadVerdict::Defer,
                  "off: a loaded engine nobody uses waits for a request");
    loaded.change = EngineFolderChange::Everything;
    checks.Expect(DecideFolderChange(loaded) == ReloadVerdict::Defer,
                  "off: content unknown under a loaded engine waits");
    loaded.change = EngineFolderChange::Files;
    loaded.readChanged = false;
    checks.Expect(DecideFolderChange(loaded) == ReloadVerdict::IgnoreUnread,
                  "off: a file the runtime never read is ignored");

    FolderChangeFacts failed = FailedEngine(EngineFolderChange::Files);
    failed.automatic = false;
    checks.Expect(DecideFolderChange(failed) == ReloadVerdict::Reload,
                  "off: an engine whose load failed still retries");
}

void TestReloadWaits(Checks &checks) {
    checks.Expect(!ReloadWaits(false, false, true),
                  "no runtime, nobody on it: no wait");
    checks.Expect(!ReloadWaits(false, true, true),
                  "no runtime, in use: no wait");
    checks.Expect(!ReloadWaits(false, false, false),
                  "off: no runtime, nobody on it: no wait");
    checks.Expect(!ReloadWaits(false, true, false),
                  "off: no runtime, in use: no wait");
    checks.Expect(!ReloadWaits(true, false, true),
                  "a loaded engine nobody uses does not wait");
    checks.Expect(ReloadWaits(true, true, true),
                  "a loaded engine in use waits for its session");
    checks.Expect(ReloadWaits(true, false, false),
                  "off: a loaded engine waits for a request");
    checks.Expect(ReloadWaits(true, true, false),
                  "off: a loaded engine in use waits for a request");
}

} // namespace

void TestReloadPolicy(Checks &checks) {
    TestUnknownFolders(checks);
    TestFolderItself(checks);
    TestAutomaticOn(checks);
    TestAutomaticOff(checks);
    TestReloadWaits(checks);
}

} // namespace MacishType::Windows
