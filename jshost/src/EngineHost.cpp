#include "MacishType/EngineHost.h"

#include <algorithm>
#include <cstdlib>
#include <charconv>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "MacishType/EventData.h"
#include "MacishType/FontCoverage.h"
#include "MacishType/HostSeams.h"
#include "MacishType/IndexLabels.h"
#include "MacishType/LanguageTag.h"
#include "MacishType/Log.h"
#include "MacishType/QjsUtil.h"
#include "MacishType/TableFile.h"
#include "MacishType/Utf8.h"

namespace MacishType {

namespace {

constexpr std::string_view kEngineUrlPrefix = "engine:///";
constexpr auto kWatchdogTimeout = std::chrono::seconds(3);
constexpr auto kLoadWatchdogTimeout = std::chrono::seconds(15);
constexpr size_t kStorageMaxEncodedKeyBytes = 200;
constexpr size_t kStorageMaxValueBytes = 10 * 1024 * 1024;
// Per-engine JS heap ceiling. Without it a malicious or buggy engine that
// allocates without bound grows until the OS kills the host process (and on
// Linux possibly the desktop with it); the cap turns that into a JS
// out-of-memory exception confined to the offending engine. Sized far above
// any realistic input-method engine's footprint; raise it if a legitimate
// engine ever logs an out-of-memory failure.
constexpr size_t kRuntimeMemoryLimit = 512 * 1024 * 1024;
// The most a host holds of fetch bodies outside its JS heap: read by a
// worker, not yet built into JS values. A read that would go past it waits
// for earlier ones to settle; with nothing held, one read always goes ahead,
// so a file larger than the budget still loads, on its own. A read still
// running when its host is destroyed finishes on its worker and is dropped,
// outside the next host's budget.
constexpr uintmax_t kFetchReadBudget = 64 * 1024 * 1024;

// Upper bound on codes marshaled from one reverseLookup result. A buggy or
// malicious engine returning a huge-length array (e.g. `new Array(2**32-1)`)
// would otherwise spin the marshal loop for billions of iterations on the main
// loop, past the watchdog's reach (element reads don't poll it). Legitimate
// results stay far below this.
constexpr uint32_t kReverseLookupMaxMarshaledCodes = 4096;

// Hosts that injected the fontCoverage module from an installed provider,
// so notifyFontCoverageChanged() reaches them.
std::vector<JsEngineHost *> &coverageSubscribers() {
    static std::vector<JsEngineHost *> subscribers;
    return subscribers;
}

// Idle delay (microseconds) before releasing a built reverse-lookup index,
// debouncing rapid focus/window switches. Overridable for tests.
uint64_t reverseLookupIdleReleaseMicros() {
    if (const char *ms = std::getenv("MACISHTYPE_REVERSE_LOOKUP_RELEASE_MS")) {
        char *end = nullptr;
        long value = std::strtol(ms, &end, 10);
        if (end != ms && value >= 0) {
            return static_cast<uint64_t>(value) * 1000;
        }
    }
    return 30ULL * 1000 * 1000;
}

// Component-wise containment (path separators differ across platforms): the
// root must be a proper prefix of the path.
bool isInsideRoot(const std::filesystem::path &root,
                  const std::filesystem::path &path) {
    auto [rootMismatch, pathMismatch] =
        std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    return rootMismatch == root.end() && pathMismatch != path.end();
}

// path::string(), or nothing for a name no UTF-8 text can spell: on Windows
// one can hold an unpaired surrogate, and string() throws for it.
std::optional<std::string> pathText(const std::filesystem::path &path) {
    try {
        return path.string();
    } catch (const std::system_error &) {
        return std::nullopt;
    }
}

// Whether a read of `size` bytes may go ahead with `room` left of
// kFetchReadBudget: it fits, or nothing is held.
bool fitsReadBudget(uintmax_t size, uintmax_t room) {
    return size <= room || room == kFetchReadBudget;
}

// Calling a fetch's resolve or reject function allocates, so it can fail on
// a full heap; the failure is dropped rather than left pending for unrelated
// JS to trip over. Queuing the promise's reactions can fail without the call
// returning an exception, so the pending state is what gets checked.
void settleFetch(JSContext *ctx, JSValueConst settle, JSValueConst value) {
    JS_FreeValue(ctx, JS_Call(ctx, settle, JS_UNDEFINED, 1, &value));
    if (JS_HasException(ctx)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
    }
}

// Rejects with Error(message), or with undefined when the heap is too full
// to build that error, so the fetch settles either way.
void rejectFetch(JSContext *ctx, JSValueConst reject,
                 const std::string &message) {
    JSValue error = JS_NewError(ctx);
    JSValue text =
        JS_IsException(error)
            ? JS_EXCEPTION
            : JS_NewStringLen(ctx, message.c_str(), message.size());
    if (JS_IsException(text) ||
        JS_SetPropertyStr(ctx, error, "message", text) < 0) {
        JS_FreeValue(ctx, error);
        JS_FreeValue(ctx, JS_GetException(ctx));
        error = JS_UNDEFINED;
    }
    settleFetch(ctx, reject, error);
    JS_FreeValue(ctx, error);
}

enum class FieldType { Boolean, Number, String };

// Top-level contract fields only; per-implementation sections are never stored.
const std::map<std::string, FieldType> &candidateWindowFieldTypes() {
    static const std::map<std::string, FieldType> types = {
        {"layoutDirection", FieldType::String},
        {"fontSize", FieldType::Number},
        {"indexLabels", FieldType::String},
        {"pageSize", FieldType::Number},
        {"handleNavigationKeys", FieldType::Boolean},
        {"handleIndexLabelKeys", FieldType::Boolean},
        {"indexLabelDigitsRequireShift", FieldType::Boolean},
        {"associatedModeIndexLabels", FieldType::String},
    };
    return types;
}

// Filenames must match the macOS host byte for byte, so a user-layer
// engine folder (which carries its _storage) moves between platforms with
// its data intact. macOS encodes uppercase because the default APFS
// volume is case-insensitive, and excludes '.' so no key can produce a
// dotfile; both restrictions are inherited here.
constexpr char kStorageFilenamePrefix[] = "localStorage_";

bool isStorageSafeByte(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
           ch == '_' || ch == '-';
}

std::string encodeStorageKey(const std::string &key) {
    static const char hexDigits[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(key.size());
    for (char ch : key) {
        if (isStorageSafeByte(ch)) {
            encoded.push_back(ch);
        } else {
            auto byte = static_cast<unsigned char>(ch);
            encoded.push_back('%');
            encoded.push_back(hexDigits[byte >> 4]);
            encoded.push_back(hexDigits[byte & 0xf]);
        }
    }
    return encoded;
}

// Storage file → key; nullopt for any name encodeStorageKey() does not make,
// as the key it decodes to would not find the file.
std::optional<std::string> decodeStorageKey(const std::filesystem::path &file) {
    constexpr size_t prefixLength = sizeof(kStorageFilenamePrefix) - 1;
    auto filename = pathText(file.filename());
    if (!filename || !filename->starts_with(kStorageFilenamePrefix)) {
        return std::nullopt;
    }
    std::string encoded = filename->substr(prefixLength);
    std::string key;
    key.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); i++) {
        if (encoded[i] != '%') {
            key.push_back(encoded[i]);
            continue;
        }
        // A malformed escape decodes to some byte that encodes differently, so
        // the comparison below refuses it.
        auto digits = encoded.substr(i + 1, 2);
        unsigned int byte = 0;
        std::from_chars(digits.data(), digits.data() + digits.size(), byte, 16);
        key.push_back(static_cast<char>(byte));
        i += digits.size();
    }
    if (!isStrictUtf8(key) || encodeStorageKey(key) != encoded) {
        return std::nullopt;
    }
    return key;
}

// A write goes to a temp file renamed over the key file, so a host that stops
// mid-write leaves the old value whole. The leading dot keeps the temp name
// clear of the localStorage_ prefix: keys(), clear() and storage events skip
// it here and on macOS.
constexpr std::string_view kStorageTempPrefix = ".localStorage.";
constexpr std::string_view kStorageTempSuffix = ".tmp";
constexpr size_t kStorageTempIdDigits = 16;
// Younger temp files may be another process's write still in flight.
constexpr auto kStorageTempMaxAge = std::chrono::minutes(10);
// Windows refuses the rename while another process has the key file open at
// all, or holds the temp file without delete sharing, as a virus scanner does
// for a moment after close(). The wait blocks the key path, so it stays short.
constexpr int kStorageRenameRetries = 2;
constexpr auto kStorageRenameRetryDelay = std::chrono::milliseconds(10);

std::string storageTempName() {
    static constexpr char hexDigits[] = "0123456789abcdef";
    // libstdc++'s random_device throws when the system offers no entropy
    // source, and no exception may cross into QuickJS; the clock alone still
    // keeps processes apart.
    thread_local std::mt19937_64 generator = [] {
        uint32_t entropy = 0;
        try {
            entropy = std::random_device()();
        } catch (const std::exception &) {
        }
        auto ticks = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        std::seed_seq seeds{entropy, static_cast<uint32_t>(ticks),
                            static_cast<uint32_t>(ticks >> 32)};
        return std::mt19937_64(seeds);
    }();
    uint64_t id = generator();
    std::string name(kStorageTempPrefix);
    for (int shift = 60; shift >= 0; shift -= 4) {
        name.push_back(hexDigits[(id >> shift) & 0xf]);
    }
    name += kStorageTempSuffix;
    return name;
}

bool isStorageTempName(const std::filesystem::path &filename) {
    auto name = pathText(filename);
    if (!name ||
        name->size() != kStorageTempPrefix.size() + kStorageTempIdDigits +
                            kStorageTempSuffix.size() ||
        !name->starts_with(kStorageTempPrefix) ||
        !name->ends_with(kStorageTempSuffix)) {
        return false;
    }
    auto id = name->substr(kStorageTempPrefix.size(), kStorageTempIdDigits);
    return std::all_of(id.begin(), id.end(), [](char digit) {
        return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
    });
}

bool writeWholeFile(const std::filesystem::path &path,
                    const std::string &value) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << value;
    // A full disk may only surface when close() flushes.
    stream.close();
    return !stream.fail();
}

void removeStaleStorageTemps(const std::filesystem::path &root) {
    auto now = std::filesystem::file_time_type::clock::now();
    std::error_code errorCode;
    std::filesystem::directory_iterator file(root, errorCode);
    for (; !errorCode && file != std::filesystem::directory_iterator();
         file.increment(errorCode)) {
        if (!isStorageTempName(file->path().filename())) {
            continue;
        }
        std::error_code fileError;
        auto modified = std::filesystem::last_write_time(file->path(), fileError);
        if (fileError || now - modified < kStorageTempMaxAge) {
            continue;
        }
        if (std::filesystem::remove(file->path(), fileError)) {
            MACISHTYPE_INFO() << "localStorage: removed an interrupted write's "
                                 "temp file "
                              << file->path();
        }
    }
}

// Textual normalization of "/"-separated segments; rejects escapes above
// the root. Empty result is allowed (caller decides).
std::optional<std::string> normalizeRelativePath(const std::string &path) {
    std::vector<std::string> segments;
    std::stringstream stream(path);
    std::string segment;
    while (std::getline(stream, segment, '/')) {
        if (segment.empty() || segment == ".") {
            continue;
        }
        if (segment == "..") {
            if (segments.empty()) {
                return std::nullopt;
            }
            segments.pop_back();
            continue;
        }
        segments.push_back(segment);
    }
    std::string result;
    for (const auto &part : segments) {
        if (!result.empty()) {
            result += "/";
        }
        result += part;
    }
    return result;
}

} // namespace

// Loading --------------------------------------------------------------

std::unique_ptr<JsEngineHost> JsEngineHost::load(LoadParams params,
                                                std::string *error) {
    std::unique_ptr<JsEngineHost> host(new JsEngineHost(std::move(params)));
    if (!host->takeFailure(host->initialize(), error)) {
        return nullptr;
    }
    return host;
}

JsEngineHost::JsEngineHost(LoadParams params)
    : engineId_(std::move(params.engineId)),
      engineRoot_(std::move(params.engineRoot)),
      storageRoot_(std::move(params.storageRoot)),
      settingsValuesJson_(params.settingsValuesJson.empty()
                              ? "{}"
                              : std::move(params.settingsValuesJson)),
      manifest_(std::move(params.manifest)),
      languages_(std::move(params.languages)),
      menuStore_(std::move(params.menuStore)),
      toggleDelegates_(std::move(params.toggleDelegates)),
      intlCache_(params.intl), eventLoop_(params.eventLoop),
      loopLink_(std::make_shared<LoopLink>(params.eventLoop)) {
    associatedTablePath_ = associatedDictionaryPath(manifest_.intendedLanguage);
}

