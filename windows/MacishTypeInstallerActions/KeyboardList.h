#pragma once

#include <string>
#include <vector>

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

// Adds the text service to the list, and its language with it when the
// list has none of that language. Whether it is in the list now.
bool AddToList(const InstallSession &session);

// Every entry of this text service in the list.
std::vector<std::wstring> ListedEntries();

// Takes the entries off the list. Only works while the profile is
// registered: once it is not, the entries stay.
void RemoveEntries(const InstallSession &session,
                   const std::vector<std::wstring> &entries);

// Puts entries RemoveEntries took back.
void AddBack(const InstallSession &session,
             const std::vector<std::wstring> &profiles);

// Whether SetDefault can do what Settings' default input method override
// does, the one way of setting a default that Settings shows.
bool CanSetDefault();
// Records the override it replaces, for RestoreDefault.
void SetDefault(const InstallSession &session);

// Before a removal takes the text service off the list: records the
// default input method override while it names the text service. False
// when that record could not be written.
bool RecordDefaultForRemoval();

// The rollback of a removal: puts that override back if it was cleared.
void PutBackDefaultAfterRemoval(const InstallSession &session);

// Once a removal went through, if the override named the text service when
// the removal began: puts back the override SetDefault replaced, or with
// none recorded clears it.
void RestoreDefault(const InstallSession &session);

} // namespace MacishType::Windows
