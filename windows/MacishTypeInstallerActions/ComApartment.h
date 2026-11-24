#pragma once

#include <objbase.h>

namespace MacishType::Windows {

// Joins the calling thread to a COM apartment of the given kind for its
// lifetime. The thread a custom action runs on may have joined an apartment
// of the other kind already; either serves.
class ComApartment {
public:
    explicit ComApartment(DWORD kind)
        : _result(CoInitializeEx(nullptr, kind)) {}
    ~ComApartment() {
        if (SUCCEEDED(_result)) {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment &) = delete;
    ComApartment &operator=(const ComApartment &) = delete;

    bool Usable() const {
        return SUCCEEDED(_result) || _result == RPC_E_CHANGED_MODE;
    }

private:
    HRESULT _result;
};

} // namespace MacishType::Windows
