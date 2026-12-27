#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../Common/StringConvert.h"
#include "Flyouts/ContextMenuTypes.h"
#include "InputEngine.h"

namespace MacishType::Windows {

// A row for one of the engine's own items carries the item's key behind this
// prefix, which no row of the host's own begins with: the engine names its
// keys freely, the host's ids included.
inline constexpr std::string_view c_EngineMenuRowPrefix = "menu:";

// Adds a separator unless the menu is empty or already ends in one, so the
// engine's dividers and the lines between groups never stack.
inline void AppendMenuSeparator(std::vector<ContextMenuItem> &items) {
    if (!items.empty() &&
        items.back().kind != ContextMenuItemKind::Separator) {
        items.push_back({ContextMenuItemKind::Separator});
    }
}

inline void AppendEngineMenuRows(std::vector<ContextMenuItem> &items,
                                 const std::vector<EngineMenuItem> &engine) {
    for (const EngineMenuItem &item : engine) {
        if (item.divider) {
            AppendMenuSeparator(items);
            continue;
        }
        items.push_back({.kind = ContextMenuItemKind::Toggle,
                         .id = std::string(c_EngineMenuRowPrefix) + item.key,
                         .label = WidenLine(item.label),
                         .checked = item.on,
                         .enabled = item.enabled});
    }
}

// The key of the engine's item that row `id` stands for; nullopt for the
// host's own rows.
inline std::optional<std::string> EngineMenuKey(std::string_view id) {
    if (!id.starts_with(c_EngineMenuRowPrefix)) {
        return std::nullopt;
    }
    return std::string(id.substr(c_EngineMenuRowPrefix.size()));
}

} // namespace MacishType::Windows
