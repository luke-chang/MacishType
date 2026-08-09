#pragma once

#include <msctf.h>
#include <windows.h>

// TSF does not draw composition underlines by itself: the TIP declares an
// attribute (dotted underline), tags the composition range with its GUID
// atom, and the app renders it.

namespace MacishType::Windows {

class DisplayAttributeInfo : public ITfDisplayAttributeInfo {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP GetGUID(GUID *guid) override;
    STDMETHODIMP GetDescription(BSTR *description) override;
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE *attribute) override;
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE *) override {
        return E_NOTIMPL;
    }
    STDMETHODIMP Reset() override { return S_OK; }

private:
    virtual ~DisplayAttributeInfo() = default;
    LONG _refCount = 1;
};

class EnumDisplayAttributeInfo : public IEnumTfDisplayAttributeInfo {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo **enumerator) override;
    STDMETHODIMP Next(ULONG count, ITfDisplayAttributeInfo **info,
                      ULONG *fetched) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Skip(ULONG count) override;

private:
    virtual ~EnumDisplayAttributeInfo() = default;
    LONG _refCount = 1;
    ULONG _index = 0;
};

} // namespace MacishType::Windows
