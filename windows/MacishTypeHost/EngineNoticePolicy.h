#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace MacishType::Windows {

// What a notification about one of the user's engines reports. An engine
// has one notification at most, which the next one replaces.
enum class EngineNoticeKind {
    // A folder no engine had was taken in.
    Added,
    // Its files changed, and it reloads by itself: at once, or once the
    // session typing on it ends.
    Updated,
    // Its files changed while automatic reloads are off, so it waits for a
    // reload the user asks for.
    UpdateWaits,
    LoadFailed,
    Removed,
};

// What a press on a notification asks for.
enum class EngineNoticeAction {
    // The engine's settings page.
    Open,
    Enable,
    Reload,
};

// Whether a notification of `kind` goes out for an engine turned on or off.
// One turned off loads nothing and nobody types on it, so only its arrival
// and its going are news; leaving out its changes also keeps a folder still
// being copied in from replacing the notification that offers to turn it
// on.
bool EngineNoticeWanted(EngineNoticeKind kind, bool enabled);

// The button a notification of `kind` carries, if any.
std::optional<EngineNoticeAction> EngineNoticeButton(EngineNoticeKind kind,
                                                     bool enabled);

// Whether pressing the notification itself opens the engine's settings
// page; for the others it only goes away.
bool EngineNoticeOpensSettings(EngineNoticeKind kind);

// Whether a notification of `kind` replaces one of kind `previous`, shown
// `elapsed` ago, without a banner of its own: one save can reach the
// watcher as two batches. A change of kind is news and shows.
bool EngineNoticeQuiet(EngineNoticeKind kind, EngineNoticeKind previous,
                       std::chrono::steady_clock::duration elapsed);

// The tag of engine `engineId`'s notification. Ids run to 255 characters,
// while Windows takes a tag of 64 and fails to read back one that long.
std::wstring EngineNoticeTag(std::string_view engineId);

} // namespace MacishType::Windows
