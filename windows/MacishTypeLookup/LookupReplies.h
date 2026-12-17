#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MacishType::Windows {

// The window's side of lookupEngines and lookup (PipeProtocol.h).

// An engine that can look characters up.
struct LookupEngine {
    std::wstring id;
    std::wstring name;
    std::wstring badge;

    bool operator==(const LookupEngine &) const = default;
};

struct LookupEngines {
    // In the order the window lists them.
    std::vector<LookupEngine> engines;
    // The engine last typed in, which need not be one of them.
    std::wstring lastUsed;
    // What the input method's menu opened the window on: the engine, which
    // may have left since, and the application's selection as one line
    // without the space around it, empty for none.
    struct Opening {
        std::wstring engineId;
        std::wstring text;
    };
    std::optional<Opening> open;
};

struct LookupCode {
    std::wstring code;
    // Empty for none.
    std::wstring annotation;

    bool operator==(const LookupCode &) const = default;
};

// A character of the looked-up text and every code that types it.
struct LookupRow {
    std::wstring text;
    std::vector<LookupCode> codes;

    bool operator==(const LookupRow &) const = default;
};

struct LookupAnswer {
    enum class State {
        // The engine is not one the host can look up in.
        Unavailable,
        Preparing,
        Failed,
        Ready,
    };
    State state = State::Unavailable;
    std::vector<LookupRow> rows;
    // Where the rest of the rows start, when there are more.
    std::optional<uint32_t> next;
};

// `window` is the one the host notifies.
std::string LookupEnginesRequest(HWND window);
// Only the start of a very long text goes along.
std::string LookupRequest(HWND window, std::wstring_view engineId,
                          std::wstring_view text, uint32_t from);

// nullopt for anything but the host's reply to the request.
std::optional<LookupEngines> ParseLookupEngines(const std::string &json);
std::optional<LookupAnswer> ParseLookupAnswer(const std::string &json);

} // namespace MacishType::Windows
