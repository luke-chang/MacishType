// Headless jshost CLI: drives the core engine host without any platform
// input framework. Contract tests run against it on every platform; it is
// also the reference embedding of the host seams.
//
//   macishtype-jshost-cli [options] <engine-dir>
//     --runtime DIR     directory holding a shared runtime script; repeat
//                       once per source directory (required)
//     --tables DIR      per-language data table directory
//     --languages LIST  comma-separated BCP-47 preferences (default en-US)
//     --settings JSON   manifest.settings values pushed at load (default {})
//     --menu-store FILE menu-value persistence, one key=true|false per line
//                       (test-only format; rewritten on every change)
//     --activate        createInstance + incrementActive after load
//     --load-only       exit after load settles (0 = loaded, 1 = failed)
//     --no-tab-navigation
//                       install a NavigationRule under which Tab navigates
//                       nowhere
//
// Without --load-only, commands are read from stdin as JSON lines:
//   {"do":"key","key":"h","code":"KeyH","shift":false,"ctrl":false,
//    "alt":false,"meta":false}
//   {"do":"activate"} {"do":"deactivate"}
//   {"do":"hook","name":"compositionEnded"}   (a lifecycle hook, no event)
//   {"do":"prepare-lookup","rows":3}   (prepareReverseLookup, then as many
//                                      reverseLookup calls once ready)
//   {"do":"menu"} {"do":"menu-flip","key":"..."}
//   {"do":"wait-quiescent"}
//   {"do":"quit"}
// Every output line on stdout is one JSON event:
//   {"event":"log","level":"info","text":"..."}
//   {"event":"loaded"} / {"event":"load-failed","error":"load","reason":"..."}
//   {"event":"instance-failed","reason":"..."}
//   {"event":"action","name":"commit","args":["哈囉"]}
//   {"event":"decoded","name":"commit","candidate":{"text":"哈囉"}}
//     (the same call as the host decodes it; absent after a call the
//     reading rules make a no-op)
//   {"event":"key-result","handled":true}
//   {"event":"lookup-ready","ready":true,"found":3}
//   {"event":"menu","items":[...]} / {"event":"menu-flip","changed":true}
//   {"event":"quiescent"}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include <quickjs.h>

#include "MacishType/EngineActions.h"
#include "MacishType/EngineHost.h"
#include "MacishType/EventData.h"
#include "MacishType/HostEventLoop.h"
#include "MacishType/HostSeams.h"
#include "MacishType/Intl.h"
#include "MacishType/JsonUtil.h"
#include "MacishType/Logger.h"
#include "MacishType/Manifest.h"
#include "MacishType/QjsUtil.h"

namespace {

using namespace MacishType;

// Output ------------------------------------------------------------------

// Single writer (the loop thread), flushed per line so a test harness can
// stream-read events.
void emitLine(const std::string &line) {
    std::cout << line << "\n" << std::flush;
}

// Seam implementations ------------------------------------------------------

class CliLogger : public Logger {
public:
    void write(Level level, std::string_view message,
               const std::source_location &where) override {
        const char *name = "info";
        switch (level) {
        case Level::Debug:
            name = "debug";
            break;
        case Level::Info:
            name = "info";
            break;
        case Level::Notice:
            name = "notice";
            break;
        case Level::Error:
            name = "error";
            break;
        case Level::Fault:
            name = "fault";
            break;
        }
        emitLine(std::string("{\"event\":\"log\",\"level\":\"") + name +
                 "\",\"where\":\"" + jsonEscape(where.file_name()) + ":" +
                 std::to_string(where.line()) + "\",\"text\":\"" +
                 jsonEscape(message) + "\"}");
    }
};

class CliResourceLocator : public ResourceLocator {
public:
    // A search path, not one directory: the shared runtime scripts live
    // beside the libraries that own them, so they come from two places in
    // a source tree and from one after install.
    std::vector<std::filesystem::path> runtimeDirs;
    std::filesystem::path tablesDir;

