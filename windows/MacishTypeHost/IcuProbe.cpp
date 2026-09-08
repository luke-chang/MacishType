#include "IcuProbe.h"

#include <windows.h>

#include <delayimp.h>

namespace MacishType::Windows {

namespace {

// Delay-load import failures arrive as SEH exceptions, not C++ ones;
// anything but the two delay-load codes keeps propagating.
int DelayLoadFilter(unsigned long code) {
    return code == VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND) ||
                   code == VcppException(ERROR_SEVERITY_ERROR,
                                         ERROR_PROC_NOT_FOUND)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

// Nothing in this frame may need destruction: __try cannot share a frame
// with unwinding.
bool ProbeIcu(IntlCache &cache) {
    bool usable = false;
    __try {
        usable = warmGraphemeSegmenter(cache);
    } __except (DelayLoadFilter(GetExceptionCode())) {
    }
    if (!usable) {
        cache.markIcuUnusable();
    }
    return usable;
}

} // namespace MacishType::Windows
