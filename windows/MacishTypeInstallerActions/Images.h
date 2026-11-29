#pragma once

#include <string>
#include <vector>

#include "Holders.h"
#include "InstallSession.h"

// The images applications and the system load: both text service DLLs, the
// host and the settings app. The package owns copies of them under payload\,
// which nothing loads, and these put them where they are loaded from. An
// image an application holds can be renamed but not replaced, so the copy in
// the way is moved aside as "<name>.locked-<token>" and goes once nothing
// holds it; the package unregisters a replaced text service from that copy
// by this name. `directory` ends in a backslash; `token` names one
// transaction.

namespace MacishType::Windows {

// A token no other transaction has.
std::wstring NewToken();

// Ends every host running out of `directory`, in any session.
void EndHosts(const InstallSession &session, const std::wstring &directory);

// Moves every image aside, for a removal, and ends the hosts once the host
// image is out of the way.
void MoveAside(const InstallSession &session, const std::wstring &directory,
               const std::wstring &token);

// Puts the payload's images in place, moving aside the ones that differ,
// and ends the hosts once the host image is in place. A host started while
// an earlier version's files were coming out may have read none, so only a
// repair that leaves the host image as it was keeps them. False when an
// image could not be put in place.
bool Deploy(const InstallSession &session, const std::wstring &directory,
            const std::wstring &token, bool repair);

// Undoes MoveAside or Deploy: every image `token` moved aside is back, an
// image put where there was none is gone, and the hosts end once a host
// image `token` replaced is the earlier one again.
void Restore(const InstallSession &session, const std::wstring &directory,
             const std::wstring &token);

// Deletes the copies moved aside that nothing holds any more and leaves the
// rest, and the directory once the images are gone, to the next boot. After
// a removal it does the same with any image MoveAside could not rename.
void Sweep(const InstallSession &session, const std::wstring &directory,
           bool removal);

// Whether something besides a setup window still holds a text
// service DLL that was moved aside, judged after Sweep, which leaves only
// the copies something held. With `shellRestarts`, the shell's processes
// RestartShell ends do not count either. When Restart Manager cannot tell
// for every holder, the answer is yes.
bool TextServiceHeld(const InstallSession &session,
                     const std::wstring &directory, bool shellRestarts);

// The processes of this user's in this session that RestartShell ends,
// holding a text service DLL in `directory`: one moved aside, or with
// `inPlace` also one in place.
std::vector<Holder> ShellHolders(const std::wstring &directory,
                                 bool inPlace);

} // namespace MacishType::Windows
