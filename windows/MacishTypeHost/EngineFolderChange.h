#pragma once

namespace MacishType::Windows {

// What happened to an engine folder, as the engine watcher reports it. The
// order is the watcher's: changes settling together report the greatest.
enum class EngineFolderChange {
    // Files in the folder changed; the paths say which.
    Files,
    // Anything in the folder may have changed: its watch overflowed or lost
    // track of it.
    Everything,
    // The folder itself came, went, or was renamed.
    Folder,
};

} // namespace MacishType::Windows
