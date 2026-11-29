#include "ContextMenuFlyout.h"

#include "ContextMenuPanel.h"
#include "FlyoutProxyImpl.h"

namespace MacishType::Windows {

template class FlyoutProxy<ContextMenuPanel, ContextMenuSnapshot,
                           ContextMenuEvent, std::string>;

} // namespace MacishType::Windows
