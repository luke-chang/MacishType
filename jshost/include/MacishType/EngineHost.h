#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <source_location>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <quickjs.h>

#include "MacishType/AssociatedDictionary.h"
#include "MacishType/EventData.h"
#include "MacishType/HostEventLoop.h"
#include "MacishType/Intl.h"
#include "MacishType/JsonValue.h"
#include "MacishType/Manifest.h"
#include "MacishType/QjsUtil.h"
#include "MacishType/Watchdog.h"

namespace MacishType {

// One fully loaded JS engine: its own QuickJS runtime/context, the shared
// globals.js globals, and the evaluated entry module. Created lazily on the
// first activate of the corresponding input method.
class JsEngineHost {
public:
    // Backs one `manifest.toggle` key with host-side state (e.g. the
    // Traditional→Simplified output toggle). The key set is host
    // availability, not a manifest declaration: a key exists exactly while a
    // delegate is installed.
    struct ToggleDelegate {
        std::function<bool()> get;
        std::function<void(bool)> set;
    };

    // Backs manifest `menu` values with platform persistence. `initial` is
    // the previous session's stored values, undeclared keys included: they
    // are dropped, and the resulting difference is what makes `onChange`
    // fire once right after seeding so the store sheds them. It then fires
    // on every later write from either side, always with the full value set
    // in declaration order. Note the first firing happens inside load(),
    // before the host is returned to the caller.
    struct MenuStore {
        std::map<std::string, bool> initial;
        std::function<void(const std::vector<std::pair<std::string, bool>> &)>
            onChange;
    };

    // `settingsValuesJson` is the sanitized settings object the engine
    // observes as manifest.settings; it must be final before load because
    // engines read it while their entry module evaluates. The same holds
    // for `toggleDelegates` and `menuStore` (macOS exposes toggle and menu
    // state from the first evaluated statement).
    struct LoadParams {
        std::string engineId;
        std::filesystem::path engineRoot;
        // Engine-private persistence directory. Empty selects `_storage`
        // inside the canonical engine root, the user-layer convention every
        // host shares; a platform names one only for an engine whose storage
        // must live elsewhere.
        std::filesystem::path storageRoot;
        std::string settingsValuesJson;
        ManifestData manifest;
        std::vector<std::string> languages;
        std::map<std::string, ToggleDelegate> toggleDelegates;
        MenuStore menuStore;
        HostEventLoop *eventLoop = nullptr;
        // A reference, not an optional seam like the loop above: every host
        // segments through ICU, and one cache per process is the point.
        IntlCache &intl;
    };

    // `error`, when given, receives why loading failed (the first failure
    // logged, a watchdog kill included) and is cleared on success.
    static std::unique_ptr<JsEngineHost> load(LoadParams params,
                                              std::string *error = nullptr);

    ~JsEngineHost();
    JsEngineHost(const JsEngineHost &) = delete;
    JsEngineHost &operator=(const JsEngineHost &) = delete;

    // One JS engine-class instance per input context, which the platform
    // host keeps across deactivate. Returns 0 when construction fails;
    // `error` as for load(). Once the watchdog has stopped a construction
    // (the constructor or the microtasks it queued), every later call on
    // this host fails without running the constructor, which would stall
    // for the full budget again.
    uint64_t createInstance(std::string *error = nullptr);
    void destroyInstance(uint64_t instanceId);

    // Calls a duck-typed hook when the instance defines it. `argument` is
    // consumed. Returns the hook's boolean result; nullopt when the hook is
    // absent or threw.
    std::optional<bool> invokeHook(uint64_t instanceId, const char *method,
                                   JSValue argument);
    bool instanceHasHook(uint64_t instanceId, const char *method);

    // The contract event for a hook: the hostglue event object over the
    // session's staging snapshot. Returns an owned value for invokeHook, or
    // JS_EXCEPTION (logged) when hostglue's maker threw, which invokeHook
    // turns into no call.
    JSValue makeEvent(const EventStaging &staging, const WebKeyEvent *web,
                      const ActionCandidate *candidate, int absoluteIndex,
                      const CandidateWindowConfig &window);

