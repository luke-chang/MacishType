#pragma once

namespace MacishType::Windows {

// The locale of the profile the TIP registers (0x0404), which is the IME's
// language rather than the user's UI language. Text formats take it so the
// CJK font fallback stays stable on machines whose display language differs,
// and the switcher's language line is its display name: GetLocaleInfoEx
// names the bare script tag differently from the region-qualified one.
inline constexpr wchar_t c_HostLocale[] = L"zh-TW";

} // namespace MacishType::Windows
