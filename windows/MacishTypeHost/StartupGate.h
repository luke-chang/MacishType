#pragma once

namespace MacishType::Windows {

// Whether this host should go on to serve, judged from how it was started
// and before anything is loaded. A host a text service starts carries no
// arguments and always does. The others leave when a host already serves
// this session, when the text service registered for the input method is
// not beside them, and:
// - for a request made by another user (`--requested-by <SID>`), since a
//   task may start a host in every logged-on user's session;
// - at logon (`--logon`) for a user without the input method.
bool ShouldServe(int argc, wchar_t **argv);

} // namespace MacishType::Windows