    std::filesystem::path
    locateRuntimeScript(std::string_view fileName) override {
        for (const auto &dir : runtimeDirs) {
            auto found = existingOrEmpty(dir / fileName);
            if (!found.empty()) {
                return found;
            }
        }
        return {};
    }

    std::filesystem::path locateDataTable(std::string_view fileBase,
                                          std::string_view language) override {
        if (tablesDir.empty()) {
            return {};
        }
        return existingOrEmpty(tablesDir / (std::string(fileBase) + "." +
                                            std::string(language) + ".txt"));
    }

private:
    static std::filesystem::path
    existingOrEmpty(const std::filesystem::path &path) {
        std::error_code errorCode;
        return std::filesystem::is_regular_file(path, errorCode)
                   ? path
                   : std::filesystem::path{};
    }
};

class CliPlatformInfo : public PlatformInfo {
public:
    std::vector<std::string> languages{"en-US"};

    std::string userAgentPrefix() override {
#if defined(_WIN32)
        const char *platform = "Windows";
#elif defined(__APPLE__)
        const char *platform = "macOS";
#else
        const char *platform = "Linux";
#endif
        // The CLI is the contract-test host, not a release: no version.
        return std::string("MacishType/dev (") + platform +
               ") jshost-cli/dev";
    }

    std::vector<std::string> preferredLanguages() override {
        return languages;
    }
};

// A host rule for --no-tab-navigation: the shared one, except that Tab
// navigates nowhere, as on a host whose window gives Tab its own action.
class CliNavigationRule : public NavigationRule {
public:
    std::optional<NavigationIntent>
    navigationIntent(const WebKeyEvent &event) override {
        if (keyName(event) == "Tab") {
            return std::nullopt;
        }
        return MacishType::navigationIntent(event);
    }
};

// Event loop ----------------------------------------------------------------

// Single-threaded task loop. Tasks only ever run inside drain(), so
// postDeferred's "never synchronous" contract holds by construction; post()
// is callable from any thread (the fetch worker).
class CliEventLoop : public HostEventLoop {
public:
    Handle postDelayed(std::chrono::microseconds delay,
                       std::function<void()> callback) override {
        return enqueue(std::chrono::steady_clock::now() + delay,
                       std::move(callback), true);
    }

    Handle postDeferred(std::function<void()> callback) override {
        return enqueue(std::chrono::steady_clock::now(), std::move(callback),
                       true);
    }

    void post(std::function<void()> callback) override {
        enqueue(std::chrono::steady_clock::now(), std::move(callback), false);
        cv_.notify_all();
    }

    // Runs due tasks until none arrive for `grace` (undue timers — the
    // reverse-lookup idle release — do not count as pending work).
    //
    // `busy` reports work the loop cannot see; see JsEngineHost::hasPendingWork.
    void drainUntilQuiescent(
        const std::function<bool()> &busy,
        std::chrono::milliseconds grace = std::chrono::milliseconds(60)) {
        int quietRounds = 0;
        while (quietRounds < 3 || busy()) {
            if (runDueTasks()) {
                quietRounds = 0;
                continue;
            }
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, grace);
            lock.unlock();
            if (!runDueTasks()) {
                ++quietRounds;
            } else {
                quietRounds = 0;
            }
        }
    }

private:
    struct Task {
        std::chrono::steady_clock::time_point due;
        uint64_t sequence = 0;
        std::function<void()> callback;
        // Null for post() (not cancelable).
        std::shared_ptr<std::atomic<bool>> alive;
    };

    class TaskHandle : public Cancelable {
    public:
        explicit TaskHandle(std::shared_ptr<std::atomic<bool>> alive)
            : alive_(std::move(alive)) {}
        ~TaskHandle() override { alive_->store(false); }

    private:
        std::shared_ptr<std::atomic<bool>> alive_;
    };

