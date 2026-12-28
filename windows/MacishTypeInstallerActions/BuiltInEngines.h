#pragma once

#include <string>
#include <vector>

#include "InstallSession.h"

// Which of the package's built-in engines are on for the user a custom
// action runs as. The package hands over each engine as <folder>=<value>,
// from the lists make.ps1 generates (Write-EnginePage).

namespace MacishType::Windows {

// Ticks the engines' check boxes: each one's property, unless the command
// line gave it, says whether the user has the engine on. One given as "0"
// is cleared, since a check box reads any value as ticked.
void TickEnabledEngines(const InstallSession &session);

// Applies the action data's fields from `first` on: ENGINESASKED, set once
// the user went past the engines' page, and then each engine with its
// property. An empty one turns the engine off only if the user was asked,
// and otherwise leaves it as it is.
void ApplyEngineChoices(const InstallSession &session,
                        const std::vector<std::wstring> &fields, size_t first);

} // namespace MacishType::Windows
