#pragma once

#include "FlyoutProxy.h"
#include "SwitcherTypes.h"

namespace MacishType::Windows {

class SwitcherPanel;

// Loop-thread face of the engine switcher flyout: its events are a kind and
// the row it concerns.
using SwitcherFlyout =
    FlyoutProxy<SwitcherPanel, SwitcherSnapshot, SwitcherEvent, int>;

} // namespace MacishType::Windows
