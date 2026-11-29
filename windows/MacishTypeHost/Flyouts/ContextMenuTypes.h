#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../ThemeMode.h"

namespace MacishType::Windows {

enum class ContextMenuItemKind {
    // Carries a check mark when on.
    Toggle,
    Action,
    // A line between groups; it takes no pointer and no focus.
    Separator,
};

struct ContextMenuItem {
    ContextMenuItemKind kind = ContextMenuItemKind::Action;
    // What the owner hears when the row is chosen; a separator has none.
    std::string id;
    std::wstring label;
    // Right-aligned in a column of its own; empty for none.
    std::wstring accelerator;
    bool checked = false;
    // Drawn dimmed, and takes neither the pointer nor the focus ring.
    bool enabled = true;
};

// What the menu reports: a row chosen, followed by the menu closing, or the
// menu closing on its own.
enum class ContextMenuEvent {
    Picked,
    Closed,
};

// What one show of the input method's menu displays.
struct ContextMenuSnapshot {
    std::vector<ContextMenuItem> items;
    // Where the menu was asked for, in screen pixels: it picks the monitor,
    // and the menu centers on it along the taskbar.
    POINT anchor = {};
    ThemeMode themeMode = ThemeMode::Auto;
    // Stamped on every event, so the owner can drop those of a show it has
    // moved past.
    uint64_t generation = 0;
};

} // namespace MacishType::Windows
