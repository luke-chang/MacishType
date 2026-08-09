#include "DisplayAttribute.h"

#include <new>

#include "Guids.h"

extern LONG g_moduleRefCount; // DllMain.cpp

namespace MacishType::Windows {

// DisplayAttributeInfo ---------------------------------------------------------

STDMETHODIMP DisplayAttributeInfo::QueryInterface(REFIID riid,
                                                  void **object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfDisplayAttributeInfo)) {
        *object = static_cast<ITfDisplayAttributeInfo *>(this);
        AddRef();
        return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) DisplayAttributeInfo::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) DisplayAttributeInfo::Release() {
    LONG count = InterlockedDecrement(&_refCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

STDMETHODIMP DisplayAttributeInfo::GetGUID(GUID *guid) {
    if (guid == nullptr) {
        return E_INVALIDARG;
    }
    *guid = c_DisplayAttributeGuid;
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::GetDescription(BSTR *description) {
    if (description == nullptr) {
        return E_INVALIDARG;
    }
    *description = SysAllocString(L"MacishType composing text");
    return *description != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP
DisplayAttributeInfo::GetAttributeInfo(TF_DISPLAYATTRIBUTE *attribute) {
    if (attribute == nullptr) {
        return E_INVALIDARG;
    }
    *attribute = {};
    attribute->lsStyle = TF_LS_DOT;
    attribute->crLine.type = TF_CT_NONE;
    attribute->crText.type = TF_CT_NONE;
    attribute->crBk.type = TF_CT_NONE;
    attribute->bAttr = TF_ATTR_INPUT;
    return S_OK;
}

// EnumDisplayAttributeInfo -----------------------------------------------------

STDMETHODIMP EnumDisplayAttributeInfo::QueryInterface(REFIID riid,
                                                      void **object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_IEnumTfDisplayAttributeInfo)) {
        *object = static_cast<IEnumTfDisplayAttributeInfo *>(this);
        AddRef();
        return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::Release() {
    LONG count = InterlockedDecrement(&_refCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

STDMETHODIMP
EnumDisplayAttributeInfo::Clone(IEnumTfDisplayAttributeInfo **enumerator) {
    if (enumerator == nullptr) {
        return E_INVALIDARG;
    }
    auto *clone = new (std::nothrow) EnumDisplayAttributeInfo();
    if (clone == nullptr) {
        return E_OUTOFMEMORY;
    }
    clone->_index = _index;
    *enumerator = clone;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Next(ULONG count,
                                            ITfDisplayAttributeInfo **info,
                                            ULONG *fetched) {
    ULONG copied = 0;
    if (info == nullptr) {
        return E_INVALIDARG;
    }
    if (count > 0 && _index == 0) {
        auto *attribute = new (std::nothrow) DisplayAttributeInfo();
        if (attribute == nullptr) {
            return E_OUTOFMEMORY;
        }
        info[0] = attribute;
        copied = 1;
        _index = 1;
    }
    if (fetched != nullptr) {
        *fetched = copied;
    }
    return copied == count ? S_OK : S_FALSE;
}

STDMETHODIMP EnumDisplayAttributeInfo::Reset() {
    _index = 0;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Skip(ULONG count) {
    _index += count;
    return _index <= 1 ? S_OK : S_FALSE;
}

} // namespace MacishType::Windows
