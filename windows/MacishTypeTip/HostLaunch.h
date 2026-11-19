#pragma once

namespace MacishType::Windows {

// Whether a host this process starts would run with the user's ordinary
// token. A child takes its parent's: inside an AppContainer it cannot
// create the host's pipe, below medium integrity it cannot write the user's
// settings, and from an elevated process it would run the user's engines
// elevated.
bool SpawnsHostDirectly();

// Has the system start the host with the user's ordinary token, for a
// process that cannot hand one on; a request another thread of this
// process made moments ago stands for this one. Nothing answers: the host
// shows up on its pipe a moment later, or does not.
void RequestHostFromTask();

} // namespace MacishType::Windows