    // Reverse lookup (capabilities.reverseLookup): calls the engine class's
    // static reverseLookup / prepareReverseLookup / endReverseLookup.
    struct ReverseCode {
        std::string code;
        std::string annotation;
    };
    // Calls static prepareReverseLookup(), unless a call is already in flight,
    // which this caller then waits on too; returns a token for this caller's
    // wait. onReady(true) fires once when ready (synchronously if prepare is
    // absent or settles synchronously, so possibly before this returns),
    // onReady(false) on prepare failure or when the index is released before
    // the prepare settles. Absent static => ready.
    uint64_t prepareReverseLookup(std::function<void(bool ready)> onReady);
    // The caller stopped waiting: drops `token`'s callback, which then never
    // fires (no-op once it has). The prepare runs on for any other caller;
    // with none left it is abandoned, so the next prepareReverseLookup calls
    // the engine again rather than wait on a prepare that may never settle.
    // Does NOT call the static endReverseLookup or release the reverse index.
    void cancelReverseLookupWait(uint64_t token);
    // Calls static reverseLookup(character); marshals the returned
    // (string | {code, annotation})[] into ReverseCode. Empty on absence/throw.
    std::vector<ReverseCode> reverseLookup(const std::string &character);
    // Ends the lookup session: calls the static endReverseLookup if prepare
    // built the index, answering any caller still waiting as not ready. The
    // idle release runs it; a platform host runs it itself before destroying
    // a host whose lookup has just ended.
    void releaseReverseLookup();

    JSContext *context() const { return ctx_; }
    const std::string &engineId() const { return engineId_; }

    // Active refcount, driven by the platform host: its sessions' activate
    // and deactivate, and whatever else keeps the reverse index in use (a
    // Find Input Code window showing the engine). Once it drops to zero the
    // reverse index is released after an idle grace period.
    void incrementActive();
    void decrementActive();

    // The path that makes a change matter now, if any: among the changed
    // paths, a loaded file or a file a fetch found. Each call also rechecks,
    // off the loop thread, the paths fetches failed to resolve, whatever the
    // changed paths are, so a file appearing as a symlink or inside a
    // moved-in folder counts too. One that resolves to a regular file inside
    // the engine folder goes to the fetch recovery observer and counts as
    // found from then on: while the reload waits, edits to it trigger again
    // and unrelated changes do not. One recheck runs at a time, and calls
    // during it fold into one more after it, so a path that hangs (an
    // unresponsive network mount) holds up this host's later rechecks, never
    // the loop.
    std::optional<std::string>
    reloadTrigger(const std::set<std::string> &changedPaths);

    // Told on the loop thread, with the first by path, when a recheck finds
    // failed fetch paths that resolve now. It may destroy the host.
    void setFetchRecoveryObserver(
        std::function<void(const std::string &path)> observer);

    // Engine-private persistence directory (one file per localStorage
    // key), as LoadParams::storageRoot resolved it.
    const std::filesystem::path &storageRoot() const { return storageRoot_; }

    // Creates storageRoot() when missing. A root inside the engine folder is
    // made alone, so it never brings back an engine folder that was removed;
    // false means that folder is gone.
    bool ensureStorageRoot();

    // Storage watcher lifecycle: the runtime reports whether any `storage`
    // listeners exist, and the observer arms or disarms the watch. Set
    // after load; replays the current state immediately, because engines
    // typically register listeners while their entry module evaluates.
    void setStorageListeningObserver(std::function<void(bool)> observer);

    // Files changed inside storageRoot(): skip our own writes' echoes,
    // decode the remaining filenames, and raise the contract's storage
    // event for each affected key. Mirrors the macOS host's
    // handleStorageEvent.
    void handleStorageChanges(const std::set<std::string> &changedPaths);

    // Replaces manifest.settings at runtime; the runtime dispatches the
    // contract's settingschange event. Deduplicated against the last
    // pushed values, mirroring the macOS host's lastPushedSettings gate.
    void updateSettings(const std::string &valuesJson);

    // Hands the installed FontCoverageProvider's new bitmap to every loaded
    // engine that injected the fontCoverage module; the runtime dispatches
    // the contract's fontcoveragechange event. The provider calls it after
    // each change that alters the bitmap, on the loop thread and never from
    // inside a JS call: the listeners run before it returns.
    static void notifyFontCoverageChanged();

    // Associated-mode host dictionary. `associatedModeEnabled_` mirrors the
    // engine's enableAssociatedMode setting (set by the addon); it gates the
    // dictionary fallback, matching the macOS host. Turning it on takes a
    // reference to the shared dictionary, turning it off drops it; idempotent,
    // since the addon calls it on every keystroke of the sessionless path.
    void setAssociatedModeEnabled(bool enabled);
    bool associatedModeEnabled() const { return associatedModeEnabled_; }

