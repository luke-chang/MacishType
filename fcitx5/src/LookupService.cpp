#include "LookupService.h"

#include <set>
#include <string_view>
#include <utility>

#include <MacishType/GraphemeIndex.h>
#include <MacishType/IntlIcu.h>

#include "Log.h"
#include "LookupProtocol.h"
#include "MacishType.h"

namespace MacishType::Fcitx5 {

namespace {

constexpr char kFailedToLoad[] = "The input method failed to load";
constexpr char kFailedToPrepare[] = "The input method failed to prepare";

constexpr size_t kMaxLookupTextBytes = 16 * 1024;
// One row per distinct character; the rest of a longer query is dropped.
constexpr size_t kMaxLookupCharacters = 200;

// Bounds the segmentation cost of a pathological selection or paste.
void capLookupText(std::string &text) {
    if (text.size() <= kMaxLookupTextBytes) {
        return;
    }
    auto end = static_cast<int32_t>(kMaxLookupTextBytes);
    U8_SET_CP_START(reinterpret_cast<const uint8_t *>(text.data()), 0, end);
    text.resize(end);
}

bool isWhitespaceCluster(std::string_view cluster) {
    const auto length = static_cast<int32_t>(cluster.size());
    int32_t offset = 0;
    while (offset < length) {
        UChar32 codePoint = 0;
        U8_NEXT(cluster.data(), offset, length, codePoint);
        if (codePoint < 0 || !u_isUWhiteSpace(codePoint)) {
            return false;
        }
    }
    return true;
}

} // namespace

std::unique_ptr<LookupService> LookupService::create(InputMethodEngine &owner,
                                                     fcitx::dbus::Bus &bus) {
    std::unique_ptr<LookupService> service(new LookupService(owner, bus));
    if (service->object_ == nullptr) {
        MACISHTYPE_ERROR() << "Cannot export " << kLookupInterface
                           << " on DBus";
        return nullptr;
    }
    return service;
}

LookupService::LookupService(InputMethodEngine &owner, fcitx::dbus::Bus &bus)
    : owner_(owner), serviceWatcher_(bus) {
    object_ = bus.addObject(kLookupObjectPath,
                            [this](fcitx::dbus::Message &message) {
                                return handle(message);
                            });
}

LookupService::~LookupService() {
    // The engines outlive this object; a prepare still in flight must not
    // call back into it.
    for (auto &[engineId, state] : lookups_) {
        for (auto &[caller, waiter] : state.waiting) {
            state.engine->cancelReverseLookupWait(waiter.token);
        }
    }
}

void LookupService::setLaunchRequest(std::string engineId, std::string text) {
    capLookupText(text);
    launchEngineId_ = std::move(engineId);
    launchText_ = std::move(text);
}

bool LookupService::handle(fcitx::dbus::Message &message) {
    if (message.type() != fcitx::dbus::MessageType::MethodCall ||
        message.interface() != kLookupInterface) {
        return false;
    }
    const std::string member = message.member();
    const std::string signature = message.signature();
    if (member == "Lookup" && signature == "ss") {
        lookup(message);
        return true;
    }
    if (member == "ListLookupEngines" && signature.empty()) {
        auto reply = message.createReply();
        reply << owner_.lookupEngineList();
        reply.send();
        return true;
    }
    if (member == "TakeLaunchRequest" && signature.empty()) {
        auto reply = message.createReply();
        reply << launchEngineId_ << launchText_;
        reply.send();
        launchEngineId_.clear();
        launchText_.clear();
        return true;
    }
    return false;
}

void LookupService::lookup(fcitx::dbus::Message &message) {
    std::string engineId;
    std::string text;
    message >> engineId >> text;
    auto *engine = owner_.lookupEngine(engineId);
    if (engine == nullptr) {
        message
            .createError(kLookupErrorUnavailable,
                         "The input method has no Find Input Code")
            .send();
        return;
    }
    const bool wasLoaded = owner_.loadedEngine(engineId) != nullptr;
    auto *loaded = owner_.engineFor(*engine);
    if (loaded == nullptr) {
        message.createError(kLookupErrorLoadFailed, kFailedToLoad).send();
        return;
    }
    // Loading re-reads the manifest, which may no longer declare it.
    if (!owner_.servesLookup(*engine)) {
        if (!wasLoaded) {
            owner_.unloadLookupEngine(engineId);
        }
        message
            .createError(kLookupErrorUnavailable,
                         "The input method has no Find Input Code")
            .send();
        return;
    }

    std::string caller = message.sender();
    auto &state = lookups_[engineId];
    state.engine = loaded;
    if (!wasLoaded) {
        state.loadedForLookup = true;
    }
    if (state.holders.insert(caller).second) {
        if (state.holders.size() == 1) {
            loaded->incrementActive();
        }
        watchCaller(caller);
    }
    if (state.failed) {
        message.createError(kLookupErrorLoadFailed, kFailedToPrepare).send();
        return;
    }

    capLookupText(text);
    Waiter waiter{
        .text = std::move(text),
        .reply = message.createReply(),
        .failedReply =
            message.createError(kLookupErrorLoadFailed, kFailedToPrepare),
        .canceledReply = message.createError(kLookupErrorCanceled,
                                             "The lookup was canceled"),
    };
    if (auto pending = state.waiting.find(caller);
        pending != state.waiting.end()) {
        pending->second.canceledReply.send();
        waiter.token = pending->second.token;
        pending->second = std::move(waiter);
        return;
    }
    state.waiting.emplace(caller, std::move(waiter));
    // An engine whose prepare settles synchronously answers inside this call,
    // before the token comes back; it is never needed then.
    const uint64_t token = loaded->prepareReverseLookup(
        [this, engineId, caller](bool ready) {
            answer(engineId, caller, ready);
        });
    if (auto pending = state.waiting.find(caller);
        pending != state.waiting.end()) {
        pending->second.token = token;
    }
}

void LookupService::dropEngine(const std::string &engineId) {
    auto found = lookups_.find(engineId);
    if (found == lookups_.end()) {
        return;
    }
    EngineLookup state = std::move(found->second);
    lookups_.erase(found);
    for (auto &[caller, waiter] : state.waiting) {
        waiter.canceledReply.send();
    }
}

void LookupService::answer(const std::string &engineId,
                           const std::string &caller, bool ready) {
    auto found = lookups_.find(engineId);
    if (found == lookups_.end()) {
        return;
    }
    auto &state = found->second;
    auto pending = state.waiting.find(caller);
    if (pending == state.waiting.end()) {
        return;
    }
    Waiter waiter = std::move(pending->second);
    state.waiting.erase(pending);
    if (!ready) {
        state.failed = true;
        waiter.failedReply.send();
        return;
    }
    waiter.reply << rowsFor(*state.engine, engineId, waiter.text);
    waiter.reply.send();
}

std::vector<LookupService::Row>
LookupService::rowsFor(InputEngine &engine, const std::string &engineId,
                       const std::string &text) {
    std::vector<Row> rows;
    GraphemeIndex index(owner_.intlCache_, text);
    std::set<std::string> seen;
    for (int i = 0; i < index.count(); i++) {
        std::string_view cluster = index.cluster(i);
        if (isWhitespaceCluster(cluster)) {
            continue;
        }
        std::string character(cluster);
        if (!seen.insert(character).second) {
            continue;
        }
        if (rows.size() >= kMaxLookupCharacters) {
            MACISHTYPE_DEBUG() << engineId
                               << ": Find Input Code query truncated at "
                               << kMaxLookupCharacters << " characters";
            break;
        }
        std::vector<Code> codes;
        for (auto &code : engine.reverseLookup(character)) {
            codes.emplace_back(std::move(code.code),
                               std::move(code.annotation));
        }
        rows.emplace_back(std::move(character), std::move(codes));
    }
    return rows;
}

void LookupService::watchCaller(const std::string &caller) {
    if (callerWatches_.count(caller) != 0) {
        return;
    }
    callerWatches_[caller] = serviceWatcher_.watchService(
        caller, [this](const std::string &name, const std::string &,
                       const std::string &newOwner) {
            if (newOwner.empty()) {
                callerVanished(name);
            }
        });
}

void LookupService::callerVanished(const std::string &caller) {
    MACISHTYPE_DEBUG() << "Find Input Code caller left the bus: " << caller;
    for (auto found = lookups_.begin(); found != lookups_.end();) {
        auto &state = found->second;
        if (state.holders.erase(caller) == 0) {
            ++found;
            continue;
        }
        if (auto pending = state.waiting.find(caller);
            pending != state.waiting.end()) {
            state.engine->cancelReverseLookupWait(pending->second.token);
            state.waiting.erase(pending);
        }
        if (!state.holders.empty()) {
            ++found;
            continue;
        }
        InputEngine *held = state.engine;
        const std::string engineId = found->first;
        const bool unload = state.loadedForLookup;
        found = lookups_.erase(found);
        held->decrementActive();
        if (unload) {
            owner_.unloadLookupEngine(engineId);
        }
    }
    if (auto watch = callerWatches_.find(caller);
        watch != callerWatches_.end()) {
        retiredWatch_ = std::move(watch->second);
        callerWatches_.erase(watch);
    }
}

} // namespace MacishType::Fcitx5
