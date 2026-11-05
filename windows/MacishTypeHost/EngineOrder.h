#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../Common/StringConvert.h"

namespace MacishType::Windows {

// Where `order` (engineOrder) first names engine `id`, matched as the
// registry keys the ids name are; past its end when it does not.
inline size_t EngineOrderRank(const std::vector<std::wstring> &order,
                              std::wstring_view id) {
    auto found = std::find_if(order.begin(), order.end(),
                              [id](const std::wstring &entry) {
                                  return SameIgnoringCase(entry, id);
                              });
    return static_cast<size_t>(found - order.begin());
}

// Puts `engines` in the order `order` names them; the engines it does not
// name follow, keeping the order they had. `idOf` gives an engine's id.
template <typename Engine, typename IdOf>
void ArrangeByEngineOrder(std::vector<Engine> &engines,
                          const std::vector<std::wstring> &order, IdOf idOf) {
    // Ranked all first, so an idOf that throws leaves `engines` as it was.
    // Ties fall to the index, which keeps the order the engines had.
    std::vector<std::pair<size_t, size_t>> ranked;
    ranked.reserve(engines.size());
    for (size_t i = 0; i < engines.size(); ++i) {
        ranked.emplace_back(EngineOrderRank(order, idOf(engines[i])), i);
    }
    std::sort(ranked.begin(), ranked.end());
    std::vector<Engine> arranged;
    arranged.reserve(engines.size());
    for (const auto &entry : ranked) {
        arranged.push_back(std::move(engines[entry.second]));
    }
    engines = std::move(arranged);
}

} // namespace MacishType::Windows