    // Base candidate orientation used when the manifest does not fix
    // `candidateWindow.layoutDirection`. The platform host resolves its
    // orientation setting (fcitx5: per-input-method, optionally following
    // the fcitx global) to a concrete direction and pushes it here;
    // manifest/updateCandidates values still override per candidate window.
    void setLayoutVertical(bool vertical) { layoutVertical_ = vertical; }
    bool layoutVertical() const { return layoutVertical_; }
    // Follow-up phrases for held text, keyed on its last character, from the
    // shared locale dictionary; empty when no entry, and when associated mode
    // is off (no reference is held then).
    std::vector<std::string> associatedFollowups(const std::string &heldChar);

    using FieldValue = std::variant<bool, double, std::string>;
    // Bridge-visible candidate window field: engine write overlay first,
    // then the manifest declaration.
    std::optional<FieldValue>
    candidateWindowField(std::string_view field) const;

    // Fires the `togglechange` global event for a host-side flip of `key`.
    // JS self-writes must not come through here (no self-echo).
    void dispatchToggleChange(const std::string &key);

    // Current value of a declared menu item; nullopt for undeclared keys.
    std::optional<bool> menuValue(const std::string &key) const;

    // One menu entry as the platform should render it: hiddenWhen items are
    // already dropped and disabledWhen already evaluated. Dividers survive
    // — whether to draw them, and how to collapse runs of them, is the
    // composer's call.
    struct ResolvedMenuItem {
        // Position in the manifest's menu array, so it stays put when a
        // sibling hides; platform action tables key off it.
        size_t index = 0;
        bool divider = false;
        std::string key;
        std::string label;
        bool value = false;
        bool disabled = false;
    };
    std::vector<ResolvedMenuItem> resolvedMenu() const;

    // Host-side flip from the platform's menu surface: refuses while
    // disabledWhen holds (a stale surface can still deliver the click),
    // then writes, notifies the store, and dispatches `menuchange`. JS
    // self-writes go through the bridge instead — engines never hear their
    // own echo. Returns whether the value changed.
    bool flipMenuValue(const std::string &key);

    // True while work this host started has yet to finish — currently the
    // fetch pipeline and the recheck of failed fetches, whose off-thread work
    // posts nothing until it lands, so an idle task queue does not mean the
    // engine has its resources.
    bool hasPendingWork() const;

    // Receiver for the event-object mutator dispatcher
    // (__MacishTypeHost_action). Scoped to the active session invocation.
    using ActionHandler = std::function<void(
        const std::string &name, int argc, JSValueConst *argv)>;
    class ScopedActionHandler {
    public:
        ScopedActionHandler(JsEngineHost &host, ActionHandler handler)
            : host_(host), previous_(std::move(host.actionHandler_)) {
            host_.actionHandler_ = std::move(handler);
        }
        ~ScopedActionHandler() {
            host_.actionHandler_ = std::move(previous_);
        }
        ScopedActionHandler(const ScopedActionHandler &) = delete;
        ScopedActionHandler &operator=(const ScopedActionHandler &) = delete;

    private:
        JsEngineHost &host_;
        ActionHandler previous_;
    };

private:
    // Interactive entries (hooks, listeners) get a budget sized to catch
    // runaway loops; load entries (the entry module, fetch settlement) get a
    // longer one, because an engine parsing its own data tables legitimately
    // runs for seconds on a JIT-less interpreter.
    enum class Budget { Interactive, Load };

    // RAII guard for host code that may run engine code: arms the watchdog on
    // the outermost one.
    class Watch {
    public:
        explicit Watch(JsEngineHost &host,
                       Budget budget = Budget::Interactive);
        ~Watch();
        Watch(const Watch &) = delete;
        Watch &operator=(const Watch &) = delete;

    protected:
        JsEngineHost &host_;
    };

    // A Watch for host→JS entries, which also drains microtasks as the
    // outermost one unwinds.
    class Entry : public Watch {
    public:
        using Watch::Watch;
        ~Entry();
    };

    explicit JsEngineHost(LoadParams params);

    // engine:///-style paths. parseEnginePath checks the form alone and
    // returns the unresolved target with its normalized "engine:///…" URL;
    // statEnginePath resolves a target on disk (realpath containment, a
    // regular file) without reading host state, so the fetch worker can run
    // it; resolveEnginePath does both. Errors carry a message suitable for a
    // thrown Error.
    struct EnginePath {
        std::filesystem::path target;
        std::string url;
    };
    struct ResolvedPath {
        std::filesystem::path fileSystemPath;
        std::string url;
    };
    struct PathError {
        std::string message;
    };
    std::variant<EnginePath, PathError>
    parseEnginePath(const std::string &input) const;
    static std::variant<std::filesystem::path, PathError>
    statEnginePath(const std::filesystem::path &root,
                   const std::filesystem::path &target,
                   const std::string &input);
    std::variant<ResolvedPath, PathError>
    resolveEnginePath(const std::string &input) const;

