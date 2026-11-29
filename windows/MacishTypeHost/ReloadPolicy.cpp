#include "ReloadPolicy.h"

namespace MacishType::Windows {

ReloadVerdict DecideFolderChange(const FolderChangeFacts &facts) {
    if (!facts.known) {
        return facts.change == EngineFolderChange::Files &&
                       !facts.manifestChanged
                   ? ReloadVerdict::Ignore
                   : ReloadVerdict::Reload;
    }
    if (facts.change == EngineFolderChange::Folder) {
        return ReloadVerdict::Reload;
    }
    if (!facts.automatic && !facts.tried &&
        (facts.change == EngineFolderChange::Files || facts.folderPresent)) {
        return ReloadVerdict::IgnoreUntried;
    }
    if (!facts.readChanged) {
        return ReloadVerdict::IgnoreUnread;
    }
    return ReloadWaits(facts.hasRuntime, facts.inUse, facts.automatic)
               ? ReloadVerdict::Defer
               : ReloadVerdict::Reload;
}

bool ReloadWaits(bool hasRuntime, bool inUse, bool automatic) {
    return hasRuntime && (!automatic || inUse);
}

} // namespace MacishType::Windows
