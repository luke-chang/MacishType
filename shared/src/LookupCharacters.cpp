#include "MacishType/LookupCharacters.h"

#include <string_view>
#include <unordered_set>

#include "MacishType/Utf8.h"

namespace MacishType {

std::vector<std::string> lookupCharacters(const GraphemeIndex &index) {
    std::vector<std::string> characters;
    std::unordered_set<std::string_view> seen;
    for (int i = 0;
         i < index.count() && characters.size() < kMaxLookupCharacters; i++) {
        std::string_view cluster = index.cluster(i);
        if (!trimmedWhitespace(cluster).empty() &&
            seen.insert(cluster).second) {
            characters.emplace_back(cluster);
        }
    }
    return characters;
}

} // namespace MacishType