JsEngineHost::~JsEngineHost() {
    std::erase(coverageSubscribers(), this);
    // Async-fetch teardown, strictly before the JS context dies: cancel
    // pending event sources, then cut the workers off the loop, so a
    // completion closure already queued becomes a pure drop and none comes
    // after it. They are not waited for: one stuck on an unresponsive file
    // system must not hold up the loop. Every queued job is released here,
    // the in-flight batches' included: JS_FreeRuntime asserts that no object
    // outlives it.
    deferredDispatch_.reset();
    deferredSettle_.reset();
    reverseLookupReleaseTimer_.reset();
    {
        std::lock_guard lock(loopLink_->mutex);
        loopLink_->loop = nullptr;
    }
    if (ctx_ != nullptr) {
        for (WorkerLane *lane : {&statLane_, &readLane_}) {
            lane->pending.clear();
            lane->inFlight.clear();
        }
        staged_.clear();
        watchdog_.reset();
        JS_FreeValue(ctx_, makeResponse_);
        JS_FreeValue(ctx_, makeEvent_);
        JS_FreeValue(ctx_, setSettings_);
        JS_FreeValue(ctx_, dispatchGlobal_);
        JS_FreeValue(ctx_, dispatchStorageEvent_);
        JS_FreeValue(ctx_, updateCoverage_);
        for (auto &[id, instance] : instances_) {
            JS_FreeValue(ctx_, instance);
        }
        instances_.clear();
        JS_FreeValue(ctx_, engineClass_);
        JS_FreeContext(ctx_);
    }
    if (runtime_ != nullptr) {
        JS_FreeRuntime(runtime_);
    }
}

bool JsEngineHost::takeFailure(bool succeeded, std::string *error) {
    if (error != nullptr) {
        *error = succeeded ? std::string() : std::move(failure_);
    }
    failure_.clear();
    return succeeded;
}

bool JsEngineHost::fail(std::string reason, std::source_location where) {
    if (logEnabled(Logger::Level::Error)) {
        LogLine(Logger::Level::Error, where) << reason;
    }
    if (failure_.empty()) {
        failure_ = std::move(reason);
    }
    return false;
}

bool JsEngineHost::initialize() {
    std::error_code errorCode;
    canonicalRoot_ = std::filesystem::canonical(engineRoot_, errorCode);
    if (errorCode) {
        return fail("Cannot resolve engine root " + engineRoot_.string() +
                    ": " + errorCode.message());
    }
    auto manifestPath = pathText(canonicalRoot_ / "manifest.json");
    if (!manifestPath) {
        return fail("The engine folder's path is not valid Unicode");
    }
    loadedFilePaths_.insert(std::move(*manifestPath));
    if (storageRoot_.empty()) {
        storageRoot_ = canonicalRoot_ / "_storage";
        storageInEngineFolder_ = true;
    }

    runtime_ = JS_NewRuntime();
    ctx_ = JS_NewContext(runtime_);
    JS_SetContextOpaque(ctx_, this);
    watchdog_ = std::make_unique<Watchdog>(
        ctx_, kRuntimeMemoryLimit, [this](std::chrono::seconds limit) {
            fail("Watchdog: terminating " + engineId_ + " after " +
                 std::to_string(limit.count()) + "s");
        });
    JS_SetHostPromiseRejectionTracker(runtime_,
                                      &JsEngineHost::rejectionTracker, this);
    JS_SetModuleLoaderFunc(runtime_, &JsEngineHost::moduleNormalize,
                           &JsEngineHost::moduleLoad, this);

    // The platform supplies "MacishType/<ver> (<tokens>) <host>/<ver>";
    // core appends the interpreter token, which only it knows.
    userAgent_ = hostServices().platform->userAgentPrefix() +
                 " quickjs-ng/" + JS_GetVersion();

    // Manifest-declared candidate window fields become the read fallback
    // for the manifest.candidateWindow proxy.
    if (!manifest_.candidateWindowJson.empty()) {
        Qjs::Value declared(
            ctx_, JS_ParseJSON(ctx_, manifest_.candidateWindowJson.c_str(),
                               manifest_.candidateWindowJson.size(),
                               "manifest.candidateWindow"));
        if (JS_IsObject(declared.get())) {
            for (const auto &[field, type] : candidateWindowFieldTypes()) {
                (void)type;
                Qjs::Value value(
                    ctx_,
                    JS_GetPropertyStr(ctx_, declared.get(), field.c_str()));
                if (!value.isUndefined() && !value.isException()) {
                    setCandidateWindowField(field, value.get());
                }
            }
            // Manifest declarations belong to the fallback layer, not the
            // engine-write overlay.
            manifestCandidateWindow_ = std::move(engineCandidateWindow_);
            engineCandidateWindow_.clear();
        }
    }
    registerBridgeGlobals();

    ResourceLocator *resources = hostServices().resources;
    auto glue = resources->locateRuntimeScript("hostglue.js");
    auto runtimeJs = resources->locateRuntimeScript("globals.js");
    if (glue.empty() || runtimeJs.empty()) {
        return fail("Shared runtime scripts not found (hostglue.js / "
                    "globals.js); is the host fully installed?");
    }
    if (!evaluateScript(glue, "hostglue.js") ||
        !evaluateScript(runtimeJs, "globals.js")) {
        return false;
    }
    if (!takeRuntimeHook("hostglue.js", "__MacishTypeHost_makeEvent",
                         makeEvent_) ||
        !takeRuntimeHook("hostglue.js", "__MacishTypeHost_makeResponse",
                         makeResponse_) ||
        !takeRuntimeHook("globals.js", "__MacishType_setSettings",
                         setSettings_) ||
        !takeRuntimeHook("globals.js", "__MacishType_dispatchGlobal",
                         dispatchGlobal_) ||
        !takeRuntimeHook("globals.js", "__MacishType_dispatchStorageEvent",
                         dispatchStorageEvent_)) {
        return false;
    }
    if (!pushSettings(settingsValuesJson_) || !injectModules()) {
        return false;
    }
    // Wedged between the two: conditions may reference settings.<key>, and
    // engines read manifest.menu while their entry module evaluates.
    seedMenuValues();
    // Warm at load so ICU's character-break data is paid here, not on the
    // first keystroke.
    if (!warmGraphemeSegmenter(intlCache())) {
        return fail("ICU grapheme segmentation unavailable; "
                    "is the ICU data bundle installed?");
    }
    if (!evaluateEntryModule()) {
        return false;
    }
    MACISHTYPE_INFO() << "Engine loaded: " << engineId_;
    return true;
}

bool JsEngineHost::evaluateScript(const std::filesystem::path &path,
                                  const char *scriptName) {
    auto content = readFileBytes(path);
    if (!content) {
        return fail("Cannot read " + path.string());
    }
    Entry entry(*this);
    Qjs::Value result(ctx_, JS_Eval(ctx_, content->c_str(), content->size(),
                                    scriptName, JS_EVAL_TYPE_GLOBAL));
    if (result.isException()) {
        return fail(std::string(scriptName) + " failed: " +
                    takeExceptionText());
    }
    return true;
}

bool JsEngineHost::takeRuntimeHook(const char *script, const char *name,
                                   JSValue &hook) {
    Qjs::Value global(ctx_, JS_GetGlobalObject(ctx_));
    Qjs::Value function(ctx_, JS_GetPropertyStr(ctx_, global.get(), name));
    if (!function.isFunction()) {
        return fail(std::string(script) + " did not define " + name);
    }
    JS_FreeValue(ctx_, hook);
    hook = function.release();
    return true;
}

bool JsEngineHost::pushSettings(const std::string &valuesJson) {
    Entry entry(*this);
    Qjs::Value values(ctx_, JS_ParseJSON(ctx_, valuesJson.c_str(),
                                         valuesJson.size(), "settings"));
    if (values.isException()) {
        return fail("Invalid settings values: " + takeExceptionText());
    }
    JSValue argument = values.get();
    Qjs::Value result(
        ctx_, JS_Call(ctx_, setSettings_, JS_UNDEFINED, 1, &argument));
    if (result.isException()) {
        return fail("Settings push failed: " + takeExceptionText());
    }
    // Refresh the snapshot menu conditions resolve `settings.<key>` against.
    settingsValues_.clear();
    JsonValue snapshot = Qjs::toJsonValue(ctx_, values.get());
    if (auto *entries =
            std::get_if<std::vector<std::pair<std::string, JsonValue>>>(
                &snapshot.data)) {
        for (auto &[key, value] : *entries) {
            settingsValues_.emplace(std::move(key), std::move(value));
        }
    }
    return true;
}

void JsEngineHost::seedMenuValues() {
    for (const auto &item : manifest_.menuItems) {
        if (item.divider) {
            continue;
        }
        bool value = item.defaultValue;
        if (auto found = menuStore_.initial.find(item.key);
            found != menuStore_.initial.end()) {
            value = found->second;
        }
        menuValues_.emplace_back(item.key, value);
    }
    // Stale keys pruned or new items defaulted: give the store one shot at
    // rewriting itself, mirroring the macOS seeding.
    std::map<std::string, bool> seeded(menuValues_.begin(), menuValues_.end());
    if (seeded != menuStore_.initial) {
        notifyMenuStore();
    }
}

bool *JsEngineHost::findMenuValue(const std::string &key) {
    for (auto &[existingKey, value] : menuValues_) {
        if (existingKey == key) {
            return &value;
        }
    }
    return nullptr;
}

std::optional<bool> JsEngineHost::menuValue(const std::string &key) const {
    for (const auto &[existingKey, value] : menuValues_) {
        if (existingKey == key) {
            return value;
        }
    }
    return std::nullopt;
}

std::map<std::string, JsonValue> JsEngineHost::menuConditionValues() const {
    std::map<std::string, JsonValue> values;
    for (const auto &[key, value] : menuValues_) {
        values.emplace(key, JsonValue{value});
    }
    for (const auto &[key, value] : settingsValues_) {
        values.emplace("settings." + key, value);
    }
    return values;
}

std::vector<JsEngineHost::ResolvedMenuItem> JsEngineHost::resolvedMenu() const {
    std::vector<ResolvedMenuItem> items;
    const auto conditionValues = menuConditionValues();
    for (size_t index = 0; index < manifest_.menuItems.size(); index++) {
        const auto &item = manifest_.menuItems[index];
        if (item.hiddenWhen &&
            evaluateCondition(*item.hiddenWhen, conditionValues)) {
            continue;
        }
        ResolvedMenuItem resolved;
        resolved.index = index;
        resolved.divider = item.divider;
        if (!item.divider) {
            resolved.key = item.key;
            resolved.label = item.label;
            resolved.value = menuValue(item.key).value_or(item.defaultValue);
            resolved.disabled =
                item.disabledWhen &&
                evaluateCondition(*item.disabledWhen, conditionValues);
        }
        items.push_back(std::move(resolved));
    }
    return items;
}

bool JsEngineHost::flipMenuValue(const std::string &key) {
    bool *value = findMenuValue(key);
    if (value == nullptr) {
        MACISHTYPE_NOTICE() << "[" << engineId_
                            << "] menu flip ignored, undeclared key: " << key;
        return false;
    }
    // The disabled gate is contract semantics, not UI polish: a stale
    // surface can still deliver the click.
    const auto conditionValues = menuConditionValues();
    for (const auto &item : manifest_.menuItems) {
        if (!item.divider && item.key == key && item.disabledWhen &&
            evaluateCondition(*item.disabledWhen, conditionValues)) {
            return false;
        }
    }
    *value = !*value;
    notifyMenuStore();
    dispatchMenuChange();
    return true;
}

void JsEngineHost::notifyMenuStore() {
    if (menuStore_.onChange) {
        menuStore_.onChange(menuValues_);
    }
}

void JsEngineHost::dispatchMenuChange() {
    // Arm the watchdog and drain microtasks on unwind, like every other
    // host->JS entry point; a menuchange listener is arbitrary engine code.
    // The payload carries no key: engines read manifest.menu instead.
    Entry entry(*this);
    JSValue event = JS_NewObject(ctx_);
    JS_SetPropertyStr(ctx_, event, "type", JS_NewString(ctx_, "menuchange"));
    Qjs::Value result(
        ctx_, JS_Call(ctx_, dispatchGlobal_, JS_UNDEFINED, 1, &event));
    JS_FreeValue(ctx_, event);
    if (result.isException()) {
        logException("[" + engineId_ + "] menuchange dispatch failed");
    }
}

void JsEngineHost::updateSettings(const std::string &valuesJson) {
    if (valuesJson.empty() || valuesJson == settingsValuesJson_) {
        return;
    }
    if (pushSettings(valuesJson)) {
        settingsValuesJson_ = valuesJson;
    }
}

namespace {
// The modules answered from tables copied into the runtime: the data files
// backing each, and whether its values are numeric (which also picks the miss
// value the runtime answers with). Listed rather than derived from the module
// name, since a module may need more than one file. File base names match the
// macOS host's bundle resources.
struct ModuleSpec {
    std::string_view name;
    std::vector<std::string_view> tables;
    bool numericValues;
};

const ModuleSpec *moduleSpecFor(const std::string &name) {
    static const std::vector<ModuleSpec> specs = {
        {"symbolNames", {"SymbolNames"}, false},
        {"wordFrequency", {"WordFrequency"}, true},
    };
    for (const auto &spec : specs) {
        if (spec.name == name) {
            return &spec;
        }
    }
    return nullptr;
}
} // namespace

