#pragma once

// The Find Input Code window's DBus interface into the addon, served by
// LookupService and called from fcitx5/findinputcode/:
//
//   TakeLaunchRequest() -> (s engineId, s text)
//   ListLookupEngines() -> a(sss): id, display name, icon
//   Lookup(s engineId, s text) -> a(sa(ss)): per character, (code,
//       annotation) pairs

namespace MacishType::Fcitx5 {

inline constexpr char kLookupService[] = "org.fcitx.Fcitx5";
inline constexpr char kLookupObjectPath[] = "/macishtype";
inline constexpr char kLookupInterface[] =
    "net.lukechang.inputmethod.MacishType1";
inline constexpr char kLookupErrorUnavailable[] =
    "net.lukechang.inputmethod.MacishType1.Error.Unavailable";
inline constexpr char kLookupErrorLoadFailed[] =
    "net.lukechang.inputmethod.MacishType1.Error.LoadFailed";
inline constexpr char kLookupErrorCanceled[] =
    "net.lukechang.inputmethod.MacishType1.Error.Canceled";

} // namespace MacishType::Fcitx5