    // One job for a fetch worker: the stat behind a fetch(), or the read
    // behind a body method.
    enum class FileJobKind { Stat, ReadText, ReadBytes };
    // The part of a job the worker sees: never a JS handle.
    struct FileRequest {
        FileJobKind kind = FileJobKind::Stat;
        std::filesystem::path target;
        std::string input;
    };
    struct FileJob {
        FileRequest request;
        std::string url;
        Qjs::Value resolve;
        Qjs::Value reject;
        // A read that landed, while it waits for its settle turn.
        std::optional<std::string> bytes;
        // The file's size when a worker held the read back, for
        // dispatchToWorker to wait on.
        uintmax_t heldBackSize = 0;
    };
    // What the worker found: the rejection's message (empty on success),
    // and for a read the bytes, a text read without its BOM.
    struct FileOutcome {
        std::string failure;
        std::string bytes;
        // Nonzero, the file's size, for a read that did not fit in the room
        // left in the read budget: the batch stops there, and the job and
        // those after it go back to the lane's pending.
        uintmax_t heldBackSize = 0;
    };
    // What fetches found, and the paths they failed to resolve. A worker
    // records each fetch as soon as its stat resolves, not when the batch
    // reaches the main loop, so a change made in between is still judged
    // against it.
    struct FetchInterest {
        mutable std::mutex mutex;
        // Canonical, like loadedFilePaths_.
        std::set<std::string> found;
        // Rechecked on every change, until it resolves or the engine
        // reloads (see reloadTrigger).
        std::set<std::filesystem::path> failed;
    };
    // Failed fetch paths a recheck found resolving, each with the canonical
    // path it resolves to.
    using RecoveredFetches =
        std::vector<std::pair<std::filesystem::path, std::string>>;
    void recheckFailedFetches();
    // Moves each of `recovered` that is still failed to found; returns the
    // first.
    std::optional<std::string>
    claimRecoveredFetches(RecoveredFetches recovered);
    // `room` is what the batch has left of the read budget.
    static FileOutcome performFileRequest(const std::filesystem::path &root,
                                          const FileRequest &request,
                                          uintmax_t room,
                                          FetchInterest &interest);
    // How a job's rejection message starts: fetch() for a stat, the body
    // method for a read.
    static std::string failurePrefix(FileJobKind kind);
    // The jobs a worker thread serves. Stats and reads have a lane each, so a
    // stat is never stuck on the worker behind a large read.
    struct WorkerLane {
        std::vector<FileJob> pending;
        // The batch the worker is working through, in order; non-empty while
        // it runs.
        std::vector<FileJob> inFlight;
        bool idle() const { return pending.empty() && inFlight.empty(); }
    };
    // How a detached thread reaches the loop. The destructor clears `loop`
    // under the mutex, so nothing is posted once the host is gone, and a
    // closure already queued finds it cleared (the loop thread is its only
    // writer) and drops without touching the host.
    struct LoopLink {
        explicit LoopLink(HostEventLoop *eventLoop) : loop(eventLoop) {}
        std::mutex mutex;
        HostEventLoop *loop;
    };
    // Any thread.
    static void postToLoop(LoopLink &link, std::function<void()> callback);

    // Async-fetch pipeline (all on the main loop except the worker body).
    // Without an event loop, jobs stay queued.
    //
    // Checks the form of `input`, rejecting a malformed one at once, and
    // queues the job.
    void queueFileJob(FileJobKind kind, std::string input,
                      JSValueConst resolve, JSValueConst reject);
    void scheduleDispatch();
    void dispatchToWorker(WorkerLane &lane);
    void completeWorkerBatch(WorkerLane &lane,
                             std::vector<FileOutcome> outcomes);
    void settleStat(FileJob &job);
    void settleRead(FileJob &job);
    // Rejects `job` with "<message>: <cause>" for the pending exception.
    void rejectWithPendingException(const FileJob &job,
                                    const std::string &message);
    void scheduleDeferredSettle();

