#pragma once

namespace MacishType::Windows {

// Routes the MACISHTYPE_* facade to the ETW provider MacishType.man declares.
// Notice and above carry the manifest's channel and so land in the event log,
// readable without elevation; Info and Debug carry none and reach a live
// trace session only.
void InstallEtwLogSink();

// Only a module that can be unloaded needs this: ETW holds the address of a
// callback inside the module for as long as the provider is registered, and a
// session enabling or disabling the provider afterwards would call into
// unmapped memory. Call it from DLL_PROCESS_DETACH on a real unload. A
// process that is simply exiting does not need it.
//
// Registration does not resume afterwards, so nothing may unregister while
// the module stays loaded.
void ShutdownEtwLogSink();

} // namespace MacishType::Windows