bool JsEngineHost::injectModules() {
    if (manifest_.enabledModules.empty()) {
        return true;
    }
    Entry entry(*this);
    for (const auto &moduleName : manifest_.enabledModules) {
        // The globals.js hook that builds the view, and what the view answers
        // from. Only setModuleData reads the miss value.
        const char *hookName = "__MacishType_setModuleData";
        Qjs::Value source;
        Qjs::Value missValue;
        if (moduleName == "fontCoverage") {
            hookName = "__MacishType_setCoverageModule";
            // Platform-provided coverage when installed; otherwise the
            // full-coverage bitmap, which disables candidate filtering.
            FontCoverageProvider *provider = hostServices().fontCoverage;
            const std::string &coverage = provider != nullptr
                                              ? provider->coverageBitmapBase64()
                                              : fullCoverageBitmapBase64();
            source = Qjs::Value(ctx_, JS_NewStringLen(ctx_, coverage.data(),
                                                      coverage.size()));
            if (provider != nullptr) {
                if (!takeRuntimeHook("globals.js",
                                     "__MacishType_updateCoverageModule",
                                     updateCoverage_)) {
                    return false;
                }
                coverageSubscribers().push_back(this);
            }
        } else if (moduleName == "associatedWords") {
            hookName = "__MacishType_setLookupModule";
            if (associatedTablePath_.empty() &&
                !manifest_.intendedLanguage.empty()) {
                MACISHTYPE_INFO() << "No AssociatedDictionary table for "
                                  << manifest_.intendedLanguage
                                  << "; those keys answer with the module's "
                                     "miss value (install the prepared data "
                                     "tables)";
            }
            associatedWords_ =
                AssociatedDictionary::acquire(associatedTablePath_);
            source = Qjs::Value(ctx_,
                                JS_NewCFunction(ctx_, nativeAssociatedWords,
                                                "associatedWords", 1));
        } else {
            // A module the host does not back (unknown name, or no table
            // installed) injects an empty view, so it answers with its miss
            // value.
            source = Qjs::Value(ctx_, JS_NewObject(ctx_));
            if (const ModuleSpec *spec = moduleSpecFor(moduleName)) {
                for (std::string_view fileBase : spec->tables) {
                    loadModuleTable(source.get(), std::string(fileBase),
                                    spec->numericValues);
                }
                if (spec->numericValues) {
                    missValue = Qjs::Value(ctx_, JS_NewInt32(ctx_, 0));
                }
            }
        }
        JSValue hookValue = JS_UNDEFINED;
        if (!takeRuntimeHook("globals.js", hookName, hookValue)) {
            return false;
        }
        Qjs::Value hook(ctx_, hookValue);
        Qjs::Value name(ctx_, JS_NewString(ctx_, moduleName.c_str()));
        JSValue arguments[3] = {name.get(), source.get(), missValue.get()};
        Qjs::Value result(
            ctx_, JS_Call(ctx_, hook.get(), JS_UNDEFINED, 3, arguments));
        if (result.isException()) {
            return fail("Module injection failed for " + moduleName + ": " +
                        takeExceptionText());
        }
    }
    return true;
}

void JsEngineHost::notifyFontCoverageChanged() {
    FontCoverageProvider *provider = hostServices().fontCoverage;
    if (provider == nullptr) {
        return;
    }
    // A copy: a fontcoveragechange listener runs engine code between calls.
    std::vector<JsEngineHost *> &live = coverageSubscribers();
    auto subscribers = live;
    for (JsEngineHost *host : subscribers) {
        if (std::ranges::find(live, host) != live.end()) {
            host->pushFontCoverage(provider->coverageBitmapBase64());
        }
    }
}

void JsEngineHost::pushFontCoverage(const std::string &coverage) {
    // A fontcoveragechange listener is arbitrary engine code.
    Entry entry(*this);
    Qjs::Value name(ctx_, JS_NewString(ctx_, "fontCoverage"));
    Qjs::Value bitmap(
        ctx_, JS_NewStringLen(ctx_, coverage.data(), coverage.size()));
    JSValue arguments[2] = {name.get(), bitmap.get()};
    Qjs::Value result(
        ctx_, JS_Call(ctx_, updateCoverage_, JS_UNDEFINED, 2, arguments));
    if (result.isException()) {
        logException("[" + engineId_ + "] fontcoveragechange dispatch failed");
    }
}

// Merges the platform-installed per-language <fileBase>.<language>.txt into
// `table` (rows as forEachTableLine reads them). A missing file adds nothing,
// which reads as a miss for every key it would have supplied.
void JsEngineHost::loadModuleTable(JSValue table, const std::string &fileBase,
                                   bool numericValues) {
    if (manifest_.intendedLanguage.empty()) {
        return;
    }
    auto path = hostServices().resources->locateDataTable(
        fileBase, manifest_.intendedLanguage);
    if (path.empty()) {
        MACISHTYPE_INFO() << "No " << fileBase << " table for "
                          << manifest_.intendedLanguage
                          << "; those keys answer with the module's miss "
                             "value (install the prepared data tables)";
        return;
    }
    size_t count = 0;
    bool read = forEachTableLine(
        path, [&](std::string_view key, std::string_view value) {
            if (key.empty()) {
                return;
            }
            JSValue entry;
            if (numericValues) {
                // The whole value must be a decimal integer, either sign
                // included; from_chars takes '-' but not '+'.
                if (value.starts_with('+') && !value.starts_with("+-")) {
                    value.remove_prefix(1);
                }
                const char *end = value.data() + value.size();
                int64_t number = 0;
                auto parsed = std::from_chars(value.data(), end, number);
                if (parsed.ec != std::errc() || parsed.ptr != end) {
                    return;
                }
                entry = JS_NewInt64(ctx_, number);
            } else {
                entry = JS_NewStringLen(ctx_, value.data(), value.size());
            }
            // Assignment would run the inherited "__proto__" setter instead
            // of storing an entry.
            JS_DefinePropertyValueStr(ctx_, table, std::string(key).c_str(),
                                      entry, JS_PROP_C_W_E);
            count++;
        });
    if (!read) {
        MACISHTYPE_FAULT() << fileBase << " table could not be read: "
                           << path.string();
        return;
    }
    MACISHTYPE_INFO() << fileBase << "." << manifest_.intendedLanguage << ": "
                      << count << " entries";
}

bool associatedDictionaryAvailable(const std::string &intendedLanguage) {
    return !associatedDictionaryPath(intendedLanguage).empty();
}

void JsEngineHost::setAssociatedModeEnabled(bool enabled) {
    associatedModeEnabled_ = enabled;
    if (!enabled) {
        associatedDictionary_.reset();
        return;
    }
    if (!associatedDictionary_) {
        associatedDictionary_ = AssociatedDictionary::acquire(associatedTablePath_);
    }
}

std::vector<std::string>
JsEngineHost::associatedFollowups(const std::string &heldChar) {
    return associatedDictionary_.followups(intlCache(), heldChar);
}

bool JsEngineHost::evaluateEntryModule() {
    auto resolved = resolveEnginePath("./" + manifest_.entry);
    if (auto *error = std::get_if<PathError>(&resolved)) {
        return fail("Entry module: " + error->message);
    }
    auto &entryPath = std::get<ResolvedPath>(resolved);
    auto content = readFileBytes(entryPath.fileSystemPath);
    if (!content) {
        return fail("Cannot read entry module " +
                    entryPath.fileSystemPath.string());
    }
    loadedFilePaths_.insert(entryPath.fileSystemPath.string());

    Entry entry(*this, Budget::Load);
    // COMPILE_ONLY still resolves the module's imports, so the whole static
    // import graph loads within this scope.
    JSValue compiledModule;
    {
        StaticImportScope staticImports(*this);
        compiledModule =
            JS_Eval(ctx_, content->c_str(), content->size(),
                    entryPath.url.c_str(),
                    JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    }
    Qjs::Value compiled(ctx_, compiledModule);
    if (compiled.isException()) {
        return fail("Entry module compile failed: " +
                    takeExceptionText());
    }
    auto *module =
        static_cast<JSModuleDef *>(JS_VALUE_GET_PTR(compiled.get()));
    Qjs::Value meta(ctx_, JS_GetImportMeta(ctx_, module));
    if (JS_IsObject(meta.get())) {
        JS_DefinePropertyValueStr(ctx_, meta.get(), "url",
                                  JS_NewString(ctx_, entryPath.url.c_str()),
                                  JS_PROP_C_W_E);
    }

    Qjs::Value evaluation(ctx_, JS_EvalFunction(ctx_, compiled.release()));
    if (evaluation.isException()) {
        return fail("Entry module threw: " + takeExceptionText());
    }
    drainJobs();

    if (JS_IsPromise(evaluation.get())) {
        switch (JS_PromiseState(ctx_, evaluation.get())) {
        case JS_PROMISE_FULFILLED:
            break;
        case JS_PROMISE_REJECTED: {
            // Reported below as the load failure, so the rejection tracker
            // must not report it again as unhandled.
            JS_PromiseMarkAsHandled(ctx_, evaluation.get());
            Qjs::Value reason(ctx_,
                              JS_PromiseResult(ctx_, evaluation.get()));
            return fail("Entry module rejected: " + errorText(reason.get()));
        }
        default:
            if (watchdog_->timedOut()) {
                return fail("Entry module timed out");
            }
            // A top-level await on a fetch: its read settles on a later
            // loop turn, long after the load has to hand over the class.
            return fail("Entry module did not settle synchronously; "
                        "top-level await is not supported, use .then(...) "
                        "chains instead");
        }
    }

    Qjs::Value moduleNamespace(ctx_, JS_GetModuleNamespace(ctx_, module));
    if (moduleNamespace.isException()) {
        return fail("Cannot access entry module namespace: " +
                    takeExceptionText());
    }
    Qjs::Value defaultExport(
        ctx_, JS_GetPropertyStr(ctx_, moduleNamespace.get(), "default"));
    if (!defaultExport.isFunction()) {
        return fail("Entry module has no constructible default export");
    }
    engineClass_ = defaultExport.release();
    return true;
}

// Instances ------------------------------------------------------------

uint64_t JsEngineHost::createInstance(std::string *error) {
    // Whatever failed since load (a settings push, a hook's watchdog) is not
    // this construction's reason.
    failure_.clear();
    if (constructorTimedOut_) {
        if (error != nullptr) {
            *error = "Engine constructor timed out earlier, not run again";
        }
        return 0;
    }
    Qjs::Value instance;
    {
        // Scoped so the microtasks the constructor queued drain inside its
        // watchdog window, before the outcome is judged.
        Entry entry(*this);
        instance = Qjs::Value(
            ctx_, JS_CallConstructor(ctx_, engineClass_, 0, nullptr));
        if (instance.isException()) {
            fail("Engine constructor threw: " + takeExceptionText());
        }
    }
    if (watchdog_->timedOut()) {
        constructorTimedOut_ = true;
        MACISHTYPE_ERROR() << "Engine constructor timed out, not running it "
                              "again until the engine reloads: "
                           << engineId_;
    }
    if (!takeFailure(!instance.isException() && !watchdog_->timedOut(),
                     error)) {
        return 0;
    }
    uint64_t instanceId = nextInstanceId_++;
    instances_.emplace(instanceId, instance.release());
    return instanceId;
}

void JsEngineHost::destroyInstance(uint64_t instanceId) {
    auto found = instances_.find(instanceId);
    if (found == instances_.end()) {
        return;
    }
    JS_FreeValue(ctx_, found->second);
    instances_.erase(found);
}

std::optional<bool> JsEngineHost::invokeHook(uint64_t instanceId,
                                             const char *method,
                                             JSValue argument) {
    Qjs::Value argumentGuard(ctx_, argument);
    if (JS_IsException(argument)) {
        return std::nullopt;
    }
    auto found = instances_.find(instanceId);
    if (found == instances_.end()) {
        return std::nullopt;
    }
    // Declared ahead of the entry so it unwinds after ~Entry: the
    // microtasks the call queued still run with its event current.
    struct HookEventScope {
        JsEngineHost &host;
        JSValue previous;
        ~HookEventScope() { host.hookEvent_ = previous; }
    } hookEventScope{*this, hookEvent_};
    hookEvent_ = argumentGuard.get();
    Entry entry(*this);
    Qjs::Value hook = Qjs::property(ctx_, found->second, method);
    if (!hook.isFunction()) {
        return std::nullopt;
    }
    int argc = JS_IsUndefined(argumentGuard.get()) ? 0 : 1;
    JSValue argv = argumentGuard.get();
    Qjs::Value result(
        ctx_, JS_Call(ctx_, hook.get(), found->second, argc, &argv));
    if (result.isException()) {
        logException(engineId_ + "." + method + " threw");
        return std::nullopt;
    }
    return JS_ToBool(ctx_, result.get()) == 1;
}

JSValue JsEngineHost::makeEvent(const EventStaging &staging,
                                const WebKeyEvent *web,
                                const ActionCandidate *candidate,
                                int absoluteIndex,
                                const CandidateWindowConfig &window) {
    // Setters the engine defines on Object.prototype run as the event is
    // built. What they queue waits for the hook's own entry.
    Watch watch(*this);
    const Watchdog::Mark mark(*watchdog_);
    Qjs::Value data(ctx_, buildEventData(ctx_, staging, web, candidate,
                                         absoluteIndex, window));
    JSValue event = JS_EXCEPTION;
    if (!mark.interrupted()) {
        JSValue argument = data.get();
        event = JS_Call(ctx_, makeEvent_, JS_UNDEFINED, 1, &argument);
    }
    if (JS_IsException(event)) {
        logException(engineId_ + ": event construction failed");
    }
    return event;
}

// Reverse lookup ---------------------------------------------------------

uint64_t JsEngineHost::prepareReverseLookup(std::function<void(bool)> onReady) {
    const uint64_t token = ++reverseLookupToken_;
    // Waiters exist exactly while a prepare is in flight.
    const bool joining = !reverseLookupWaiters_.empty();
    reverseLookupWaiters_.emplace(token, std::move(onReady));
    // A fresh lookup cancels any pending idle release of the index.
    reverseLookupReleaseTimer_.reset();
    if (joining) {
        return token;
    }
    const uint64_t cycle = ++reverseLookupCycle_;
    Entry entry(*this);
    Qjs::Value method =
        Qjs::property(ctx_, engineClass_, "prepareReverseLookup");
    if (!method.isFunction()) {
        settleReverseLookup(cycle, true); // absent => ready
        return token;
    }
    reverseLookupPrepared_ = true;
    Qjs::Value result(
        ctx_, JS_Call(ctx_, method.get(), engineClass_, 0, nullptr));
    if (result.isException()) {
        logException(engineId_ + ".prepareReverseLookup threw");
        settleReverseLookup(cycle, false);
        return token;
    }
    if (!JS_IsPromise(result.get())) {
        settleReverseLookup(cycle, true); // synchronous => ready
        return token;
    }
    // Attach C++ reactions carrying the cycle (onResolve magic 1, onReject
    // magic 0). A synchronously-settled promise runs them during this Entry's
    // drainJobs (before we return); a pending one settles on a later turn.
    Qjs::Value cycleValue(ctx_, JS_NewInt64(ctx_, static_cast<int64_t>(cycle)));
    JSValueConst data = cycleValue.get();
    Qjs::Value onResolve(
        ctx_, JS_NewCFunctionData(ctx_, reverseLookupReaction, 1, 1, 1, &data));
    Qjs::Value onReject(
        ctx_, JS_NewCFunctionData(ctx_, reverseLookupReaction, 1, 0, 1, &data));
    Qjs::Value thenFn(ctx_, JS_GetPropertyStr(ctx_, result.get(), "then"));
    if (!thenFn.isFunction()) {
        settleReverseLookup(cycle, true);
        return token;
    }
    JSValue args[2] = {onResolve.get(), onReject.get()};
    Qjs::Value chained(
        ctx_, JS_Call(ctx_, thenFn.get(), result.get(), 2, args));
    if (chained.isException()) {
        logException(engineId_ + ": prepareReverseLookup .then failed");
        settleReverseLookup(cycle, false);
    }
    return token;
}

void JsEngineHost::settleReverseLookup(uint64_t cycle, bool ready) {
    // Nobody waiting: the prepare was abandoned (its waiters canceled, or the
    // index released under it), and a later one has its own cycle.
    if (cycle != reverseLookupCycle_ || reverseLookupWaiters_.empty()) {
        return;
    }
    // Taken first: a waiter may prepare again, which waits on a new cycle.
    auto waiters = std::exchange(reverseLookupWaiters_, {});
    for (auto &[token, callback] : waiters) {
        callback(ready);
    }
}

void JsEngineHost::cancelReverseLookupWait(uint64_t token) {
    reverseLookupWaiters_.erase(token);
}

std::vector<JsEngineHost::ReverseCode>
JsEngineHost::reverseLookup(const std::string &character) {
    std::vector<ReverseCode> codes;
    Entry entry(*this);
    // A waiter makes its lookups from inside the entry that settled the
    // prepare, one after another.
    watchdog_->beginScript();
    Qjs::Value method = Qjs::property(ctx_, engineClass_, "reverseLookup");
    if (!method.isFunction()) {
        return codes;
    }
    Qjs::Value arg(
        ctx_, JS_NewStringLen(ctx_, character.c_str(), character.size()));
    JSValue argv = arg.get();
    Qjs::Value result(
        ctx_, JS_Call(ctx_, method.get(), engineClass_, 1, &argv));
    if (result.isException()) {
        logException(engineId_ + ".reverseLookup threw");
        return codes;
    }
    uint32_t limit = std::min(Qjs::arrayLength(ctx_, result.get()),
                              kReverseLookupMaxMarshaledCodes);
    // A code read that the time limit interrupted reads as absent, and so
    // would every one after it.
    const Watchdog::Mark mark(*watchdog_);
    for (uint32_t i = 0; i < limit && !mark.interrupted(); i++) {
        Qjs::Value item = Qjs::element(ctx_, result.get(), i);
        ReverseCode code;
        if (JS_IsObject(item.get())) {
            code.code = Qjs::textProperty(ctx_, item.get(), "code");
            code.annotation =
                Qjs::textProperty(ctx_, item.get(), "annotation");
        } else {
            code.code = Qjs::optionalText(ctx_, item.get());
        }
        // Unlike a candidate, a code holds no index in place, so an empty
        // one is dropped rather than kept as a blank.
        if (!code.code.empty()) {
            codes.push_back(std::move(code));
        }
    }
    if (mark.interrupted()) {
        codes.clear();
    }
    return codes;
}

void JsEngineHost::releaseReverseLookup() {
    if (!reverseLookupPrepared_) {
        return;
    }
    reverseLookupPrepared_ = false;
    // A prepare still in flight is abandoned, and its waiters hear that the
    // index is not ready.
    auto waiters = std::exchange(reverseLookupWaiters_, {});
    {
        Entry entry(*this);
        Qjs::Value method =
            Qjs::property(ctx_, engineClass_, "endReverseLookup");
        if (method.isFunction()) {
            Qjs::Value result(
                ctx_, JS_Call(ctx_, method.get(), engineClass_, 0, nullptr));
            if (result.isException()) {
                logException(engineId_ + ".endReverseLookup threw");
            }
        }
    }
    for (auto &[token, callback] : waiters) {
        callback(false);
    }
#ifdef __GLIBC__
    // glibc keeps the index's many small freed blocks, tens of megabytes for
    // a large table, unless asked to return them to the system.
    malloc_trim(0);
#endif
}

JSValue JsEngineHost::reverseLookupReaction(JSContext *ctx,
                                            JSValueConst thisVal, int argc,
                                            JSValueConst *argv, int magic,
                                            JSValueConst *funcData) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    const bool resolved = magic != 0;
    if (!resolved) {
        MACISHTYPE_ERROR() << host->engineId_
                           << ".prepareReverseLookup rejected: "
                           << host->errorText(argc > 0 ? argv[0]
                                                       : JS_UNDEFINED);
    }
    int64_t cycle = 0;
    JS_ToInt64(ctx, &cycle, funcData[0]);
    host->settleReverseLookup(static_cast<uint64_t>(cycle), resolved);
    return JS_UNDEFINED;
}