    // Snapshot of a storage file's on-disk identity, recorded after the
    // host's own writes so their inotify echoes can be told apart from
    // external modifications.
    struct StorageFileState {
        bool exists = false;
        int64_t mtimeNanoseconds = 0;
        uint64_t size = 0;
        bool operator==(const StorageFileState &other) const {
            return exists == other.exists &&
                   mtimeNanoseconds == other.mtimeNanoseconds &&
                   size == other.size;
        }
    };
    static StorageFileState statStorageFile(const std::filesystem::path &path);
    void recordSelfWrite(const std::filesystem::path &path);
    void dispatchStorageEvent(const std::string &key);

    bool initialize();
    // Logs a failure and keeps it for load() and createInstance() to report.
    // The first one kept wins, so a watchdog kill is what gets reported, not
    // the "interrupted" exception that follows it.
    bool fail(std::string reason,
              std::source_location where = std::source_location::current());
    // Hands the kept failure to `error` (cleared on success) and forgets it.
    bool takeFailure(bool succeeded, std::string *error);
    bool evaluateScript(const std::filesystem::path &path,
                        const char *scriptName);
    // Takes a function `script` must have defined on the global object
    // into `hook` (owned); fails the load when it is missing, since the
    // runtime scripts and this host ship together.
    bool takeRuntimeHook(const char *script, const char *name, JSValue &hook);
    bool evaluateEntryModule();
    bool pushSettings(const std::string &valuesJson);
    bool injectModules();
    void pushFontCoverage(const std::string &coverage);
    // Seeds each declared item with its stored value, else the manifest
    // default.
    void seedMenuValues();
    bool *findMenuValue(const std::string &key);
    std::map<std::string, JsonValue> menuConditionValues() const;
    void notifyMenuStore();
    void dispatchMenuChange();
    void loadModuleTable(JSValue table, const std::string &fileBase,
                         bool numericValues);
    void registerBridgeGlobals();
    void drainJobs();
    void reportRejections();

    // Reverse-lookup async plumbing. settleReverseLookup answers every waiter
    // when `cycle` is still the prepare in flight. reverseLookupReaction is
    // the JS resolve/reject reaction (magic encodes ready=1/fail=0;
    // func_data[0] is the cycle).
    void settleReverseLookup(uint64_t cycle, bool ready);
    static JSValue reverseLookupReaction(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv,
                                         int magic, JSValueConst *funcData);

    // Bridge state ------------------------------------------------------

    void setCandidateWindowField(const std::string &field, JSValueConst value);

    std::filesystem::path storagePathForKey(const std::string &key) const;

    // Storage containment: localStorage files are regular files the host
    // writes directly inside storageRoot_. A symlink there (the root itself or
    // a key file) can only have been planted in the engine bundle, so refuse
    // to traverse one — extending the engine:/// path containment to storage.
    bool storageRootUsable() const;
    std::optional<std::filesystem::path>
    safeStoragePath(const std::string &key) const;

    // Native callbacks (dispatch through JS_GetContextOpaque) ------------

