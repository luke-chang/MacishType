#pragma once

#include "MacishType/Intl.h"

namespace MacishType::Windows {

// Probes the delay-loaded system ICU at startup and records the answer on
// the cache, as Intl.h requires of a delay-loading host.
bool ProbeIcu(IntlCache &cache);

} // namespace MacishType::Windows