bool JsEngineHost::instanceHasHook(uint64_t instanceId, const char *method) {
    auto found = instances_.find(instanceId);
    if (found == instances_.end()) {
        return false;
    }
    Watch watch(*this);
    Qjs::Value hook = Qjs::property(ctx_, found->second, method);
    return hook.isFunction();
}

// Watchdog, jobs, rejections --------------------------------------------

JsEngineHost::Watch::Watch(JsEngineHost &host, Budget budget) : host_(host) {
    if (host_.callDepth_++ == 0) {
        host_.watchdog_->arm(budget == Budget::Load ? kLoadWatchdogTimeout
                                                    : kWatchdogTimeout);
        host_.interruptionLogged_ = false;
        host_.interruptionRejected_ = false;
    }
}

JsEngineHost::Watch::~Watch() {
    if (--host_.callDepth_ == 0) {
        host_.watchdog_->disarm();
    }
}

JsEngineHost::Entry::~Entry() {
    if (host_.callDepth_ == 1) {
        host_.drainJobs();
        host_.reportRejections();
    }
}

std::string JsEngineHost::errorText(JSValueConst error) {
    // Rendering an error runs script: its stack is a getter.
    Watchdog::Reprieve reprieve(*watchdog_);
    return Qjs::errorText(ctx_, error);
}

std::string JsEngineHost::takeExceptionText() {
    Qjs::Value exception(ctx_, JS_GetException(ctx_));
    return errorText(exception.get());
}

void JsEngineHost::logException(const std::string &what,
                                std::source_location where) {
    Qjs::Value exception(ctx_, JS_GetException(ctx_));
    if (!repeatsInterruption(exception.get(), interruptionLogged_) &&
        logEnabled(Logger::Level::Error)) {
        LogLine(Logger::Level::Error, where)
            << what << ": " << errorText(exception.get());
    }
}

bool JsEngineHost::repeatsInterruption(JSValueConst error, bool &seen) {
    return watchdog_->timedOut() && JS_IsUncatchableError(error) &&
           std::exchange(seen, true);
}

void JsEngineHost::drainJobs() {
    for (;;) {
        watchdog_->beginScript();
        JSContext *jobCtx = nullptr;
        int status = JS_ExecutePendingJob(runtime_, &jobCtx);
        if (status == 0) {
            break;
        }
        if (status < 0 && jobCtx != nullptr) {
            logException("Microtask threw");
        }
    }
}

void JsEngineHost::rejectionTracker(JSContext *ctx, JSValueConst promise,
                                    JSValueConst reason, bool isHandled,
                                    void *opaque) {
    (void)ctx;
    auto *host = static_cast<JsEngineHost *>(opaque);
    void *key = JS_VALUE_GET_PTR(promise);
    if (isHandled) {
        host->pendingRejections_.erase(key);
        return;
    }
    if (!host->repeatsInterruption(reason, host->interruptionRejected_)) {
        host->pendingRejections_[key] = host->errorText(reason);
    }
}

// Async fetch pipeline ---------------------------------------------------
//
// The contract's shape, and the macOS host's: fetch() checks the path's form
// at once (a malformed path rejects at call time) and settles once a stat
// on the worker thread confirms a regular file inside the engine folder,
// with a Response that holds no bytes. Each body method reads the file
// afresh on a second worker, and the read settles — where the engine's
// .then/JSON.parse runs — on a later main-loop turn of its own. Only the
// file system work is off-thread. The bytes read wait for that turn outside
// the JS heap, so kFetchReadBudget bounds them.
//
// Each job goes through its lane's pending and inFlight (back to pending
// when the budget holds a read back), then to staged_ when it succeeded or
// straight to its settle when it failed — so it is settled exactly once;
// its resolve/reject free themselves.

void JsEngineHost::incrementActive() {
    // Reuse within the idle window keeps the reverse index (cheap re-lookup).
    reverseLookupReleaseTimer_.reset();
    ++activeCount_;
}

void JsEngineHost::decrementActive() {
    --activeCount_;
    if (activeCount_ <= 0) {
        // Release the host-scoped reverse index after an idle grace period, so
        // brief focus/window switches don't churn a rebuild.
        if (reverseLookupPrepared_ && eventLoop_ != nullptr) {
            reverseLookupReleaseTimer_ = eventLoop_->postDelayed(
                std::chrono::microseconds(reverseLookupIdleReleaseMicros()),
                [this]() {
                    if (activeCount_ <= 0) {
                        releaseReverseLookup();
                    }
                    reverseLookupReleaseTimer_.reset();
                });
        }
    }
}

bool JsEngineHost::hasPendingWork() const {
    return eventLoop_ != nullptr &&
           (!statLane_.idle() || !readLane_.idle() || !staged_.empty() ||
            recheckOut_->load());
}

std::string JsEngineHost::failurePrefix(FileJobKind kind) {
    return kind == FileJobKind::Stat ? "fetch: " : "Body read failed: ";
}

void JsEngineHost::queueFileJob(FileJobKind kind, std::string input,
                                JSValueConst resolve, JSValueConst reject) {
    auto parsed = parseEnginePath(input);
    if (auto *pathError = std::get_if<PathError>(&parsed)) {
        rejectFetch(ctx_, reject, failurePrefix(kind) + pathError->message);
        return;
    }
    auto &path = std::get<EnginePath>(parsed);
    FileJob job;
    job.request = {kind, std::move(path.target), std::move(input)};
    job.url = std::move(path.url);
    job.resolve = Qjs::Value(ctx_, JS_DupValue(ctx_, resolve));
    job.reject = Qjs::Value(ctx_, JS_DupValue(ctx_, reject));
    (kind == FileJobKind::Stat ? statLane_ : readLane_)
        .pending.push_back(std::move(job));
    scheduleDispatch();
}

void JsEngineHost::scheduleDispatch() {
    if (deferredDispatch_ || eventLoop_ == nullptr) {
        return;
    }
    // Once the running JS returns, so the jobs it makes go out together.
    deferredDispatch_ = eventLoop_->postDeferred([this]() {
        deferredDispatch_.reset();
        dispatchToWorker(statLane_);
        dispatchToWorker(readLane_);
    });
}