    static JSValue nativeLog(JSContext *ctx, JSValueConst thisVal, int argc,
                             JSValueConst *argv);
    static JSValue nativeManifestName(JSContext *ctx, JSValueConst thisVal,
                                      int argc, JSValueConst *argv);
    static JSValue nativeGetCandidateWindowField(JSContext *ctx,
                                                 JSValueConst thisVal,
                                                 int argc, JSValueConst *argv);
    static JSValue nativeSetCandidateWindowField(JSContext *ctx,
                                                 JSValueConst thisVal,
                                                 int argc, JSValueConst *argv);
    static JSValue nativeCandidateWindowFields(JSContext *ctx,
                                               JSValueConst thisVal, int argc,
                                               JSValueConst *argv);
    static JSValue nativeGetMenuValue(JSContext *ctx, JSValueConst thisVal,
                                      int argc, JSValueConst *argv);
    static JSValue nativeSetMenuValue(JSContext *ctx, JSValueConst thisVal,
                                      int argc, JSValueConst *argv);
    static JSValue nativeMenuKeys(JSContext *ctx, JSValueConst thisVal,
                                  int argc, JSValueConst *argv);
    static JSValue nativeGetToggleValue(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv);
    static JSValue nativeSetToggleValue(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv);
    static JSValue nativeToggleKeys(JSContext *ctx, JSValueConst thisVal,
                                    int argc, JSValueConst *argv);
    static JSValue nativeStorageGetItem(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv);
    static JSValue nativeStorageSetItem(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv);
    static JSValue nativeStorageRemoveItem(JSContext *ctx,
                                           JSValueConst thisVal, int argc,
                                           JSValueConst *argv);
    static JSValue nativeStorageClear(JSContext *ctx, JSValueConst thisVal,
                                      int argc, JSValueConst *argv);
    static JSValue nativeStorageKeys(JSContext *ctx, JSValueConst thisVal,
                                     int argc, JSValueConst *argv);
    static JSValue nativeSetStorageListening(JSContext *ctx,
                                             JSValueConst thisVal, int argc,
                                             JSValueConst *argv);
    static JSValue nativeAssociatedWords(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv);
    static JSValue nativeGetLanguages(JSContext *ctx, JSValueConst thisVal,
                                      int argc, JSValueConst *argv);
    static JSValue nativeBeginFetch(JSContext *ctx, JSValueConst thisVal,
                                    int argc, JSValueConst *argv);
    static JSValue nativeReadBody(JSContext *ctx, JSValueConst thisVal,
                                  int argc, JSValueConst *argv);
    // Optional TextDecoder/TextEncoder fast paths consumed by globals.js.
    // Decode is strict: invalid UTF-8 returns null so the runtime's state
    // machine keeps the WHATWG replacement/fatal semantics.
    static JSValue nativeDecodeUtf8(JSContext *ctx, JSValueConst thisVal,
                                    int argc, JSValueConst *argv);
    static JSValue nativeEncodeUtf8(JSContext *ctx, JSValueConst thisVal,
                                    int argc, JSValueConst *argv);
    // The lookups behind hostglue's candidateIndex, so engines get the rule
    // the hosts dispatch with (IndexLabels.h). Each takes the key event (a
    // plain object of its contract fields) or the character, then the
    // window's indexLabels, pageSize, and indexLabelDigitsRequireShift.
    static JSValue nativeIndexLabelPositionForKey(JSContext *ctx,
                                                  JSValueConst thisVal,
                                                  int argc, JSValueConst *argv);
    static JSValue nativeIndexLabelPositionForCharacter(JSContext *ctx,
                                                        JSValueConst thisVal,
                                                        int argc,
                                                        JSValueConst *argv);
    // hostglue's navigationIntent, by the rule the host dispatches with
    // (HostServices::navigation, else navigationIntent in WebKeyEvent.h):
    // the key event, as the lookups above take it, to { direction, options }
    // or null.
    static JSValue nativeNavigationIntent(JSContext *ctx,
                                          JSValueConst thisVal, int argc,
                                          JSValueConst *argv);
    // Segments a string via ICU (UAX #29) at grapheme/word/sentence
    // granularity, returning boundary offsets in UTF-16 code units (the
    // ECMA-402 index unit). Backs the hostglue Intl.Segmenter, which
    // JavaScriptCore provides natively on macOS but quickjs-ng lacks.
    static JSValue nativeIntlSegment(JSContext *ctx, JSValueConst thisVal,
                                     int argc, JSValueConst *argv);
    // Intl.DateTimeFormat, split into resolve (locale/calendar/timezone/
    // pattern negotiation) and per-value format/formatToParts. The shim
    // normalizes ECMA-402 options into a CLDR skeleton; ICU builds the pattern
    // and formats. quickjs-ng has no Intl; JavaScriptCore provides it on macOS.
    static JSValue nativeIntlDateTimeResolve(JSContext *ctx,
                                             JSValueConst thisVal, int argc,
                                             JSValueConst *argv);
    static JSValue nativeIntlDateTimeFormat(JSContext *ctx, JSValueConst thisVal,
                                            int argc, JSValueConst *argv);
    static JSValue nativeIntlDateTimeFormatToParts(JSContext *ctx,
                                                   JSValueConst thisVal,
                                                   int argc, JSValueConst *argv);
    // Locale negotiation shared by the number-oriented Intl objects: returns
    // the canonical BCP-47 locale and its numbering system for
    // resolvedOptions().
    static JSValue nativeIntlResolveLocale(JSContext *ctx, JSValueConst thisVal,
                                           int argc, JSValueConst *argv);
    // Whether ICU has locale data for a tag, the test the shim's locale
    // matching runs over the requested and preferred languages.
    static JSValue nativeIntlSupportedLocale(JSContext *ctx,
                                             JSValueConst thisVal, int argc,
                                             JSValueConst *argv);
    // Whether a string is a well-formed BCP-47 tag, which ECMA-402 requires
    // of every requested locale.
    static JSValue nativeIntlWellFormedTag(JSContext *ctx, JSValueConst thisVal,
                                           int argc, JSValueConst *argv);
    // Language-sensitive case mapping for toLocaleUpperCase/toLowerCase;
    // quickjs-ng's own versions ignore the locale.
    static JSValue nativeIntlChangeCase(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv);
    // Intl.NumberFormat. The shim compiles ECMA-402 options into an ICU number
    // skeleton; ICU formats. Numbers cross as decimal strings to keep BigInt
    // and large-integer precision. quickjs-ng has no Intl; JavaScriptCore
    // provides it on macOS.
    static JSValue nativeIntlNumberFormat(JSContext *ctx, JSValueConst thisVal,
                                          int argc, JSValueConst *argv);
    static JSValue nativeIntlNumberFormatToParts(JSContext *ctx,
                                                 JSValueConst thisVal, int argc,
                                                 JSValueConst *argv);
    // Intl.PluralRules. Selects the plural category for a formatted number
    // (respecting the shim's digit skeleton) and lists a locale's categories.
    static JSValue nativeIntlPluralSelect(JSContext *ctx, JSValueConst thisVal,
                                          int argc, JSValueConst *argv);
    static JSValue nativeIntlPluralCategories(JSContext *ctx,
                                              JSValueConst thisVal, int argc,
                                              JSValueConst *argv);
    // Intl.Collator. Compares two strings under a collator whose options are
    // encoded in a signature string (which also keys the collator cache).
    static JSValue nativeIntlCollatorCompare(JSContext *ctx,
                                             JSValueConst thisVal, int argc,
                                             JSValueConst *argv);
    static JSValue nativeAction(JSContext *ctx, JSValueConst thisVal,
                                int argc, JSValueConst *argv);

