#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "SettingsNames.h"
#include "SettingsValues.h"
#include "WebKeyEvent.h"

// The settings the TIP reads for itself, under the text service key.

namespace MacishType::Windows {

// LastUsedEngine starts on the engine last typed in or picked.
enum class DefaultInputMode { Alphanumeric, LastUsedEngine };

inline constexpr DefaultInputMode c_DefaultInputModeDefault =
    DefaultInputMode::Alphanumeric;

inline constexpr NamedChoice<DefaultInputMode> c_DefaultInputModeNames[] = {
    {DefaultInputMode::Alphanumeric, L"alphanumeric"},
    {DefaultInputMode::LastUsedEngine, L"lastUsedEngine"},
};

// Shift is either Shift key.
enum class AlphanumericModeKey { None, Shift, LeftShift, RightShift, CapsLock };

inline constexpr AlphanumericModeKey c_AlphanumericModeKeyDefault =
    AlphanumericModeKey::Shift;

inline constexpr NamedChoice<AlphanumericModeKey>
    c_AlphanumericModeKeyNames[] = {
        {AlphanumericModeKey::None, L"none"},
        {AlphanumericModeKey::Shift, L"shift"},
        {AlphanumericModeKey::LeftShift, L"leftShift"},
        {AlphanumericModeKey::RightShift, L"rightShift"},
        {AlphanumericModeKey::CapsLock, L"capsLock"},
};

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
    DefaultInputMode defaultInputMode = c_DefaultInputModeDefault;
    bool shareInputMode = SettingsNames::c_ShareInputModeDefault;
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

// Whether `ids`, engine ids as the registry holds them, names engine `id`
// (UTF-8, as the host names engines), matched as engineOrder matches them.
bool ContainsEngineId(const std::vector<std::wstring> &ids,
                      std::string_view id);

// Which full-width modes the user turned on, as the host stored them.
struct FullwidthState {
    std::vector<std::wstring> engines;
    bool alphanumeric = false;

    // Whether engine `id`'s (UTF-8, as the host names engines) is on.
    bool EngineOn(std::string_view id) const {
        return ContainsEngineId(engines, id);
    }
};

// Opened the way ReadTextServiceSettings() opens the key: all off when it
// cannot be.
FullwidthState ReadFullwidthState();

// lastUsedEngineState as the host stored it (UTF-8 JSON), opened the way
// ReadTextServiceSettings() opens the key; empty when there is none.
std::string ReadLastUsedEngineState();

// Broadcast once the settings app writes the alphanumeric mode key or the
// Ctrl+Shift switch, which the TIPs' tooltips name and the taskbar keeps its
// copy of until told; once it writes shareInputMode, on which running TIPs
// start or stop sharing the mode; once the host writes a full-width mode,
// which the TIPs' badges show; and, while the input mode is shared, once it
// writes lastUsedEngineState.
unsigned int TextServiceSettingsChangedMessage();
// Posts it to every top-level window.
void BroadcastTextServiceSettingsChanged();

// Makes the text service key if it is missing, and has it grant sandboxed
// processes read access: AppContainers and restricted tokens, as the pipe
// does.
void EnsureTextServiceKey();

} // namespace MacishType::Windows