JsEngineHost::FileOutcome
JsEngineHost::performFileRequest(const std::filesystem::path &root,
                                 const FileRequest &request, uintmax_t room,
                                 FetchInterest &interest) {
    FileOutcome outcome;
    // Every job stats first; for a read that is a second look, since the
    // file may have changed after its fetch().
    auto resolved = statEnginePath(root, request.target, request.input);
    if (auto *error = std::get_if<PathError>(&resolved)) {
        outcome.failure = failurePrefix(request.kind) + error->message;
        // Any of these can pass once the folder changes, a symlink out of it
        // included.
        if (request.kind == FileJobKind::Stat) {
            std::lock_guard lock(interest.mutex);
            interest.failed.insert(request.target);
        }
        return outcome;
    }
    const auto &path = std::get<std::filesystem::path>(resolved);
    if (request.kind == FileJobKind::Stat) {
        std::string found = path.string();
        std::lock_guard lock(interest.mutex);
        interest.found.insert(std::move(found));
        return outcome;
    }
    auto cannotRead = [&request] {
        return failurePrefix(request.kind) + "cannot read " + request.input;
    };
    std::error_code errorCode;
    uintmax_t size = std::filesystem::file_size(path, errorCode);
    if (errorCode) {
        outcome.failure = cannotRead();
        return outcome;
    }
    // The heap could never hold it.
    if (size > kRuntimeMemoryLimit) {
        outcome.failure = failurePrefix(request.kind) +
                          "file larger than the engine's memory limit: " +
                          request.input;
        return outcome;
    }
    if (!fitsReadBudget(size, room)) {
        outcome.heldBackSize = size;
        return outcome;
    }
    auto bytes = readFileBytes(path);
    if (!bytes) {
        outcome.failure = cannotRead();
        return outcome;
    }
    if (request.kind == FileJobKind::ReadText) {
        // WHATWG "UTF-8 decode", as Response.text() uses it: a leading BOM
        // goes.
        bytes->erase(0, utf8BomLength(*bytes));
        if (!isStrictUtf8(*bytes)) {
            outcome.failure = "Body is not valid UTF-8";
            return outcome;
        }
    }
    outcome.bytes = std::move(*bytes);
    return outcome;
}

void JsEngineHost::dispatchToWorker(WorkerLane &lane) {
    if (!lane.inFlight.empty() || lane.pending.empty() ||
        eventLoop_ == nullptr) {
        return;
    }
    uintmax_t room =
        kFetchReadBudget - std::min(stagedReadBytes_, kFetchReadBudget);
    // A read the budget held back waits until settles free room for it, and
    // at least half the budget, so the worker then reads a run of files
    // rather than one per settle. A stat is never held back.
    uintmax_t heldBack = lane.pending.front().heldBackSize;
    if (heldBack != 0 &&
        !fitsReadBudget(std::max(heldBack, kFetchReadBudget / 2), room)) {
        return;
    }
    // The worker gets the requests alone, never the JSContext: the JS
    // handles stay in the lane's inFlight, released by the destructor should
    // the host die before the batch lands. It is detached and may outlive
    // the host, so it touches no host state: only its copies, the shared
    // fetchInterest_ (under its mutex) and the loop link. It must always
    // schedule the completion (even on failure), or the batch would stay in
    // flight for good.
    lane.inFlight.swap(lane.pending);
    // Hands a batch's outcomes back on the loop thread; a host that died
    // first gets a pure drop, no JS_* calls.
    auto landing = [this, &lane, link = loopLink_](
                       std::vector<FileOutcome> outcomes) {
        return [this, &lane, link,
                outcomes = std::move(outcomes)]() mutable {
            if (link->loop != nullptr) {
                completeWorkerBatch(lane, std::move(outcomes));
            }
        };
    };
    try {
        std::vector<FileRequest> requests;
        requests.reserve(lane.inFlight.size());
        for (const auto &job : lane.inFlight) {
            requests.push_back(job.request);
        }
        std::thread([landing, link = loopLink_, interest = fetchInterest_,
                     room, root = canonicalRoot_,
                     requests = std::move(requests)]() mutable {
            std::vector<FileOutcome> outcomes;
            outcomes.reserve(requests.size());
            for (const auto &request : requests) {
                FileOutcome outcome;
                try {
                    outcome =
                        performFileRequest(root, request, room, *interest);
                } catch (...) {
                    outcome.failure =
                        failurePrefix(request.kind) +
                        (request.kind == FileJobKind::Stat ? "cannot reach "
                                                           : "cannot read ") +
                        request.input;
                }
                room -= std::min<uintmax_t>(room, outcome.bytes.size());
                outcomes.push_back(std::move(outcome));
                if (outcomes.back().heldBackSize != 0) {
                    break;
                }
            }
            postToLoop(*link, landing(std::move(outcomes)));
        }).detach();
    } catch (...) {
        // No worker to run the batch: it fails as a landing batch would, on
        // a later turn, so a rejection handler that retries cannot recurse
        // back into here.
        std::vector<FileOutcome> outcomes(lane.inFlight.size());
        for (size_t i = 0; i < outcomes.size(); i++) {
            const auto &request = lane.inFlight[i].request;
            outcomes[i].failure = failurePrefix(request.kind) +
                                  "no worker thread for " + request.input;
        }
        eventLoop_->post(landing(std::move(outcomes)));
    }
}

void JsEngineHost::postToLoop(LoopLink &link,
                              std::function<void()> callback) {
    std::lock_guard lock(link.mutex);
    if (link.loop != nullptr) {
        link.loop->post(std::move(callback));
    }
}

void JsEngineHost::completeWorkerBatch(WorkerLane &lane,
                                       std::vector<FileOutcome> outcomes) {
    auto batch = std::move(lane.inFlight);
    lane.inFlight.clear();
    if (uintmax_t heldBack = outcomes.back().heldBackSize; heldBack != 0) {
        outcomes.pop_back();
        // Ahead of whatever was queued while the worker ran, in call order.
        auto first = batch.begin() + outcomes.size();
        first->heldBackSize = heldBack;
        lane.pending.insert(lane.pending.begin(),
                            std::make_move_iterator(first),
                            std::make_move_iterator(batch.end()));
        batch.erase(first, batch.end());
    }
    for (size_t i = 0; i < batch.size(); i++) {
        auto &job = batch[i];
        auto &outcome = outcomes[i];
        // A success waits in staged_ for the deferred settle to take one at
        // a time, since the engine code it resumes can run long (a read's
        // parse); a failure settles right here.
        if (!outcome.failure.empty()) {
            Entry entry(*this, Budget::Load);
            rejectFetch(ctx_, job.reject.get(), outcome.failure);
            continue;
        }
        stagedReadBytes_ += outcome.bytes.size();
        job.bytes = std::move(outcome.bytes);
        staged_.push_back(std::move(job));
    }
    scheduleDeferredSettle();
    // Anything enqueued while the worker ran.
    dispatchToWorker(lane);
}

void JsEngineHost::settleStat(FileJob &job) {
    // One Entry per settle: each (and the .then chain that drains when it
    // unwinds) gets its own watchdog window.
    Entry entry(*this, Budget::Load);
    Qjs::Value url(ctx_, JS_NewString(ctx_, job.url.c_str()));
    Qjs::Value response(ctx_, JS_EXCEPTION);
    if (!url.isException()) {
        JSValue argument = url.get();
        response = Qjs::Value(
            ctx_, JS_Call(ctx_, makeResponse_, JS_UNDEFINED, 1, &argument));
    }
    if (response.isException()) {
        rejectWithPendingException(job, "fetch: cannot load " + job.url);
        return;
    }
    settleFetch(ctx_, job.resolve.get(), response.get());
}

void JsEngineHost::settleRead(FileJob &job) {
    Entry entry(*this, Budget::Load);
    bool asText = job.request.kind == FileJobKind::ReadText;
    // Building the value counts against the runtime's memory limit, so a
    // file larger than what the engine has left fails here.
    const std::string &bytes = *job.bytes;
    Qjs::Value body(ctx_, JS_EXCEPTION);
    if (asText) {
        body = Qjs::Value(
            ctx_, JS_NewStringLen(ctx_, bytes.data(), bytes.size()));
    } else {
        const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
        body = Qjs::Value(
            ctx_, JS_NewArrayBufferCopy(ctx_, data, bytes.size()));
    }
    // Freed before the engine's handlers run (when `entry` drains), so the
    // file is not held twice while they parse it.
    stagedReadBytes_ -= bytes.size();
    job.bytes.reset();
    if (body.isException()) {
        rejectWithPendingException(
            job, std::string(asText ? "Failed to construct string"
                                    : "Failed to construct ArrayBuffer") +
                     " for " + job.url);
    } else {
        settleFetch(ctx_, job.resolve.get(), body.get());
    }
    // Also before those handlers, so the worker reads what this made room
    // for while they run.
    dispatchToWorker(readLane_);
}

void JsEngineHost::rejectWithPendingException(const FileJob &job,
                                              const std::string &message) {
    Watchdog::Reprieve reprieve(*watchdog_);
    // Taken before logging, which skips its operands when the level is off.
    Qjs::Value exception(ctx_, JS_GetException(ctx_));
    std::string cause = Qjs::toString(ctx_, exception.get());
    MACISHTYPE_ERROR() << engineId_ << ": " << message << ": "
                       << errorText(exception.get());
    rejectFetch(ctx_, job.reject.get(), message + ": " + cause);
}

void JsEngineHost::scheduleDeferredSettle() {
    if (deferredSettle_ || eventLoop_ == nullptr || staged_.empty()) {
        return;
    }
    // One job per turn, each on a turn of its own: a .then chain runs to
    // completion once it starts, so a batch would hold the loop for the sum
    // of its parses.
    deferredSettle_ = eventLoop_->postDeferred([this]() {
        deferredSettle_.reset();
        if (staged_.empty()) {
            return;
        }
        FileJob job = std::move(staged_.front());
        staged_.pop_front();
        if (job.request.kind == FileJobKind::Stat) {
            settleStat(job);
        } else {
            settleRead(job);
        }
        scheduleDeferredSettle();
    });
}

void JsEngineHost::reportRejections() {
    for (const auto &[key, reason] : pendingRejections_) {
        (void)key;
        MACISHTYPE_ERROR() << engineId_
                           << ": unhandled promise rejection: " << reason;
    }
    pendingRejections_.clear();
}

// Path containment -------------------------------------------------------

std::variant<JsEngineHost::EnginePath, JsEngineHost::PathError>
JsEngineHost::parseEnginePath(const std::string &input) const {
    std::string relative;
    if (input.rfind("./", 0) == 0) {
        relative = input.substr(2);
    } else if (input.rfind(kEngineUrlPrefix, 0) == 0) {
        relative = input.substr(kEngineUrlPrefix.size());
    } else {
        return PathError{
            "unsupported path (want ./relative or engine:///path): " + input};
    }
    if (relative.find('?') != std::string::npos ||
        relative.find('#') != std::string::npos) {
        return PathError{"query strings and fragments are not allowed: " +
                         input};
    }
    // On Windows either can take a path to another drive or a network host,
    // which statEnginePath would reach before it could tell the target is
    // outside; refused everywhere, so a path means the same on every host.
    if (relative.find_first_of("\\:") != std::string::npos) {
        return PathError{"backslashes and colons are not allowed: " + input};
    }
    auto normalized = normalizeRelativePath(relative);
    if (!normalized || normalized->empty()) {
        return PathError{"path escapes the engine folder: " + input};
    }
    return EnginePath{canonicalRoot_ / *normalized,
                      std::string(kEngineUrlPrefix) + *normalized};
}

std::variant<std::filesystem::path, JsEngineHost::PathError>
JsEngineHost::statEnginePath(const std::filesystem::path &root,
                             const std::filesystem::path &target,
                             const std::string &input) {
    std::error_code errorCode;
    auto fullPath = std::filesystem::canonical(target, errorCode);
    if (errorCode) {
        bool missing = errorCode == std::errc::no_such_file_or_directory ||
                       errorCode == std::errc::not_a_directory;
        return PathError{missing ? "file not found: " + input
                                 : input + ": " + errorCode.message()};
    }
    if (!isInsideRoot(root, fullPath)) {
        return PathError{"path escapes the engine folder: " + input};
    }
    if (!std::filesystem::is_regular_file(fullPath, errorCode)) {
        return PathError{"not a regular file: " + input};
    }
    // A link or a short name can lead to a name with no UTF-8 form, and the
    // callers take the path as text.
    if (!pathText(fullPath)) {
        return PathError{"the file's name is not valid Unicode: " + input};
    }
    return fullPath;
}

std::variant<JsEngineHost::ResolvedPath, JsEngineHost::PathError>
JsEngineHost::resolveEnginePath(const std::string &input) const {
    auto parsed = parseEnginePath(input);
    if (auto *error = std::get_if<PathError>(&parsed)) {
        return std::move(*error);
    }
    auto &path = std::get<EnginePath>(parsed);
    auto resolved = statEnginePath(canonicalRoot_, path.target, input);
    if (auto *error = std::get_if<PathError>(&resolved)) {
        return std::move(*error);
    }
    return ResolvedPath{std::get<std::filesystem::path>(std::move(resolved)),
                        std::move(path.url)};
}

std::optional<std::string> JsEngineHost::reloadTrigger(
    const std::set<std::string> &changedPaths) {
    recheckFailedFetches();
    for (const auto &path : changedPaths) {
        if (loadedFilePaths_.count(path) != 0) {
            return path;
        }
    }
    std::lock_guard lock(fetchInterest_->mutex);
    for (const auto &path : changedPaths) {
        if (fetchInterest_->found.count(path) != 0) {
            return path;
        }
    }
    return std::nullopt;
}

void JsEngineHost::setFetchRecoveryObserver(
    std::function<void(const std::string &path)> observer) {
    fetchRecoveryObserver_ = std::move(observer);
}

