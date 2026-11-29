#pragma once

#include <string>
#include <vector>

#include "Holders.h"
#include "InstallSession.h"

namespace MacishType::Windows {

// Whether `holder` is a process RestartShell ends: Explorer, or one of the
// shell's processes that come back on their own when next needed, from the
// Windows directory, or a WebView2 process one of those serves.
bool RestartedWithShell(const Holder &holder);

// Whether RestartShell would restart the shell: not from an elevated
// process, where the shell it starts itself, should Windows not start it
// again, would run elevated.
bool CanRestartShell();

// Ends `holders`, the user's own shell processes as ShellHolders finds
// them, so that what comes back loads the text service now in place:
// Windows starts the shell again, and its other processes come back when
// next needed. Runs in the installation's user interface, on the user's own
// desktop.
void RestartShell(const InstallSession &session,
                  const std::vector<Holder> &holders);

} // namespace MacishType::Windows
