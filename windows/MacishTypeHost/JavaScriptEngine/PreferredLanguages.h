#pragma once

#include <string>
#include <vector>

namespace MacishType::Windows {

// The user's UI languages as BCP 47 tags with the system fallbacks merged
// in, most preferred first; feeds navigator.languages and manifest name
// resolution.
std::vector<std::string> PreferredLanguages();

} // namespace MacishType::Windows