void JsEngineHost::recheckFailedFetches() {
    if (eventLoop_ == nullptr) {
        return;
    }
    if (recheckOut_->load()) {
        recheckAgain_ = true;
        return;
    }
    std::vector<std::filesystem::path> failed;
    {
        std::lock_guard lock(fetchInterest_->mutex);
        failed.assign(fetchInterest_->failed.begin(),
                      fetchInterest_->failed.end());
    }
    if (failed.empty()) {
        return;
    }
    // Runs as a closure of its own, not inside a member function: the
    // observer may destroy the host, so it gets a copy, and only a host still
    // linked to the loop is touched after it.
    // A flag per recheck, so one written off as lost cannot clear the next.
    auto out = std::make_shared<std::atomic<bool>>(true);
    auto landing = [this, link = loopLink_, out](RecoveredFetches recovered) {
        return [this, link, out, recovered = std::move(recovered)]() mutable {
            if (link->loop == nullptr) {
                return;
            }
            out->store(false);
            auto first = claimRecoveredFetches(std::move(recovered));
            if (first && fetchRecoveryObserver_) {
                auto observer = fetchRecoveryObserver_;
                observer(*first);
            }
            if (link->loop != nullptr && std::exchange(recheckAgain_, false)) {
                recheckFailedFetches();
            }
        };
    };
    recheckOut_ = out;
    // This one copied the paths after any change that asked for more, a
    // recheck written off as lost included.
    recheckAgain_ = false;
    try {
        // Detached, like the fetch workers, and bound by the same rules.
        std::thread([landing, link = loopLink_, out, root = canonicalRoot_,
                     failed = std::move(failed)]() {
            RecoveredFetches recovered;
            // An exception must not leave the thread, and whatever resolved
            // before one still lands.
            try {
                for (const auto &path : failed) {
                    auto resolved = statEnginePath(root, path, path.string());
                    if (auto *found =
                            std::get_if<std::filesystem::path>(&resolved)) {
                        recovered.emplace_back(path, found->string());
                    }
                }
            } catch (...) {
            }
            try {
                postToLoop(*link, landing(std::move(recovered)));
            } catch (...) {
                // Nothing will land: the next change starts afresh instead of
                // waiting on this one.
                out->store(false);
            }
        }).detach();
    } catch (...) {
        // No thread: the next change asks again.
        out->store(false);
    }
}

std::optional<std::string>
JsEngineHost::claimRecoveredFetches(RecoveredFetches recovered) {
    std::optional<std::string> first;
    std::lock_guard lock(fetchInterest_->mutex);
    for (auto &[path, canonical] : recovered) {
        if (fetchInterest_->failed.erase(path) != 0) {
            fetchInterest_->found.insert(std::move(canonical));
            if (!first) {
                first = path.string();
            }
        }
    }
    return first;
}

char *JsEngineHost::moduleNormalize(JSContext *ctx, const char *baseName,
                                    const char *moduleName, void *opaque) {
    auto *host = static_cast<JsEngineHost *>(opaque);
    if (host->staticImportDepth_ == 0) {
        // The contract has no dynamic import(); quickjs would otherwise serve
        // it. Rejecting in the normalizer rather than the loader also covers a
        // specifier the static graph already loaded, which quickjs answers
        // from its module map without ever calling the loader.
        JS_ThrowTypeError(ctx, "dynamic import() is not supported");
        return nullptr;
    }
    // quickjs calls the loader with nothing but the names returned here, so
    // this repair covers it too.
    std::string name(moduleName);
    Qjs::replaceLoneSurrogates(name);
    if (name.rfind(kEngineUrlPrefix, 0) == 0) {
        return js_strdup(ctx, name.c_str());
    }
    if (name.rfind('/', 0) == 0) {
        // Engine-root-absolute specifier ("/util.js" → engine folder root).
        auto normalized = normalizeRelativePath(name.substr(1));
        if (!normalized || normalized->empty()) {
            return js_strdup(ctx, name.c_str());
        }
        std::string resolved = std::string(kEngineUrlPrefix) + *normalized;
        return js_strdup(ctx, resolved.c_str());
    }
    if (name.rfind("./", 0) != 0 && name.rfind("../", 0) != 0) {
        // Bare specifiers have no resolution scheme here; hand back as-is so
        // the loader rejects with a clear error.
        return js_strdup(ctx, name.c_str());
    }
    std::string base(baseName);
    std::string baseDir;
    if (base.rfind(kEngineUrlPrefix, 0) == 0) {
        auto lastSlash = base.rfind('/');
        baseDir = base.substr(kEngineUrlPrefix.size(),
                              lastSlash + 1 - kEngineUrlPrefix.size());
    }
    auto normalized = normalizeRelativePath(baseDir + name);
    if (!normalized || normalized->empty()) {
        // Escapes the engine folder; produce a name the loader rejects.
        return js_strdup(ctx, name.c_str());
    }
    std::string resolved = std::string(kEngineUrlPrefix) + *normalized;
    return js_strdup(ctx, resolved.c_str());
}

JSModuleDef *JsEngineHost::moduleLoad(JSContext *ctx, const char *moduleName,
                                      void *opaque) {
    auto *host = static_cast<JsEngineHost *>(opaque);
    auto resolved = host->resolveEnginePath(moduleName);
    if (auto *error = std::get_if<PathError>(&resolved)) {
        JS_ThrowReferenceError(ctx, "could not load module '%s': %s",
                               moduleName, error->message.c_str());
        return nullptr;
    }
    auto &modulePath = std::get<ResolvedPath>(resolved);
    auto content = readFileBytes(modulePath.fileSystemPath);
    if (!content) {
        JS_ThrowReferenceError(ctx, "could not read module '%s'", moduleName);
        return nullptr;
    }
    host->loadedFilePaths_.insert(modulePath.fileSystemPath.string());
    JSValue compiled =
        JS_Eval(ctx, content->c_str(), content->size(),
                modulePath.url.c_str(),
                JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(compiled)) {
        return nullptr;
    }
    auto *module = static_cast<JSModuleDef *>(JS_VALUE_GET_PTR(compiled));
    JSValue meta = JS_GetImportMeta(ctx, module);
    if (JS_IsObject(meta)) {
        JS_DefinePropertyValueStr(ctx, meta, "url",
                                  JS_NewString(ctx, modulePath.url.c_str()),
                                  JS_PROP_C_W_E);
    }
    JS_FreeValue(ctx, meta);
    JS_FreeValue(ctx, compiled);
    return module;
}

// Candidate window / menu stores ----------------------------------------

std::optional<JsEngineHost::FieldValue>
JsEngineHost::candidateWindowField(std::string_view field) const {
    if (auto found = engineCandidateWindow_.find(field);
        found != engineCandidateWindow_.end()) {
        return found->second;
    }
    if (auto found = manifestCandidateWindow_.find(field);
        found != manifestCandidateWindow_.end()) {
        return found->second;
    }
    return std::nullopt;
}

void JsEngineHost::setCandidateWindowField(const std::string &field,
                                           JSValueConst value) {
    const auto &types = candidateWindowFieldTypes();
    auto typeEntry = types.find(field);
    if (typeEntry == types.end()) {
        MACISHTYPE_NOTICE() << "candidateWindow: unknown field ignored: "
                            << field;
        return;
    }
    switch (typeEntry->second) {
    case FieldType::Boolean:
        if (!JS_IsBool(value)) {
            MACISHTYPE_NOTICE() << "candidateWindow." << field
                                << ": expected boolean, write ignored";
            return;
        }
        engineCandidateWindow_[field] = JS_ToBool(ctx_, value) == 1;
        return;
    case FieldType::Number: {
        auto number = Qjs::numberValue(ctx_, value);
        if (!number) {
            MACISHTYPE_NOTICE() << "candidateWindow." << field
                                << ": expected number, write ignored";
            return;
        }
        if (field == "pageSize" && !isValidPageSize(*number)) {
            MACISHTYPE_NOTICE() << "candidateWindow.pageSize: expected an "
                                   "integer 1-11, write ignored";
            return;
        }
        if (field == "fontSize" && !isValidFontSize(*number)) {
            MACISHTYPE_NOTICE() << "candidateWindow.fontSize: expected an "
                                   "integer 8-36, write ignored";
            return;
        }
        engineCandidateWindow_[field] = *number;
        return;
    }
    case FieldType::String: {
        if (!JS_IsString(value)) {
            MACISHTYPE_NOTICE() << "candidateWindow." << field
                                << ": expected string, write ignored";
            return;
        }
        std::string text = Qjs::toString(ctx_, value);
        if (field == "layoutDirection" && !isValidLayoutDirection(text)) {
            MACISHTYPE_NOTICE()
                << "candidateWindow.layoutDirection: invalid value ignored: "
                << text;
            return;
        }
        if (field == "associatedModeIndexLabels" &&
            !parseAssociatedIndexLabels(text)) {
            MACISHTYPE_NOTICE()
                << "candidateWindow.associatedModeIndexLabels: invalid value "
                   "ignored: "
                << text;
            return;
        }
        if (field == "indexLabels" && !isValidIndexLabels(text)) {
            MACISHTYPE_NOTICE() << "candidateWindow.indexLabels: expected "
                                   "ASCII printable (0x20-0x7E), write ignored";
            return;
        }
        engineCandidateWindow_[field] = std::move(text);
        return;
    }
    }
}

std::filesystem::path
JsEngineHost::storagePathForKey(const std::string &key) const {
    return storageRoot_ / (kStorageFilenamePrefix + encodeStorageKey(key));
}

bool JsEngineHost::ensureStorageRoot() {
    std::error_code errorCode;
    if (!storageInEngineFolder_) {
        std::filesystem::create_directories(storageRoot_, errorCode);
        return true;
    }
    std::filesystem::create_directory(storageRoot_, errorCode);
    // Windows reports a folder pending deletion as access denied.
    std::error_code statusError;
    return !errorCode ||
           std::filesystem::is_directory(canonicalRoot_, statusError);
}

bool JsEngineHost::storageRootUsable() const {
    std::error_code errorCode;
    if (std::filesystem::is_symlink(storageRoot_, errorCode)) {
        MACISHTYPE_ERROR() << "[" << engineId_
                           << "] storage root is a symlink; refusing access: "
                           << storageRoot_;
        return false;
    }
    return true;
}

std::optional<std::filesystem::path>
JsEngineHost::safeStoragePath(const std::string &key) const {
    if (!storageRootUsable()) {
        return std::nullopt;
    }
    auto path = storagePathForKey(key);
    std::error_code errorCode;
    if (std::filesystem::is_symlink(path, errorCode)) {
        MACISHTYPE_NOTICE() << "[" << engineId_
                            << "] refusing symlinked storage file: " << path;
        return std::nullopt;
    }
    return path;
}

JsEngineHost::StorageFileState
JsEngineHost::statStorageFile(const std::filesystem::path &path) {
    // Snapshots are only ever compared for equality, so the clock's epoch
    // does not matter — only its granularity. Coarse-granularity filesystems
    // (FAT: 2s) weaken the echo detection for same-size rewrites.
    std::error_code errorCode;
    auto modified = std::filesystem::last_write_time(path, errorCode);
    if (errorCode) {
        return {};
    }
    auto size = std::filesystem::file_size(path, errorCode);
    if (errorCode) {
        return {};
    }
    int64_t nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              modified.time_since_epoch())
                              .count();
    return {true, nanoseconds, size};
}

void JsEngineHost::recordSelfWrite(const std::filesystem::path &path) {
    recentSelfWrites_[path.string()] = statStorageFile(path);
}

void JsEngineHost::setStorageListeningObserver(
    std::function<void(bool)> observer) {
    storageListeningObserver_ = std::move(observer);
    if (storageListeningObserver_) {
        storageListeningObserver_(storageListening_);
    }
}

void JsEngineHost::handleStorageChanges(
    const std::set<std::string> &changedPaths) {
    if (!storageRootUsable()) {
        return;
    }
    std::set<std::string> keys;
    for (const auto &path : changedPaths) {
        if (auto found = recentSelfWrites_.find(path);
            found != recentSelfWrites_.end()) {
            if (statStorageFile(path) == found->second) {
                // Our own write's echo; keep the record so repeated
                // events for the same state stay silent.
                continue;
            }
            // An external write superseded ours.
            recentSelfWrites_.erase(found);
        }
        if (auto key = decodeStorageKey(path)) {
            keys.insert(std::move(*key));
        }
    }
    for (const auto &key : keys) {
        dispatchStorageEvent(key);
    }
}

void JsEngineHost::dispatchStorageEvent(const std::string &key) {
    // Arm the watchdog and drain microtasks on unwind, like every other
    // host->JS entry point; a storage listener is arbitrary engine code.
    Entry entry(*this);
    JSValue keyValue = JS_NewStringLen(ctx_, key.c_str(), key.size());
    Qjs::Value result(ctx_, JS_Call(ctx_, dispatchStorageEvent_, JS_UNDEFINED,
                                    1, &keyValue));
    JS_FreeValue(ctx_, keyValue);
    if (result.isException()) {
        logException("[" + engineId_ + "] storage event dispatch failed");
    }
}

// Native bridge functions -------------------------------------------------

JsEngineHost *JsEngineHost::hostOf(JSContext *ctx) {
    return static_cast<JsEngineHost *>(JS_GetContextOpaque(ctx));
}