    Handle enqueue(std::chrono::steady_clock::time_point due,
                   std::function<void()> callback, bool cancelable) {
        Task task;
        task.due = due;
        task.callback = std::move(callback);
        std::shared_ptr<std::atomic<bool>> alive;
        if (cancelable) {
            alive = std::make_shared<std::atomic<bool>>(true);
            task.alive = alive;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            task.sequence = nextSequence_++;
            tasks_.push_back(std::move(task));
        }
        return cancelable ? std::make_unique<TaskHandle>(std::move(alive))
                          : Handle{};
    }

    // Runs every task due by now, in (due, enqueue) order. True if any ran.
    bool runDueTasks() {
        bool ranAny = false;
        for (;;) {
            std::optional<Task> next;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto now = std::chrono::steady_clock::now();
                auto found = tasks_.end();
                for (auto it = tasks_.begin(); it != tasks_.end(); ++it) {
                    if (it->due > now) {
                        continue;
                    }
                    if (found == tasks_.end() ||
                        it->due < found->due ||
                        (it->due == found->due &&
                         it->sequence < found->sequence)) {
                        found = it;
                    }
                }
                if (found == tasks_.end()) {
                    break;
                }
                next = std::move(*found);
                tasks_.erase(found);
            }
            if (next->alive == nullptr || next->alive->load()) {
                next->callback();
                ranAny = true;
            }
        }
        return ranAny;
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Task> tasks_;
    uint64_t nextSequence_ = 0;
};

// Session-less key driving --------------------------------------------------

// The CLI has no candidate-list state machine (that is the platform
// session's job); it keeps just enough staging for engines to observe a
// coherent event shape, mirroring the reference engines' Node test stubs.
// The window verbs (commitSelectedCandidate, commitCandidateAtIndex,
// navigateCandidates) are not modeled: their outcome depends on cursor and
// page state only a session has. A commit always ends the composition here,
// even one a session would leave to the engine's candidateConfirmed.
struct CliStaging {
    std::string markedText;
    std::string message;
    // Candidates are visible exactly when this is non-zero.
    int candidateCount = 0;

    void endComposition() {
        markedText.clear();
        message.clear();
        candidateCount = 0;
    }
};

std::string serializeJsValue(JSContext *ctx, JSValueConst value) {
    std::string json = Qjs::jsonStringify(ctx, value);
    return json.empty() ? "null" : json;
}

