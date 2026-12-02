#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <fcitx-utils/dbus/bus.h>
#include <fcitx-utils/dbus/message.h>
#include <fcitx-utils/dbus/servicewatcher.h>

namespace MacishType {
class JsEngineHost;
}

namespace MacishType::Fcitx5 {

class InputMethodEngine;

// The DBus surface of the Find Input Code window (LookupProtocol.h), on
// fcitx's own bus connection. It hands the window the request it was opened
// with, lists the engines declaring `capabilities.reverseLookup`, and looks
// characters up on their hosts. Messages are handled raw, so a lookup is
// answered whenever the engine's prepare settles.
//
// A caller that looks an engine up holds it until it leaves the bus, which
// for the window means until it closes: switching engines back and forth
// stays instant. The first hold counts on the host's active refcount, the
// one sessions drive, so the reverse index stays and is released after the
// usual idle grace once nothing holds it. A host loaded only for a lookup
// goes with the last hold, unless a session has started on it meanwhile.
class LookupService {
public:
    using EngineRow =
        fcitx::dbus::DBusStruct<std::string, std::string, std::string>;

    // Null when the object cannot be exported.
    static std::unique_ptr<LookupService> create(InputMethodEngine &owner,
                                                 fcitx::dbus::Bus &bus);
    ~LookupService();
    LookupService(const LookupService &) = delete;
    LookupService &operator=(const LookupService &) = delete;

    // What the next window to open shows: the engine and the text to look
    // up, which the window takes over DBus.
    void setLaunchRequest(std::string engineId, std::string text);

    // Called before the addon destroys an engine's host: answers the waiting
    // lookups as canceled and forgets the holds, which were counted on that
    // host. Callers take a fresh hold with their next lookup.
    void dropEngine(const std::string &engineId);

private:
    using Code = fcitx::dbus::DBusStruct<std::string, std::string>;
    using Row = fcitx::dbus::DBusStruct<std::string, std::vector<Code>>;

    // A caller's wait on the engine's prepare, holding its latest lookup with
    // the call's three possible answers made up front: a reply can only be
    // created from the call message, which goes with the call.
    struct Waiter {
        // The host's token for this wait, to drop it with.
        uint64_t token = 0;
        std::string text;
        fcitx::dbus::Message reply;
        fcitx::dbus::Message failedReply;
        fcitx::dbus::Message canceledReply;
    };
    struct EngineLookup {
        // The engine's host, alive for as long as this entry: the addon drops
        // the entry before it destroys the host.
        JsEngineHost *host = nullptr;
        std::set<std::string> holders;
        // One wait per caller. A newer lookup takes the earlier one's place,
        // which is answered as canceled, so a prepare that never settles
        // cannot pile up a lookup per keystroke.
        std::map<std::string, Waiter> waiting;
        // A prepare failed; answered as such while the engine stays held, so
        // a failing prepare is not rerun on every keystroke.
        bool failed = false;
        bool hostLoadedForLookup = false;
    };

    LookupService(InputMethodEngine &owner, fcitx::dbus::Bus &bus);

    // False for what is not ours, which the bus answers as unknown.
    bool handle(fcitx::dbus::Message &message);
    void lookup(fcitx::dbus::Message &message);
    void answer(const std::string &engineId, const std::string &caller,
                bool ready);
    std::vector<Row> rowsFor(JsEngineHost &host, const std::string &engineId,
                             const std::string &text);
    void watchCaller(const std::string &caller);
    // Ends the caller's holds, dropping its waiting lookups; the last hold on
    // an engine releases its host.
    void callerVanished(const std::string &caller);

    InputMethodEngine &owner_;
    std::string launchEngineId_;
    std::string launchText_;
    fcitx::dbus::ServiceWatcher serviceWatcher_;
    std::map<std::string, EngineLookup> lookups_;
    std::map<std::string, std::unique_ptr<fcitx::dbus::ServiceWatcherEntry>>
        callerWatches_;
    // The watch entry of the caller that left last. A departure is noticed in
    // the entry's own callback, so it can only be destroyed later: here, when
    // the next one replaces it.
    std::unique_ptr<fcitx::dbus::ServiceWatcherEntry> retiredWatch_;
    // Last: unregistering first keeps messages from reaching a half-destroyed
    // object.
    std::unique_ptr<fcitx::dbus::Slot> object_;
};

} // namespace MacishType::Fcitx5
