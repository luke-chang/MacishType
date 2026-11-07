#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "../Common/StringConvert.h"

namespace MacishType::Windows {

enum class LoadState { Unknown, Loaded, Stale, Failed };

// What the host says of one engine; Unknown for one it has not tried to
// load, or with no host to ask.
struct EngineLoad {
    LoadState state = LoadState::Unknown;
    // Why a failed engine failed; empty when the reply leaves it out.
    std::wstring error;

    bool operator==(const EngineLoad &) const = default;
};

// The host's engineStates reply (PipeProtocol.h).
struct HostStates {
    // The reload counters the host has served, by value name as stored,
    // which the registry compares ignoring case.
    std::map<std::wstring, uint64_t, LessIgnoringCase> requests;
    // By engine id, which ignores case as the registry keys it names do.
    std::map<std::wstring, EngineLoad, LessIgnoringCase> engines;
};

// nullopt for anything but a successful engineStates reply. Counters past
// what a JSON number holds exactly, and states the app does not know, are
// left out.
std::optional<HostStates> ParseHostStates(const std::string &json);

} // namespace MacishType::Windows
