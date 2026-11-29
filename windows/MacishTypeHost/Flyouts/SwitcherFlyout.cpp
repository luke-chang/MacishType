#include "SwitcherFlyout.h"

#include "FlyoutProxyImpl.h"
#include "SwitcherPanel.h"

namespace MacishType::Windows {

template class FlyoutProxy<SwitcherPanel, SwitcherSnapshot, SwitcherEvent,
                           int>;

} // namespace MacishType::Windows
