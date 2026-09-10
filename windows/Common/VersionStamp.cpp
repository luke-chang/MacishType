// The one translation unit that reads the generated BuildInfo.h, so a new
// stamp recompiles nothing else.

#include "VersionStamp.h"

#include <BuildInfo.h>

#include "Version.h"

namespace MacishType::Windows {

const char *VersionFull() { return MACISHTYPE_VERSION_FULL; }

} // namespace MacishType::Windows