    // Qjs::errorText under a Watchdog::Reprieve: it renders even while every
    // checkpoint interrupts.
    std::string errorText(JSValueConst error);
    std::string takeExceptionText();
    // Takes the pending exception, and logs it as "<what>: <text>" unless it
    // repeats an interruption.
    void logException(const std::string &what,
                      std::source_location where =
                          std::source_location::current());
    // Whether `error` is an interruption after the first that `seen` records:
    // one runaway can end any number of jobs and reject any number of
    // promises, and the first of either says where it was.
    bool repeatsInterruption(JSValueConst error, bool &seen);
    static void rejectionTracker(JSContext *ctx, JSValueConst promise,
                                 JSValueConst reason, bool isHandled,
                                 void *opaque);
    // Marks the window where module resolution is legitimate. quickjs's
    // loader hooks carry no origin flag, but a module's static imports
    // resolve inside JS_Eval while dynamic import() resolves from a job, so
    // scoping that one call tells the two apart. Counted rather than a flag
    // so a nested scope cannot close an enclosing one.
    class StaticImportScope {
    public:
        explicit StaticImportScope(JsEngineHost &host) : host_(host) {
            ++host_.staticImportDepth_;
        }
        ~StaticImportScope() { --host_.staticImportDepth_; }
        StaticImportScope(const StaticImportScope &) = delete;
        StaticImportScope &operator=(const StaticImportScope &) = delete;

    private:
        JsEngineHost &host_;
    };

    static char *moduleNormalize(JSContext *ctx, const char *baseName,
                                 const char *moduleName, void *opaque);
    static JSModuleDef *moduleLoad(JSContext *ctx, const char *moduleName,
                                   void *opaque);

    static JsEngineHost *hostOf(JSContext *ctx);

    IntlCache &intlCache() { return intlCache_; }

    // Members -----------------------------------------------------------

    std::string engineId_;
    std::filesystem::path engineRoot_;
    std::filesystem::path canonicalRoot_;
    std::filesystem::path storageRoot_;
    // Derived as the engine folder's _storage rather than given by the host.
    bool storageInEngineFolder_ = false;
    // Last values pushed as manifest.settings (the updateSettings dedup
    // gate).
    std::string settingsValuesJson_;
    // Canonical paths of files the engine loaded on the main thread:
    // manifest, entry, every imported module. Fetches go to fetchInterest_.
    std::set<std::string> loadedFilePaths_;
    // Shared with the workers, which may outlive the host.
    std::shared_ptr<FetchInterest> fetchInterest_ =
        std::make_shared<FetchInterest>();
    std::map<std::string, StorageFileState> recentSelfWrites_;
    std::optional<std::chrono::steady_clock::time_point> storageSweptAt_;
    bool storageWroteInPlace_ = false;
    bool storageDropLogged_ = false;
    bool storageListening_ = false;
    std::function<void(bool)> storageListeningObserver_;
    // Reference to the process-wide dictionary, held while associated mode is
    // enabled. The path is resolved at construction because the reconcile runs
    // on every keystroke of the sessionless path.
    std::filesystem::path associatedTablePath_;
    AssociatedDictionary::Handle associatedDictionary_;
    // The same dictionary for the associatedWords module, held for as long as
    // the engine is loaded whether associated mode is on or not.
    AssociatedDictionary::Handle associatedWords_;
    bool associatedModeEnabled_ = false;
    bool layoutVertical_ = false;
    ManifestData manifest_;
    std::vector<std::string> languages_;
    std::string userAgent_;
    std::string failure_;

