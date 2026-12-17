#pragma once

#include <string_view>

namespace MacishType::Windows {

// Start the apps that ship beside the host, in the background; one already
// open comes forward instead. The window takes the foreground only if the
// host may hand it on: after a click on one of the host's flyouts, or after a
// menu key or an openLookup whose TIP let the host have it (PipeProtocol.h).
// Failures are logged.

// The settings app on `page`: general, about, or an engine id.
void OpenSettingsApp(std::wstring_view page);

// The Find Input Code window, which asks the host what to look up
// (LookupService).
void OpenLookupApp();

} // namespace MacishType::Windows