// The decoded form of a mutator call, so the contract runner can pin the
// argument-reading rules without a session layer.
std::string serializeDecodedAction(const DecodedAction &action) {
    auto text = [](const std::string &value) {
        return "\"" + jsonEscape(value) + "\"";
    };
    auto orNull = [](const auto &optional, auto render) -> std::string {
        return optional ? std::string(render(*optional)) : "null";
    };
    auto number = [](int value) { return std::to_string(value); };
    auto boolean = [](bool value) { return value ? "true" : "false"; };
    auto joinArray = [](const auto &items, auto render) {
        std::string json = "[";
        for (size_t i = 0; i < items.size(); i++) {
            if (i != 0) {
                json += ",";
            }
            json += render(items[i]);
        }
        return json + "]";
    };
    auto candidate = [&](const ActionCandidate &item) {
        std::string json = "{\"text\":" + text(item.text);
        if (!item.annotation.empty()) {
            json += ",\"annotation\":" + text(item.annotation);
        }
        if (item.hasPayload()) {
            json += ",\"payload\":true";
        }
        return json + "}";
    };
    return std::visit(
        [&](const auto &value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            std::string json = "{\"event\":\"decoded\",\"name\":\"";
            if constexpr (std::is_same_v<T, UpdateMarkedTextAction>) {
                json += "updateMarkedText\",\"text\":" + text(value.text) +
                        ",\"cursor\":" + orNull(value.cursor, number) +
                        ",\"staged\":" + orNull(value.staged, number) +
                        ",\"emphasis\":" +
                        orNull(value.emphasis, [&](const auto &range) {
                            return "[" + number(range.first) + "," +
                                   number(range.second) + "]";
                        });
            } else if constexpr (std::is_same_v<T, UpdateCandidatesAction>) {
                const CandidateWindowOverrides &window = value.window;
                json += "updateCandidates\",\"items\":" +
                        joinArray(value.items, candidate) +
                        ",\"initialHighlight\":" +
                        number(value.initialHighlight) +
                        ",\"anchorAt\":" + number(value.anchorAt) +
                        ",\"pageSize\":" + orNull(window.pageSize, number) +
                        ",\"indexLabels\":" + orNull(window.indexLabels, text) +
                        ",\"layoutDirection\":" +
                        orNull(window.vertical,
                               [](bool vertical) {
                                   return vertical ? "\"vertical\""
                                                   : "\"horizontal\"";
                               }) +
                        ",\"handleNavigationKeys\":" +
                        orNull(window.handleNavigationKeys, boolean) +
                        ",\"handleIndexLabelKeys\":" +
                        orNull(window.handleIndexLabelKeys, boolean) +
                        ",\"indexLabelDigitsRequireShift\":" +
                        orNull(window.indexLabelDigitsRequireShift, boolean);
            } else if constexpr (std::is_same_v<T, UpdateMessageAction>) {
                json += "updateMessage\",\"text\":" + text(value.text) +
                        ",\"anchorAt\":" + number(value.anchorAt) +
                        ",\"duration\":" + number(value.duration);
            } else if constexpr (std::is_same_v<T, CommitAction>) {
                json += "commit\",\"candidate\":" + candidate(value.candidate);
            } else if constexpr (std::is_same_v<T, CommitSelectedAction>) {
                json += "commitSelectedCandidate\"";
            } else if constexpr (std::is_same_v<T, CommitAtIndexAction>) {
                json += "commitCandidateAtIndex\",\"index\":" +
                        number(value.index);
            } else if constexpr (std::is_same_v<T, NavigateAction>) {
                json += "navigateCandidates\",\"direction\":" +
                        text(value.direction) + ",\"wrapping\":" +
                        boolean(value.wrapping);
            } else if constexpr (std::is_same_v<T, ResetAction>) {
                json += "resetContext\"";
            } else if constexpr (std::is_same_v<T, FlushStagedAction>) {
                json += "flushStaged\",\"append\":" + text(value.append);
            } else if constexpr (std::is_same_v<T, EnterAssociatedAction>) {
                json += "enterAssociatedMode\",\"heldText\":" +
                        text(value.heldText) + ",\"candidates\":" +
                        orNull(value.candidates, [&](const auto &items) {
                            return joinArray(items, text);
                        });
            } else {
                static_assert(std::is_same_v<T, BeepAction>);
                json += "beep\"";
            }
            return json + "}";
        },
        action);
}

