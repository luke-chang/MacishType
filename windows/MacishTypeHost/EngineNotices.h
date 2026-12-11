#pragma once

#include <winrt/Windows.UI.Notifications.h>

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "EngineNoticePolicy.h"
#include "EventLoop.h"

namespace MacishType::Windows {

struct SettingsSnapshot;

// The notifications about the user's engines, one per engine at most: as an
// engine turns up, changes on disk, fails to load or goes. One that no
// longer asks anything is taken back. Every call takes effect on a task it
// posts, in order, so none holds up the reply to a TIP's request; posting,
// replacing and taking back still call the notification service from the
// loop thread, each once per engine event. Presses come back through
// `Hooks` on the loop thread. Loop thread only, which must be in the
// multithreaded apartment.
class EngineNotices {
public:
    // Each with the id of the engine pressed for, which may be gone by
    // now.
    struct Hooks {
        std::function<void(const std::string &id)> enable;
        std::function<void(const std::string &id)> reload;
        std::function<void(const std::string &id)> open;
    };

    // `settings` is the snapshot last applied, read as it changes.
    EngineNotices(EventLoop *loop, const SettingsSnapshot *settings,
                  Hooks hooks);
    EngineNotices(const EngineNotices &) = delete;
    EngineNotices &operator=(const EngineNotices &) = delete;

    // Registers the app id the notifications go out under, and takes back
    // the ones an earlier host left: a press on those reaches nobody. Off
    // the loop thread, as at logon the notification service may still be
    // starting; calls made meanwhile wait for it, so they come after.
    void Start();

    // Engine `id`, named `name`, was taken in.
    void Added(const std::string &id, const std::string &name);
    // `file` changed of what engine `id` reads. `waits` says it waits for
    // a reload the user asks for; otherwise it reloaded, or does once the
    // session typing on it ends.
    void Updated(const std::string &id, const std::string &name,
                 const std::string &file, bool waits);
    void LoadFailed(const std::string &id, const std::string &name);
    // Engine `id` was dropped: its folder is gone, or with `otherLanguage`
    // its manifest now targets another language.
    void Removed(const std::string &id, const std::string &name,
                 bool otherLanguage);

    // Engine `id` loaded: its failure is over.
    void Loaded(const std::string &id);
    // Engine `id` no longer waits for a reload.
    void StaleCleared(const std::string &id);
    // After every settings change: takes back every notification once they
    // are turned off, and the offer to turn on an engine that is on now.
    void SettingsApplied();

private:
    struct Shown {
        EngineNoticeKind kind = EngineNoticeKind::Added;
        // Its title and body, one after the other.
        std::wstring text;
        std::optional<EngineNoticeAction> button;
        std::chrono::steady_clock::time_point at;
        // Tells this notification's presses from an earlier one's.
        uint64_t serial = 0;
        winrt::Windows::UI::Notifications::ToastNotification toast{nullptr};
        // After the toast, so they go first.
        winrt::Windows::UI::Notifications::ToastNotification::Activated_revoker
            activated;
        winrt::Windows::UI::Notifications::ToastNotification::Failed_revoker
            failed;
    };

    void Prepare();
    void Later(std::function<void()> work);
    void Post(const std::string &id, EngineNoticeKind kind,
              const std::wstring &title, const std::wstring &body);
    // Takes back engine `id`'s notification when it is of kind `kind`.
    void WithdrawIf(const std::string &id, EngineNoticeKind kind);
    // Returns the entry after it.
    std::map<std::string, Shown>::iterator
    Withdraw(std::map<std::string, Shown>::iterator found);
    void Clear();
    // Notification `serial`, about engine `id`, was pressed, with
    // `arguments` from its button or its launch attribute.
    void Pressed(uint64_t serial, const std::string &id,
                 std::wstring_view arguments);
    // Logs `code` from `what`, once until another code comes.
    void Report(const char *what, HRESULT code);

    EventLoop *_loop;
    const SettingsSnapshot *_settings;
    Hooks _hooks;
    // Made for the first notification, and again after one fails: at logon
    // the notification service may not be up yet.
    winrt::Windows::UI::Notifications::ToastNotifier _notifier{nullptr};
    // By engine id.
    std::map<std::string, Shown> _shown;
    uint64_t _nextSerial = 1;
    // Set once Start's work off the loop is done, whether or not it took
    // back the earlier host's notifications.
    bool _prepared = false;
    std::vector<std::function<void()>> _waiting;
    HRESULT _reported = S_OK;
};

} // namespace MacishType::Windows
