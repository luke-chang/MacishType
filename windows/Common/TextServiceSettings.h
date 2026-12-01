#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "SettingsNames.h"
#include "SettingsValues.h"
#include "WebKeyEvent.h"

// The settings the TIP reads for itself, under the text service key.

namespace MacishType::Windows {

// Shift is either Shift key.
enum class AlphanumericModeKey { None, Shift, LeftShift, RightShift, CapsLock };

inline constexpr AlphanumericModeKey c_AlphanumericModeKeyDefault =
    AlphanumericModeKey::Shift;

// How the registry spells each choice.
inline constexpr std::pair<AlphanumericModeKey, std::wstring_view>
    c_AlphanumericModeKeyNames[] = {
        {AlphanumericModeKey::None, L"none"},
        {AlphanumericModeKey::Shift, L"shift"},
        {AlphanumericModeKey::LeftShift, L"leftShift"},
        {AlphanumericModeKey::RightShift, L"rightShift"},
        {AlphanumericModeKey::CapsLock, L"capsLock"},
};

inline constexpr std::wstring_view
AlphanumericModeKeyName(AlphanumericModeKey key) {
    for (const auto &[choice, name] : c_AlphanumericModeKeyNames) {
        if (choice == key) {
            return name;
        }
    }
    return {};
}

// nullopt for a spelling that names no choice; names match exactly, as the
// other stored choices do.
inline constexpr std::optional<AlphanumericModeKey>
ParseAlphanumericModeKey(std::wstring_view stored) {
    for (const auto &[choice, name] : c_AlphanumericModeKeyNames) {
        if (stored == name) {
            return choice;
        }
    }
    return std::nullopt;
}

enum class ShiftSide { Unknown, Left, Right };

// Whether a lone tap of the Shift key on `side` switches modes under
// `setting`. A key whose side is unknown counts as either.
inline constexpr bool ShiftTapSwitches(AlphanumericModeKey setting,
                                       ShiftSide side) {
    switch (setting) {
    case AlphanumericModeKey::Shift:
        return true;
    case AlphanumericModeKey::LeftShift:
        return side != ShiftSide::Right;
    case AlphanumericModeKey::RightShift:
        return side != ShiftSide::Left;
    case AlphanumericModeKey::None:
    case AlphanumericModeKey::CapsLock:
        return false;
    }
    return false;
}

struct TextServiceSettings {
    AlphanumericModeKey alphanumericModeKey = c_AlphanumericModeKeyDefault;
    // 0 means no limit.
    uint32_t holdLimitMilliseconds =
        SettingsNames::c_AlphanumericModeKeyHoldLimitDefault;
    bool shiftSpaceTogglesFullwidth =
        SettingsNames::c_ShiftSpaceTogglesFullwidthDefault;
    bool ctrlShiftCyclesEngines =
        SettingsNames::c_CtrlShiftCyclesEnginesDefault;

    bool operator==(const TextServiceSettings &) const = default;
};

// The text service key's path under HKEY_CURRENT_USER.
const std::wstring &TextServiceKeyPath();

// The values in the open text service key, a default standing in for each
// one that is missing or invalid.
TextServiceSettings ReadTextServiceSettings(const RegistryKey &key,
                                            const IgnoredSetting &ignored = {});

// The same for the TIP, which opens the key itself: quiet, and all defaults
// when the key cannot be opened.
TextServiceSettings ReadTextServiceSettings();

// Whether `event` turns full-width characters over: Shift + Space, with the
// user's switch on, which is read for that key alone and fresh each time.
// `shiftUsed`: the Shift held already went with another key (capitals typed
// with Shift held), which makes the press an ordinary key.
bool TogglesFullwidth(const WebKeyEvent &event, bool shiftUsed);

// Which full-width modes the user turned on, as the host stored them.
struct FullwidthState {
    std::vector<std::wstring> engines;
    bool alphanumeric = false;

    // Whether engine `id`'s (UTF-8, as the host names engines) is on, ids
    // matched as engineOrder matches them.
    bool EngineOn(std::string_view id) const;
};

// Opened the way ReadTextServiceSettings() opens the key: all off when it
// cannot be.
FullwidthState ReadFullwidthState();

// Broadcast once the settings app writes the alphanumeric mode key or the
// Ctrl+Shift switch, which the TIPs' tooltips name and the taskbar keeps its
// copy of until told, and once the host writes a full-width mode, which the
// TIPs' badges show.
unsigned int TextServiceSettingsChangedMessage();

// Makes the text service key if it is missing, and has it grant sandboxed
// processes read access: AppContainers and restricted tokens, as the pipe
// does.
void EnsureTextServiceKey();

} // namespace MacishType::Windows