// Dumps every mutator call as an event, raw and decoded, and tracks the
// minimal staging the next event's shape depends on.
JsEngineHost::ActionHandler dumpingActionHandler(JsEngineHost &host,
                                                 CliStaging &staging) {
    return [&host, &staging](const std::string &name, int argc,
                             JSValueConst *argv) {
        JSContext *ctx = host.context();
        // Decoded before the dump, as a platform host only decodes: the dump
        // runs the arguments' accessors too, and the time limit would end
        // them there instead.
        const Watchdog::Mark mark(ctx);
        auto decoded = decodeAction(ctx, host.engineId(), name, argc, argv);
        if (mark.interrupted()) {
            return;
        }
        std::string args;
        for (int i = 0; i < argc; i++) {
            if (i != 0) {
                args += ",";
            }
            args += serializeJsValue(ctx, argv[i]);
        }
        emitLine("{\"event\":\"action\",\"name\":\"" + jsonEscape(name) +
                 "\",\"args\":[" + args + "]}");
        if (!decoded) {
            return;
        }
        emitLine(serializeDecodedAction(*decoded));
        std::visit(
            [&](auto &&value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, UpdateMarkedTextAction>) {
                    staging.markedText = std::move(value.text);
                } else if constexpr (std::is_same_v<T,
                                                    UpdateCandidatesAction>) {
                    staging.candidateCount =
                        static_cast<int>(value.items.size());
                    staging.message.clear();
                } else if constexpr (std::is_same_v<T, UpdateMessageAction>) {
                    staging.message = std::move(value.text);
                    if (!staging.message.empty()) {
                        staging.candidateCount = 0;
                    }
                } else if constexpr (std::is_same_v<T, EnterAssociatedAction>) {
                    // The session's rule: the engine's follow-ups, else the
                    // host dictionary's (none while associated mode is off);
                    // no held text or no follow-ups ends the composition.
                    std::vector<std::string> followups =
                        value.candidates
                            ? std::move(*value.candidates)
                            : host.associatedFollowups(value.heldText);
                    if (value.heldText.empty() || followups.empty()) {
                        staging.endComposition();
                    } else {
                        staging.markedText = std::move(value.heldText);
                        staging.message.clear();
                        staging.candidateCount =
                            static_cast<int>(followups.size());
                    }
                } else if constexpr (std::is_same_v<T, CommitAction> ||
                                     std::is_same_v<T, ResetAction> ||
                                     std::is_same_v<T, FlushStagedAction>) {
                    staging.endComposition();
                }
            },
            std::move(*decoded));
    };
}

// A lifecycle hook takes no event. Platform sessions run these with no
// handler; one stays installed here so whatever reaches it gets dumped.
void dispatchLifecycleHook(JsEngineHost &host, uint64_t instanceId,
                           CliStaging &staging, const std::string &name) {
    if (!host.instanceHasHook(instanceId, name.c_str())) {
        emitLine("{\"event\":\"error\",\"text\":\"no such hook: " +
                 jsonEscape(name) + "\"}");
        return;
    }
    JsEngineHost::ScopedActionHandler scoped(
        host, dumpingActionHandler(host, staging));
    host.invokeHook(instanceId, name.c_str(), JS_UNDEFINED);
}

