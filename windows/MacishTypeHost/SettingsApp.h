#pragma once

#include <string_view>

namespace MacishType::Windows {

// Starts the settings app, which ships beside the host, on `page` (general,
// about, or an engine id), in the background; one already open shows that
// page instead. Its window takes the foreground only if the host may hand
// it on: after a click on one of the host's flyouts, or after a menu key
// whose TIP let the host have it (PipeProtocol.h, menuKey). Failures are
// logged.
void OpenSettingsApp(std::wstring_view page);

} // namespace MacishType::Windows