JSValue JsEngineHost::nativeLog(JSContext *ctx, JSValueConst thisVal,
                                int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    std::string level = argc > 0 ? Qjs::toString(ctx, argv[0]) : "info";
    std::string message = argc > 1 ? Qjs::toString(ctx, argv[1]) : "";
    if (level == "error" || level == "fault") {
        MACISHTYPE_ERROR() << "[" << host->engineId_ << "] " << message;
    } else if (level == "notice") {
        MACISHTYPE_NOTICE() << "[" << host->engineId_ << "] " << message;
    } else if (level == "debug") {
        MACISHTYPE_DEBUG() << "[" << host->engineId_ << "] " << message;
    } else {
        MACISHTYPE_INFO() << "[" << host->engineId_ << "] " << message;
    }
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeManifestName(JSContext *ctx,
                                         JSValueConst thisVal, int argc,
                                         JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    if (host->manifest_.displayName.empty()) {
        return JS_NULL;
    }
    return JS_NewString(ctx, host->manifest_.displayName.c_str());
}

JSValue JsEngineHost::nativeGetCandidateWindowField(JSContext *ctx,
                                                    JSValueConst thisVal,
                                                    int argc,
                                                    JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 1) {
        return JS_NULL;
    }
    auto value = host->candidateWindowField(Qjs::toString(ctx, argv[0]));
    if (!value) {
        return JS_NULL;
    }
    if (auto *boolean = std::get_if<bool>(&*value)) {
        return JS_NewBool(ctx, *boolean);
    }
    if (auto *number = std::get_if<double>(&*value)) {
        return JS_NewFloat64(ctx, *number);
    }
    return JS_NewString(ctx, std::get<std::string>(*value).c_str());
}

JSValue JsEngineHost::nativeSetCandidateWindowField(JSContext *ctx,
                                                    JSValueConst thisVal,
                                                    int argc,
                                                    JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc >= 2) {
        host->setCandidateWindowField(Qjs::toString(ctx, argv[0]), argv[1]);
    }
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeCandidateWindowFields(JSContext *ctx,
                                                  JSValueConst thisVal,
                                                  int argc,
                                                  JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    JSValue array = JS_NewArray(ctx);
    uint32_t index = 0;
    auto push = [&](const std::string &field) {
        JS_SetPropertyUint32(ctx, array, index++,
                             JS_NewString(ctx, field.c_str()));
    };
    for (const auto &[field, value] : host->engineCandidateWindow_) {
        (void)value;
        push(field);
    }
    for (const auto &[field, value] : host->manifestCandidateWindow_) {
        (void)value;
        if (host->engineCandidateWindow_.count(field) == 0) {
            push(field);
        }
    }
    return array;
}

void JsEngineHost::dispatchToggleChange(const std::string &key) {
    if (toggleDelegates_.count(key) == 0) {
        return;
    }
    // Arm the watchdog and drain microtasks on unwind, like every other
    // host->JS entry point; a togglechange listener is arbitrary engine code.
    Entry entry(*this);
    JSValue event = JS_NewObject(ctx_);
    JS_SetPropertyStr(ctx_, event, "type", JS_NewString(ctx_, "togglechange"));
    JS_SetPropertyStr(ctx_, event, "key",
                      JS_NewStringLen(ctx_, key.c_str(), key.size()));
    Qjs::Value result(
        ctx_, JS_Call(ctx_, dispatchGlobal_, JS_UNDEFINED, 1, &event));
    JS_FreeValue(ctx_, event);
    if (result.isException()) {
        logException("[" + engineId_ + "] togglechange dispatch failed");
    }
}

JSValue JsEngineHost::nativeGetMenuValue(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 1) {
        return JS_NULL;
    }
    std::string key = Qjs::toString(ctx, argv[0]);
    auto value = host->menuValue(key);
    if (!value) {
        return JS_NULL;
    }
    return JS_NewBool(ctx, *value);
}

JSValue JsEngineHost::nativeSetMenuValue(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 2) {
        return JS_UNDEFINED;
    }
    std::string key = Qjs::toString(ctx, argv[0]);
    bool *value = host->findMenuValue(key);
    if (value == nullptr) {
        MACISHTYPE_NOTICE() << "menu: write to undeclared key ignored: " << key;
        return JS_UNDEFINED;
    }
    if (!JS_IsBool(argv[1])) {
        MACISHTYPE_NOTICE() << "menu." << key
                            << ": expected boolean, write ignored";
        return JS_UNDEFINED;
    }
    bool written = JS_ToBool(ctx, argv[1]) == 1;
    if (*value != written) {
        // Persist and refresh the platform surface, but no menuchange —
        // engines never hear their own echo.
        *value = written;
        host->notifyMenuStore();
    }
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeMenuKeys(JSContext *ctx, JSValueConst thisVal,
                                     int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    JSValue array = JS_NewArray(ctx);
    uint32_t index = 0;
    for (const auto &[key, value] : host->menuValues_) {
        (void)value;
        JS_SetPropertyUint32(ctx, array, index++,
                             JS_NewString(ctx, key.c_str()));
    }
    return array;
}

JSValue JsEngineHost::nativeGetToggleValue(JSContext *ctx,
                                           JSValueConst thisVal, int argc,
                                           JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 1) {
        return JS_NULL;
    }
    std::string key = Qjs::toString(ctx, argv[0]);
    auto found = host->toggleDelegates_.find(key);
    if (found == host->toggleDelegates_.end()) {
        return JS_NULL;
    }
    return JS_NewBool(ctx, found->second.get());
}

JSValue JsEngineHost::nativeSetToggleValue(JSContext *ctx,
                                           JSValueConst thisVal, int argc,
                                           JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 2) {
        return JS_UNDEFINED;
    }
    std::string key = Qjs::toString(ctx, argv[0]);
    auto found = host->toggleDelegates_.find(key);
    if (found == host->toggleDelegates_.end()) {
        MACISHTYPE_NOTICE() << "toggle: write to unavailable key ignored: "
                            << key;
        return JS_UNDEFINED;
    }
    if (!JS_IsBool(argv[1])) {
        MACISHTYPE_NOTICE() << "toggle." << key
                            << ": expected boolean, write ignored";
        return JS_UNDEFINED;
    }
    found->second.set(JS_ToBool(ctx, argv[1]) == 1);
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeToggleKeys(JSContext *ctx, JSValueConst thisVal,
                                       int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    JSValue array = JS_NewArray(ctx);
    uint32_t index = 0;
    for (const auto &[key, delegate] : host->toggleDelegates_) {
        (void)delegate;
        JS_SetPropertyUint32(ctx, array, index++,
                             JS_NewString(ctx, key.c_str()));
    }
    return array;
}

JSValue JsEngineHost::nativeStorageGetItem(JSContext *ctx,
                                           JSValueConst thisVal, int argc,
                                           JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 1) {
        return JS_NULL;
    }
    auto path = host->safeStoragePath(Qjs::toString(ctx, argv[0]));
    if (!path) {
        return JS_NULL;
    }
    auto content = readFileBytes(*path);
    if (!content) {
        return JS_NULL;
    }
    return JS_NewStringLen(ctx, content->c_str(), content->size());
}