bool dispatchKey(JsEngineHost &host, uint64_t instanceId, CliStaging &staging,
                 JSValueConst keyFields) {
    JSContext *ctx = host.context();
    // The stdin vocabulary: short modifier names, keyIgnoringModifiers
    // defaulting to key; repeat/numLock/location keep the struct defaults.
    auto stringProp = [&](const char *name, const std::string &fallback = {}) {
        Qjs::Value value(ctx, JS_GetPropertyStr(ctx, keyFields, name));
        return value.isUndefined() ? fallback
                                   : Qjs::toString(ctx, value.get());
    };
    auto boolProp = [&](const char *name) {
        Qjs::Value value(ctx, JS_GetPropertyStr(ctx, keyFields, name));
        return JS_ToBool(ctx, value.get()) == 1;
    };
    WebKeyEvent keys;
    keys.key = stringProp("key");
    keys.code = stringProp("code");
    keys.keyIgnoringModifiers = stringProp("keyIgnoringModifiers", keys.key);
    keys.shiftKey = boolProp("shift");
    keys.ctrlKey = boolProp("ctrl");
    keys.altKey = boolProp("alt");
    keys.metaKey = boolProp("meta");
    keys.capsLock = boolProp("capsLock");

    // The session's filter: a modifier, lock or layout-group key pressed on
    // its own never reaches the engine (the UI Events modifier and group
    // keys).
    static constexpr std::string_view c_StateOnlyKeys[] = {
        "Alt",        "AltGraph",      "CapsLock",   "Control",
        "Fn",         "FnLock",        "GroupFirst", "GroupLast",
        "GroupNext",  "GroupPrevious", "Hyper",      "Meta",
        "ModeChange", "NumLock",       "ScrollLock", "Shift",
        "Super",      "Symbol",        "SymbolLock",
    };
    if (std::find(std::begin(c_StateOnlyKeys), std::end(c_StateOnlyKeys),
                  keys.key) != std::end(c_StateOnlyKeys)) {
        emitLine("{\"event\":\"key-result\",\"handled\":false}");
        return true;
    }

    static const std::string c_NoStagedText;
    CandidateWindowConfig window = resolvedCandidateWindowConfig(host);
    // No pager here, so every visible candidate sits on the first page.
    PageRange page{0, std::min(window.pageSize, staging.candidateCount)};
    EventStaging eventStaging{staging.markedText, c_NoStagedText,
                              staging.message, false,
                              staging.candidateCount > 0, page};

    JSValue event = host.makeEvent(eventStaging, &keys, nullptr, -1, window);

    JsEngineHost::ScopedActionHandler scoped(
        host, dumpingActionHandler(host, staging));

    const bool shortcutOverComposition =
        !staging.markedText.empty() &&
        (keys.ctrlKey || keys.altKey || keys.metaKey);
    const bool consumed =
        host.invokeHook(instanceId, "handleKey", event).value_or(false);
    // The session's rule: a declined key ends whatever the engine has up, a
    // composition its actions started included, unless it is a shortcut that
    // found a composition. Only the staging follows it; the commit and the
    // compositionEnded such an end brings are not emitted.
    if (!consumed && !shortcutOverComposition) {
        staging.endComposition();
    }
    emitLine(std::string("{\"event\":\"key-result\",\"handled\":") +
             (consumed ? "true" : "false") + "}");
    return true;
}

struct CliOptions {
    std::filesystem::path engineDir;
    std::vector<std::filesystem::path> runtimeDirs;
    std::filesystem::path tablesDir;
    std::vector<std::string> languages{"en-US"};
    std::string settingsJson = "{}";
    std::filesystem::path menuStorePath;
    bool activate = false;
    bool loadOnly = false;
    bool tabNavigates = true;
};

// Menu-value persistence for contract tests: one `key=true|false` line per
// declared toggle, whole file rewritten on every change.
std::map<std::string, bool> readMenuStore(const std::filesystem::path &path) {
    std::map<std::string, bool> values;
    std::ifstream stream(path);
    std::string line;
    while (std::getline(stream, line)) {
        auto separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }
        values[line.substr(0, separator)] =
            line.substr(separator + 1) == "true";
    }
    return values;
}

void writeMenuStore(const std::filesystem::path &path,
                    const std::vector<std::pair<std::string, bool>> &values) {
    std::ofstream stream(path, std::ios::trunc);
    for (const auto &[key, value] : values) {
        stream << key << "=" << (value ? "true" : "false") << "\n";
    }
}

