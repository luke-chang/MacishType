#pragma once

#include "InstallSession.h"

// The keyboard list of the user a custom action runs as.

namespace MacishType::Windows {

// The profile is registered as not enabled by default: what enables it for
// a user is their own value, which adding it to their list writes. An entry
// can be listed without that value, and then stays out of the switcher.
// This writes it for every entry of ours the list holds, leaving the list
// and its order as they are, and adds nothing for a user who does not list
// the input method.
void EnableListed(const InstallSession &session);

} // namespace MacishType::Windows
