#include "SystemHotkeys.h"

#include "../Common/ToggleHotkeys.h"

namespace MacishType::Windows {

bool SystemHoldsCtrlShift() {
    return SystemHoldsCtrlShift(HKEY_CURRENT_USER);
}

} // namespace MacishType::Windows