std::optional<CliOptions> parseArguments(int argc, char **argv) {
    CliOptions options;
    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        auto value = [&]() -> const char * {
            if (i + 1 >= argc) {
                std::cerr << argument << " needs a value\n";
                return nullptr;
            }
            return argv[++i];
        };
        if (argument == "--runtime") {
            const char *dir = value();
            if (dir == nullptr) {
                return std::nullopt;
            }
            options.runtimeDirs.emplace_back(dir);
        } else if (argument == "--tables") {
            const char *dir = value();
            if (dir == nullptr) {
                return std::nullopt;
            }
            options.tablesDir = dir;
        } else if (argument == "--languages") {
            const char *list = value();
            if (list == nullptr) {
                return std::nullopt;
            }
            options.languages.clear();
            std::stringstream stream(list);
            std::string item;
            while (std::getline(stream, item, ',')) {
                if (!item.empty()) {
                    options.languages.push_back(item);
                }
            }
        } else if (argument == "--settings") {
            const char *json = value();
            if (json == nullptr) {
                return std::nullopt;
            }
            options.settingsJson = json;
        } else if (argument == "--menu-store") {
            const char *path = value();
            if (path == nullptr) {
                return std::nullopt;
            }
            options.menuStorePath = path;
        } else if (argument == "--activate") {
            options.activate = true;
        } else if (argument == "--load-only") {
            options.loadOnly = true;
        } else if (argument == "--no-tab-navigation") {
            options.tabNavigates = false;
        } else if (!argument.empty() && argument[0] == '-') {
            std::cerr << "unknown option: " << argument << "\n";
            return std::nullopt;
        } else if (options.engineDir.empty()) {
            options.engineDir = argument;
        } else {
            std::cerr << "unexpected argument: " << argument << "\n";
            return std::nullopt;
        }
    }
    if (options.engineDir.empty() || options.runtimeDirs.empty()) {
        std::cerr << "usage: macishtype-jshost-cli --runtime DIR [--runtime DIR]"
                     " [--tables DIR]"
                     " [--languages LIST] [--settings JSON]"
                     " [--menu-store FILE] [--activate]"
                     " [--load-only] [--no-tab-navigation] <engine-dir>\n";
        return std::nullopt;
    }
    return options;
}

} // namespace

