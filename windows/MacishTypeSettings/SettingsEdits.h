#pragma once

#include <optional>
#include <string>

namespace MacishType::Windows {

// manifestSettings JSON `stored` with `key` set to the JSON `valueJson`,
// or taken out when that is nullopt; the other keys stay as they were. A
// stored text that is no JSON object counts as an empty one, as the host
// reads it.
std::string WithManifestSetting(const std::string &stored,
                                const std::string &key,
                                const std::optional<std::string> &valueJson);

} // namespace MacishType::Windows