    JSRuntime *runtime_ = nullptr;
    JSContext *ctx_ = nullptr;
    JSValue engineClass_ = JS_UNDEFINED;

    // Transparent comparators: the window config is resolved on every
    // candidate publish, and the field names are literals.
    std::map<std::string, FieldValue, std::less<>> manifestCandidateWindow_;
    std::map<std::string, FieldValue, std::less<>> engineCandidateWindow_;
    // Ordered because Object.keys(manifest.menu) promises declaration
    // order; n is tiny, so lookups are linear.
    std::vector<std::pair<std::string, bool>> menuValues_;
    MenuStore menuStore_;
    // Settings as last pushed to the engine: menu conditions resolve
    // `settings.<key>` against what the engine observes, not the
    // platform's live config.
    std::map<std::string, JsonValue> settingsValues_;
    std::map<std::string, ToggleDelegate> toggleDelegates_;

    std::map<uint64_t, JSValue> instances_;
    uint64_t nextInstanceId_ = 1;
    bool constructorTimedOut_ = false;

    int callDepth_ = 0;
    int staticImportDepth_ = 0;
    // Exists for as long as ctx_ does.
    std::unique_ptr<Watchdog> watchdog_;
    bool interruptionLogged_ = false;
    bool interruptionRejected_ = false;
    std::map<void *, std::string> pendingRejections_;
    ActionHandler actionHandler_;
    // The event the running hook received (borrowed). Mutators act only
    // through it, so an event kept past its call reaches no later one.
    JSValue hookEvent_ = JS_UNDEFINED;

    // ICU-backed Intl handle cache, owned by the platform host and shared
    // with whatever else in the process segments text. ICU types stay
    // confined to Intl.cpp.
    IntlCache &intlCache_;

    // Async-fetch pipeline state, owned by the main loop.
    HostEventLoop *eventLoop_ = nullptr;
    WorkerLane statLane_;
    WorkerLane readLane_;
    std::deque<FileJob> staged_;
    // The bytes of the reads in staged_, held outside the JS heap.
    uintmax_t stagedReadBytes_ = 0;
    HostEventLoop::Handle deferredDispatch_;
    HostEventLoop::Handle deferredSettle_;
    int activeCount_ = 0;
    std::shared_ptr<LoopLink> loopLink_;
    // Whether a recheck of the failed fetch paths is out (its thread clears
    // the flag when it cannot post what it found), and whether another was
    // asked for meanwhile.
    std::shared_ptr<std::atomic<bool>> recheckOut_ =
        std::make_shared<std::atomic<bool>>(false);
    bool recheckAgain_ = false;
    std::function<void(const std::string &)> fetchRecoveryObserver_;

    // The runtime scripts' hooks, taken once at load.
    JSValue makeResponse_ = JS_UNDEFINED;
    JSValue makeEvent_ = JS_UNDEFINED;
    JSValue setSettings_ = JS_UNDEFINED;
    JSValue dispatchGlobal_ = JS_UNDEFINED;
    JSValue dispatchStorageEvent_ = JS_UNDEFINED;
    JSValue updateCoverage_ = JS_UNDEFINED;

    // Reverse-lookup state (host-scoped; the reverse index lives on the engine
    // class, shared across sessions). Waiters are keyed by their monotonic
    // tokens and exist exactly while a static prepare is in flight; it serves
    // all that arrive meanwhile. The cycle tells its reactions apart from
    // those of an earlier, abandoned one. prepared tracks whether the static
    // index was built; the timer debounces the idle release of the index.
    uint64_t reverseLookupToken_ = 0;
    std::map<uint64_t, std::function<void(bool)>> reverseLookupWaiters_;
    uint64_t reverseLookupCycle_ = 0;
    bool reverseLookupPrepared_ = false;
    HostEventLoop::Handle reverseLookupReleaseTimer_;
};

// Whether an associated-mode dictionary is bundled for `intendedLanguage`.
// Standalone (no host instance) so the addon can gate the settings toggle
// before any engine is loaded, mirroring macOS `isAvailable(for:)`.
bool associatedDictionaryAvailable(const std::string &intendedLanguage);

} // namespace MacishType