int main(int argc, char **argv) {
    auto options = parseArguments(argc, argv);
    if (!options) {
        return 2;
    }

    static CliLogger logger;
    static CliResourceLocator resources;
    static CliPlatformInfo platform;
    resources.runtimeDirs = options->runtimeDirs;
    resources.tablesDir = options->tablesDir;
    platform.languages = options->languages;
    setLogger(&logger);
    HostServices services;
    services.resources = &resources;
    services.platform = &platform;
    static CliNavigationRule navigation;
    if (!options->tabNavigates) {
        services.navigation = &navigation;
    }
    setHostServices(services);

    CliEventLoop loop;

    std::string engineId = options->engineDir.filename().string();
    std::string reason;
    auto loadFailed = [&](const char *stage) {
        emitLine(std::string("{\"event\":\"load-failed\",\"error\":\"") +
                 stage + "\",\"reason\":\"" + jsonEscape(reason) + "\"}");
        return 1;
    };
    auto manifest = parseManifest(options->engineDir / "manifest.json",
                                  options->languages, &reason);
    if (!manifest) {
        return loadFailed("manifest");
    }
    JsEngineHost::MenuStore menuStore;
    if (!options->menuStorePath.empty()) {
        menuStore.initial = readMenuStore(options->menuStorePath);
        menuStore.onChange =
            [path = options->menuStorePath](
                const std::vector<std::pair<std::string, bool>> &values) {
                writeMenuStore(path, values);
            };
    }
    IntlCache intlCache;
    auto host = JsEngineHost::load({
        .engineId = engineId,
        .engineRoot = options->engineDir,
        .settingsValuesJson = options->settingsJson,
        .manifest = *manifest,
        .languages = options->languages,
        .toggleDelegates = {},
        .menuStore = std::move(menuStore),
        .eventLoop = &loop,
        .intl = intlCache,
    }, &reason);
    if (!host) {
        return loadFailed("load");
    }
    emitLine("{\"event\":\"loaded\",\"engine\":\"" + jsonEscape(engineId) +
             "\"}");

    auto drainLoop = [&]() {
        loop.drainUntilQuiescent([&]() { return host->hasPendingWork(); });
    };

    uint64_t instanceId = 0;
    CliStaging staging;
    auto activate = [&]() {
        if (instanceId != 0) {
            return;
        }
        instanceId = host->createInstance(&reason);
        if (instanceId == 0) {
            emitLine("{\"event\":\"instance-failed\",\"reason\":\"" +
                     jsonEscape(reason) + "\"}");
            return;
        }
        host->incrementActive();
    };
    auto deactivate = [&]() {
        if (instanceId == 0) {
            return;
        }
        host->decrementActive();
        host->destroyInstance(instanceId);
        instanceId = 0;
    };

    if (options->activate) {
        activate();
    }
    drainLoop();
    emitLine("{\"event\":\"quiescent\"}");

    if (!options->loadOnly) {
        JSContext *ctx = host->context();
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty()) {
                continue;
            }
            Qjs::Value command(
                ctx, JS_ParseJSON(ctx, line.c_str(), line.size(), "<stdin>"));
            if (command.isException() || !JS_IsObject(command.get())) {
                emitLine("{\"event\":\"error\",\"text\":\"bad command\"}");
                continue;
            }
            Qjs::Value verb(ctx,
                            JS_GetPropertyStr(ctx, command.get(), "do"));
            std::string action =
                JS_IsString(verb.get()) ? Qjs::toString(ctx, verb.get()) : "";
            if (action == "quit") {
                break;
            }
            if (action == "activate") {
                activate();
            } else if (action == "deactivate") {
                deactivate();
            } else if (action == "key") {
                if (instanceId == 0) {
                    activate();
                }
                dispatchKey(*host, instanceId, staging, command.get());
            } else if (action == "hook") {
                if (instanceId == 0) {
                    activate();
                }
                Qjs::Value name(ctx,
                                JS_GetPropertyStr(ctx, command.get(), "name"));
                dispatchLifecycleHook(*host, instanceId, staging,
                                      JS_IsString(name.get())
                                          ? Qjs::toString(ctx, name.get())
                                          : "");
            } else if (action == "prepare-lookup") {
                Qjs::Value rowsValue(
                    ctx, JS_GetPropertyStr(ctx, command.get(), "rows"));
                const int rows =
                    Qjs::intValue(ctx, rowsValue.get()).value_or(0);
                host->prepareReverseLookup([&host, rows](bool ready) {
                    int found = 0;
                    for (int row = 0; ready && row < rows; row++) {
                        found += host->reverseLookup("x").empty() ? 0 : 1;
                    }
                    emitLine(std::string("{\"event\":\"lookup-ready\","
                                         "\"ready\":") +
                             (ready ? "true" : "false") +
                             ",\"found\":" + std::to_string(found) + "}");
                });
            } else if (action == "menu") {
                std::string json = "{\"event\":\"menu\",\"items\":[";
                bool first = true;
                for (const auto &item : host->resolvedMenu()) {
                    if (!first) {
                        json += ",";
                    }
                    first = false;
                    if (item.divider) {
                        json += "{\"divider\":true}";
                    } else {
                        json += "{\"key\":\"" + jsonEscape(item.key) +
                                "\",\"label\":\"" + jsonEscape(item.label) +
                                "\",\"value\":" +
                                (item.value ? "true" : "false") +
                                ",\"disabled\":" +
                                (item.disabled ? "true" : "false") + "}";
                    }
                }
                json += "]}";
                emitLine(json);
                continue;
            } else if (action == "menu-flip") {
                Qjs::Value key(ctx,
                               JS_GetPropertyStr(ctx, command.get(), "key"));
                std::string keyText = JS_IsString(key.get())
                                          ? Qjs::toString(ctx, key.get())
                                          : "";
                bool changed = host->flipMenuValue(keyText);
                emitLine(std::string("{\"event\":\"menu-flip\",\"changed\":") +
                         (changed ? "true" : "false") + "}");
            } else if (action == "wait-quiescent") {
                drainLoop();
                emitLine("{\"event\":\"quiescent\"}");
                continue;
            } else {
                emitLine("{\"event\":\"error\",\"text\":\"unknown command: " +
                         jsonEscape(action) + "\"}");
                continue;
            }
            drainLoop();
        }
    }

    deactivate();
    host.reset();
    return 0;
}
