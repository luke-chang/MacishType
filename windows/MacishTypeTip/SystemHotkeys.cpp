#include "SystemHotkeys.h"

#include "../Common/TextServiceSettings.h"
#include "../Common/ToggleHotkeys.h"

namespace MacishType::Windows {

bool CtrlShiftCyclesEngines() {
    return ReadTextServiceSettings().ctrlShiftCyclesEngines &&
           !SystemHoldsCtrlShift(HKEY_CURRENT_USER);
}

} // namespace MacishType::Windows
