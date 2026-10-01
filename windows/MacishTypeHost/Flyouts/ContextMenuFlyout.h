#pragma once

#include <string>

#include "ContextMenuTypes.h"
#include "FlyoutProxy.h"

namespace MacishType::Windows {

class ContextMenuPanel;

// Loop-thread face of the input method's menu: its events are a kind and the
// id of the row they concern.
using ContextMenuFlyout = FlyoutProxy<ContextMenuPanel, ContextMenuSnapshot,
                                      ContextMenuEvent, std::string>;

} // namespace MacishType::Windows
