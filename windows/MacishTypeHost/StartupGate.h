#pragma once

namespace MacishType::Windows {

// Whether this host should go on to serve, judged from how it was started
// and before anything is loaded. A host a text service starts carries no
// arguments and always does. One the scheduled task starts for a request
// (`--requested-by <SID>`) leaves when a host already serves this session,
// when the text service registered for the input method is not beside it,
// or when another user made the request, since a task may start a host in
// every logged-on user's session.
bool ShouldServe(int argc, wchar_t **argv);

} // namespace MacishType::Windows
