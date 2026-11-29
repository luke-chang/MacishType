#pragma once

#include <string>

#include "InstallSession.h"

// The scheduled task a text service inside a sandbox or an elevated
// application has start the host: it runs when the service's request shows
// up in the event log channel, for every member of the Users group that is
// logged on, each with their own ordinary token. The host is handed who
// asked and leaves at once for anyone else's request.

namespace MacishType::Windows {

// Registers the task over any there already, to start the host in
// `directory`, which ends in a backslash. Needs an administrator's rights.
bool RegisterTask(const InstallSession &session, const std::wstring &directory);

// True as well when there is no task.
bool UnregisterTask(const InstallSession &session);

} // namespace MacishType::Windows