JSValue JsEngineHost::nativeStorageSetItem(JSContext *ctx,
                                           JSValueConst thisVal, int argc,
                                           JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 2) {
        return JS_UNDEFINED;
    }
    std::string key = Qjs::toString(ctx, argv[0]);
    if (key.empty()) {
        return JS_ThrowTypeError(ctx, "localStorage: key must not be empty");
    }
    if (encodeStorageKey(key).size() > kStorageMaxEncodedKeyBytes) {
        return JS_ThrowRangeError(
            ctx, "localStorage: encoded key exceeds %zu bytes",
            kStorageMaxEncodedKeyBytes);
    }
    std::string value = Qjs::toString(ctx, argv[1]);
    if (value.size() > kStorageMaxValueBytes) {
        return JS_ThrowRangeError(ctx,
                                  "localStorage: value exceeds %zu bytes",
                                  kStorageMaxValueBytes);
    }
    auto path = host->safeStoragePath(key);
    if (!path) {
        return JS_UNDEFINED;
    }
    if (!host->ensureStorageRoot()) {
        if (!host->storageDropLogged_) {
            host->storageDropLogged_ = true;
            MACISHTYPE_INFO() << "localStorage: dropped a write to " << *path
                              << ", the engine folder is gone";
        } else {
            MACISHTYPE_DEBUG() << "localStorage: dropped a write to " << *path
                               << ", the engine folder is gone";
        }
        return JS_UNDEFINED;
    }
    // Again once the temp files a sweep found too young have had time to age.
    auto now = std::chrono::steady_clock::now();
    if (!host->storageSweptAt_ ||
        now - *host->storageSweptAt_ >= kStorageTempMaxAge) {
        host->storageSweptAt_ = now;
        removeStaleStorageTemps(path->parent_path());
    }
    auto tempPath = path->parent_path() / storageTempName();
    std::error_code errorCode;
    if (!writeWholeFile(tempPath, value)) {
        // The key file must stay untouched: the cause may be a full disk.
        MACISHTYPE_ERROR() << "localStorage: cannot write " << *path
                           << " (its temp file failed)";
        std::filesystem::remove(tempPath, errorCode);
        return JS_UNDEFINED;
    }
    std::filesystem::rename(tempPath, *path, errorCode);
    for (int retry = 0; errorCode == std::errc::permission_denied &&
                        retry < kStorageRenameRetries;
         retry++) {
        std::this_thread::sleep_for(kStorageRenameRetryDelay);
        std::filesystem::rename(tempPath, *path, errorCode);
    }
    if (!errorCode) {
        host->recordSelfWrite(*path);
        return JS_UNDEFINED;
    }
    // A rename still refused after the retries, or a file system without
    // rename-over, sends the value in place, without atomicity. Writing in
    // place truncates the old value first, so the disk must have room for the
    // new one; a temp file still held (left to a later sweep) may keep its
    // space.
    std::string reason = errorCode.message();
    std::filesystem::remove(tempPath, errorCode);
    auto space = std::filesystem::space(path->parent_path(), errorCode);
    if (!errorCode && space.available < value.size()) {
        MACISHTYPE_ERROR() << "localStorage: cannot write " << *path << " ("
                           << reason
                           << "; too little disk space to write in place)";
        return JS_UNDEFINED;
    }
    if (!writeWholeFile(*path, value)) {
        MACISHTYPE_ERROR() << "localStorage: cannot write " << *path
                           << " in place (" << reason << ")";
    } else if (!host->storageWroteInPlace_) {
        host->storageWroteInPlace_ = true;
        MACISHTYPE_INFO() << "localStorage: wrote " << *path << " in place ("
                          << reason << ")";
    } else {
        MACISHTYPE_DEBUG() << "localStorage: wrote " << *path << " in place ("
                           << reason << ")";
    }
    host->recordSelfWrite(*path);
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeStorageRemoveItem(JSContext *ctx,
                                              JSValueConst thisVal, int argc,
                                              JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 1) {
        return JS_UNDEFINED;
    }
    auto path = host->safeStoragePath(Qjs::toString(ctx, argv[0]));
    if (!path) {
        return JS_UNDEFINED;
    }
    std::error_code errorCode;
    std::filesystem::remove(*path, errorCode);
    host->recordSelfWrite(*path);
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeStorageClear(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    if (!host->storageRootUsable()) {
        return JS_UNDEFINED;
    }
    // File-by-file rather than remove_all: deleting the directory itself
    // would kill the inotify watch serving storage events. Only files
    // holding a key are ours to clear.
    std::error_code errorCode;
    std::filesystem::directory_iterator file(host->storageRoot_, errorCode);
    for (; !errorCode && file != std::filesystem::directory_iterator();
         file.increment(errorCode)) {
        if (!decodeStorageKey(file->path())) {
            continue;
        }
        std::error_code fileError;
        std::filesystem::remove(file->path(), fileError);
        host->recordSelfWrite(file->path());
    }
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeStorageKeys(JSContext *ctx, JSValueConst thisVal,
                                        int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    if (!host->storageRootUsable()) {
        return JS_NewArray(ctx);
    }
    // key(index) reports keys sorted alphabetically; the directory iterator
    // order is filesystem-defined, so collect and sort.
    std::vector<std::string> keys;
    std::error_code errorCode;
    std::filesystem::directory_iterator file(host->storageRoot_, errorCode);
    for (; !errorCode && file != std::filesystem::directory_iterator();
         file.increment(errorCode)) {
        std::error_code fileError;
        if (!file->is_regular_file(fileError)) {
            continue;
        }
        if (auto key = decodeStorageKey(file->path())) {
            keys.push_back(std::move(*key));
        }
    }
    std::sort(keys.begin(), keys.end());
    return Qjs::stringArray(ctx, keys);
}

JSValue JsEngineHost::nativeSetStorageListening(JSContext *ctx,
                                                JSValueConst thisVal,
                                                int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    bool active = argc > 0 && JS_ToBool(ctx, argv[0]) == 1;
    if (host->storageListening_ == active) {
        return JS_UNDEFINED;
    }
    host->storageListening_ = active;
    if (host->storageListeningObserver_) {
        host->storageListeningObserver_(active);
    }
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeAssociatedWords(JSContext *ctx,
                                            JSValueConst thisVal, int argc,
                                            JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    return Qjs::stringArray(ctx, hostOf(ctx)->associatedWords_.lookup(
                                     Qjs::toString(ctx, argv[0])));
}

JSValue JsEngineHost::nativeGetLanguages(JSContext *ctx, JSValueConst thisVal,
                                         int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    (void)argv;
    auto *host = hostOf(ctx);
    // Each region-tagged entry is followed by its base form so first-match
    // lookups get a natural fallback chain (e.g. [zh-TW, zh, en-US, en]).
    std::vector<std::string> expanded;
    auto push = [&](const std::string &tag) {
        if (!tag.empty() && std::find(expanded.begin(), expanded.end(), tag) ==
                                expanded.end()) {
            expanded.push_back(tag);
        }
    };
    for (const auto &preferred : host->languages_) {
        std::string language = withoutRedundantScript(preferred);
        push(language);
        auto dash = language.find('-');
        if (dash != std::string::npos) {
            push(language.substr(0, dash));
        }
    }
    return Qjs::stringArray(ctx, expanded);
}

JSValue JsEngineHost::nativeBeginFetch(JSContext *ctx, JSValueConst thisVal,
                                       int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 3 || !JS_IsFunction(ctx, argv[1]) ||
        !JS_IsFunction(ctx, argv[2])) {
        return JS_ThrowTypeError(ctx,
                                 "beginFetch: expected (path, resolve, "
                                 "reject)");
    }
    host->queueFileJob(FileJobKind::Stat, Qjs::toString(ctx, argv[0]),
                       argv[1], argv[2]);
    return JS_UNDEFINED;
}

// A Response's body method, from hostglue: the Response's URL, whether the
// body is wanted as text, and settle functions whose reject also unlocks the
// body for a retry.
JSValue JsEngineHost::nativeReadBody(JSContext *ctx, JSValueConst thisVal,
                                     int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    if (argc < 4 || !JS_IsFunction(ctx, argv[2]) ||
        !JS_IsFunction(ctx, argv[3])) {
        return JS_ThrowTypeError(ctx,
                                 "readBody: expected (url, asText, resolve, "
                                 "reject)");
    }
    host->queueFileJob(JS_ToBool(ctx, argv[1]) ? FileJobKind::ReadText
                                               : FileJobKind::ReadBytes,
                       Qjs::toString(ctx, argv[0]), argv[2], argv[3]);
    return JS_UNDEFINED;
}

JSValue JsEngineHost::nativeAction(JSContext *ctx, JSValueConst thisVal,
                                   int argc, JSValueConst *argv) {
    (void)thisVal;
    auto *host = hostOf(ctx);
    // hostglue passes the event first, then the mutator name and arguments.
    if (argc < 2 || !JS_IsObject(argv[0])) {
        MACISHTYPE_FAULT() << host->engineId_
                           << ": mutator dispatched without its event; "
                              "hostglue.js does not match this host";
        return JS_UNDEFINED;
    }
    std::string name = Qjs::toString(ctx, argv[1]);
    if (!JS_IsStrictEqual(ctx, argv[0], host->hookEvent_)) {
        MACISHTYPE_NOTICE() << host->engineId_ << ": mutator '" << name
                            << "' called on an event whose hook has "
                               "returned, ignored";
        return JS_UNDEFINED;
    }
    if (!host->actionHandler_) {
        MACISHTYPE_NOTICE() << host->engineId_ << ": mutator '" << name
                            << "' called with no action handler installed, "
                               "ignored";
        return JS_UNDEFINED;
    }
    host->actionHandler_(name, argc - 2, argv + 2);
    return JS_UNDEFINED;
}

// TextDecoder fast path: decodes a whole valid buffer natively; anything
// invalid returns null and stays with the globals.js state machine.
JSValue JsEngineHost::nativeDecodeUtf8(JSContext *ctx, JSValueConst thisVal,
                                       int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc; // declared arity 2; quickjs pads argv with undefined
    int ignoreBOM = JS_ToBool(ctx, argv[1]);
    size_t size = 0;
    const uint8_t *data = JS_GetUint8Array(ctx, &size, argv[0]);
    if (data == nullptr) {
        return JS_EXCEPTION;
    }
    if (!ignoreBOM) {
        size_t bom = utf8BomLength(data, size);
        data += bom;
        size -= bom;
    }
    if (!isStrictUtf8(data, size)) {
        MACISHTYPE_DEBUG() << "decodeUTF8: declined, invalid UTF-8";
        return JS_NULL;
    }
    MACISHTYPE_DEBUG() << "decodeUTF8: native fast path, " << size << " bytes";
    return JS_NewStringLen(ctx, reinterpret_cast<const char *>(data), size);
}

// TextEncoder fast path. WHATWG wants U+FFFD where quickjs kept an
// unpaired surrogate, which is what Qjs::replaceLoneSurrogates does; the
// no-surrogate case skips the intermediate copy, since the pointer
// JS_ToCStringLen returns may alias the live string.
JSValue JsEngineHost::nativeEncodeUtf8(JSContext *ctx, JSValueConst thisVal,
                                       int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    size_t size = 0;
    const char *chars = JS_ToCStringLen(ctx, &size, argv[0]);
    if (chars == nullptr) {
        return JS_EXCEPTION;
    }
    const auto *bytes = reinterpret_cast<const uint8_t *>(chars);
    JSValue result;
    if (memchr(bytes, 0xED, size) == nullptr) {
        result = JS_NewUint8ArrayCopy(ctx, bytes, size);
    } else {
        std::string patched(chars, size);
        Qjs::replaceLoneSurrogates(patched);
        result = JS_NewUint8ArrayCopy(
            ctx, reinterpret_cast<const uint8_t *>(patched.data()),
            patched.size());
    }
    MACISHTYPE_DEBUG() << "encodeUTF8: native fast path, " << size << " bytes";
    JS_FreeCString(ctx, chars);
    return result;
}

namespace {
// The key event hostglue hands a native: a plain object of its contract
// fields.
WebKeyEvent webKeyEventFrom(JSContext *ctx, JSValueConst object) {
    WebKeyEvent event;
    if (!JS_IsObject(object)) {
        return event;
    }
    auto flag = [&](const char *name) {
        return Qjs::boolProperty(ctx, object, name).value_or(false);
    };
    event.key = Qjs::stringProperty(ctx, object, "key").value_or("");
    event.code = Qjs::stringProperty(ctx, object, "code").value_or("");
    event.shiftKey = flag("shiftKey");
    event.ctrlKey = flag("ctrlKey");
    event.altKey = flag("altKey");
    event.metaKey = flag("metaKey");
    return event;
}
} // namespace

JSValue JsEngineHost::nativeIndexLabelPositionForKey(JSContext *ctx,
                                                     JSValueConst thisVal,
                                                     int argc,
                                                     JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    std::optional<int> position = indexLabelPositionForKey(
        webKeyEventFrom(ctx, argv[0]), Qjs::toString(ctx, argv[1]),
        Qjs::intValue(ctx, argv[2]).value_or(0), JS_ToBool(ctx, argv[3]) == 1);
    return position ? JS_NewInt32(ctx, *position) : JS_NULL;
}

JSValue JsEngineHost::nativeIndexLabelPositionForCharacter(
    JSContext *ctx, JSValueConst thisVal, int argc, JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    std::optional<int> position = indexLabelPositionForCharacter(
        Qjs::toString(ctx, argv[0]), Qjs::toString(ctx, argv[1]),
        Qjs::intValue(ctx, argv[2]).value_or(0), JS_ToBool(ctx, argv[3]) == 1);
    return position ? JS_NewInt32(ctx, *position) : JS_NULL;
}

JSValue JsEngineHost::nativeNavigationIntent(JSContext *ctx,
                                             JSValueConst thisVal, int argc,
                                             JSValueConst *argv) {
    (void)thisVal;
    (void)argc;
    WebKeyEvent event = webKeyEventFrom(ctx, argv[0]);
    NavigationRule *rule = hostServices().navigation;
    std::optional<NavigationIntent> intent =
        rule != nullptr ? rule->navigationIntent(event)
                        : navigationIntent(event);
    if (!intent) {
        return JS_NULL;
    }
    JSValue result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "direction",
                      JS_NewStringLen(ctx, intent->direction.data(),
                                      intent->direction.size()));
    if (intent->wrapping) {
        JSValue options = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, options, "wrapping", JS_TRUE);
        JS_SetPropertyStr(ctx, result, "options", options);
    }
    return result;
}

void JsEngineHost::registerBridgeGlobals() {
    Qjs::Value global(ctx_, JS_GetGlobalObject(ctx_));
    auto define = [&](const char *name, JSCFunction *function, int length) {
        JS_SetPropertyStr(ctx_, global.get(), name,
                          JS_NewCFunction(ctx_, function, name, length));
    };
    define("__MacishType_log", &JsEngineHost::nativeLog, 2);
    define("__MacishType_manifestName", &JsEngineHost::nativeManifestName, 0);
    define("__MacishType_getCandidateWindowField",
           &JsEngineHost::nativeGetCandidateWindowField, 1);
    define("__MacishType_setCandidateWindowField",
           &JsEngineHost::nativeSetCandidateWindowField, 2);
    define("__MacishType_candidateWindowFields",
           &JsEngineHost::nativeCandidateWindowFields, 0);
    define("__MacishType_getMenuValue", &JsEngineHost::nativeGetMenuValue, 1);
    define("__MacishType_setMenuValue", &JsEngineHost::nativeSetMenuValue, 2);
    define("__MacishType_menuKeys", &JsEngineHost::nativeMenuKeys, 0);
    define("__MacishType_getToggleValue", &JsEngineHost::nativeGetToggleValue,
           1);
    define("__MacishType_setToggleValue", &JsEngineHost::nativeSetToggleValue,
           2);
    define("__MacishType_toggleKeys", &JsEngineHost::nativeToggleKeys, 0);
    define("__MacishType_storageGetItem",
           &JsEngineHost::nativeStorageGetItem, 1);
    define("__MacishType_storageSetItem",
           &JsEngineHost::nativeStorageSetItem, 2);
    define("__MacishType_storageRemoveItem",
           &JsEngineHost::nativeStorageRemoveItem, 1);
    define("__MacishType_storageClear", &JsEngineHost::nativeStorageClear, 0);
    define("__MacishType_storageKeys", &JsEngineHost::nativeStorageKeys, 0);
    define("__MacishType_setStorageListening",
           &JsEngineHost::nativeSetStorageListening, 1);
    define("__MacishType_getLanguages", &JsEngineHost::nativeGetLanguages, 0);
    define("__MacishType_decodeUTF8", &JsEngineHost::nativeDecodeUtf8, 2);
    define("__MacishType_encodeUTF8", &JsEngineHost::nativeEncodeUtf8, 1);
    define("__MacishTypeHost_beginFetch", &JsEngineHost::nativeBeginFetch, 3);
    define("__MacishTypeHost_readBody", &JsEngineHost::nativeReadBody, 4);
    define("__MacishTypeHost_indexLabelPositionForKey",
           &JsEngineHost::nativeIndexLabelPositionForKey, 4);
    define("__MacishTypeHost_indexLabelPositionForCharacter",
           &JsEngineHost::nativeIndexLabelPositionForCharacter, 4);
    define("__MacishTypeHost_navigationIntent",
           &JsEngineHost::nativeNavigationIntent, 1);
    define("__MacishTypeHost_intlSegment",
           &JsEngineHost::nativeIntlSegment, 3);
    define("__MacishTypeHost_intlDateTimeResolve",
           &JsEngineHost::nativeIntlDateTimeResolve, 5);
    define("__MacishTypeHost_intlDateTimeFormat",
           &JsEngineHost::nativeIntlDateTimeFormat, 4);
    define("__MacishTypeHost_intlDateTimeFormatToParts",
           &JsEngineHost::nativeIntlDateTimeFormatToParts, 4);
    define("__MacishTypeHost_intlResolveLocale",
           &JsEngineHost::nativeIntlResolveLocale, 1);
    define("__MacishTypeHost_intlSupportedLocale",
           &JsEngineHost::nativeIntlSupportedLocale, 1);
    define("__MacishTypeHost_intlWellFormedTag",
           &JsEngineHost::nativeIntlWellFormedTag, 1);
    define("__MacishTypeHost_intlChangeCase",
           &JsEngineHost::nativeIntlChangeCase, 3);
    define("__MacishTypeHost_intlNumberFormat",
           &JsEngineHost::nativeIntlNumberFormat, 3);
    define("__MacishTypeHost_intlNumberFormatToParts",
           &JsEngineHost::nativeIntlNumberFormatToParts, 3);
    define("__MacishTypeHost_intlPluralSelect",
           &JsEngineHost::nativeIntlPluralSelect, 4);
    define("__MacishTypeHost_intlPluralCategories",
           &JsEngineHost::nativeIntlPluralCategories, 2);
    define("__MacishTypeHost_intlCollatorCompare",
           &JsEngineHost::nativeIntlCollatorCompare, 4);
    define("__MacishTypeHost_action", &JsEngineHost::nativeAction, 2);
    JS_SetPropertyStr(ctx_, global.get(), "__MacishType_userAgent",
                      JS_NewString(ctx_, userAgent_.c_str()));
}

} // namespace MacishType
