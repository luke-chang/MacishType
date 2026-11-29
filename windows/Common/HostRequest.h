#pragma once

namespace MacishType::Windows {

// The line a text service that cannot start the host itself writes to the
// event log channel. A scheduled task triggered by this exact text starts
// the host; every sandbox a text service runs in can write to the channel.
// The scripts that register such a task hold their own copy of the string.
inline constexpr char c_HostRequestMessage[] = "host requested";

} // namespace MacishType::Windows
