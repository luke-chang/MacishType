#include "DisplayAttribute.h"

#include <new>

#include "Guids.h"

extern LONG g_moduleRefCount; // DllMain.cpp

namespace MacishType::Windows {

namespace {

constexpr DisplayAttributeDescriptor
    c_descriptors[c_DisplayAttributeCount] = {
        {&c_DisplayAttributeGuid, L"MacishType composing text", TF_LS_DOT,
         FALSE, TF_ATTR_INPUT},
        {&c_EmphasisAttributeGuid, L"MacishType emphasized text",
         TF_LS_SOLID, TRUE, TF_ATTR_TARGET_CONVERTED},
};

} // namespace

const DisplayAttributeDescriptor &DisplayAttributeAt(size_t index) {
    return c_descriptors[index];
}

const DisplayAttributeDescriptor *FindDisplayAttribute(REFGUID guid) {
    for (const DisplayAttributeDescriptor &descriptor : c_descriptors) {
        if (IsEqualGUID(guid, *descriptor.guid)) {
            return &descriptor;
        }
    }
    return nullptr;
}

// DisplayAttributeInfo ---------------------------------------------------------

DisplayAttributeInfo::DisplayAttributeInfo(
    const DisplayAttributeDescriptor &descriptor)
    : _descriptor(descriptor) {
    InterlockedIncrement(&g_moduleRefCount);
}

DisplayAttributeInfo::~DisplayAttributeInfo() {
    InterlockedDecrement(&g_moduleRefCount);
}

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
    *guid = *_descriptor.guid;
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::GetDescription(BSTR *description) {
    if (description == nullptr) {
        return E_INVALIDARG;
    }
    *description = SysAllocString(_descriptor.description);
    return *description != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP
DisplayAttributeInfo::GetAttributeInfo(TF_DISPLAYATTRIBUTE *attribute) {
    if (attribute == nullptr) {
        return E_INVALIDARG;
    }
    *attribute = {};
    attribute->lsStyle = _descriptor.lineStyle;
    attribute->fBoldLine = _descriptor.boldLine;
    attribute->crLine.type = TF_CT_NONE;
    attribute->crText.type = TF_CT_NONE;
    attribute->crBk.type = TF_CT_NONE;
    attribute->bAttr = _descriptor.attribute;
    return S_OK;
}

// EnumDisplayAttributeInfo -----------------------------------------------------

EnumDisplayAttributeInfo::EnumDisplayAttributeInfo() {
    InterlockedIncrement(&g_moduleRefCount);
}

EnumDisplayAttributeInfo::~EnumDisplayAttributeInfo() {
    InterlockedDecrement(&g_moduleRefCount);
}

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
    while (copied < count && _index < c_DisplayAttributeCount) {
        auto *attribute = new (std::nothrow)
            DisplayAttributeInfo(DisplayAttributeAt(_index));
        if (attribute == nullptr) {
            while (copied > 0) {
                info[--copied]->Release();
            }
            if (fetched != nullptr) {
                *fetched = 0;
            }
            return E_OUTOFMEMORY;
        }
        info[copied] = attribute;
        ++copied;
        ++_index;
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
    return _index <= c_DisplayAttributeCount ? S_OK : S_FALSE;
}

} // namespace MacishType::Windows
