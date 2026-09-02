#pragma once

#include <msctf.h>
#include <windows.h>

#include <cstddef>

// TSF does not draw composition styling by itself: the TIP declares its
// attributes, tags each composition segment with the matching GUID atom,
// and the app renders them.

namespace MacishType::Windows {

struct DisplayAttributeDescriptor {
    const GUID *guid;
    const wchar_t *description;
    TF_DA_LINESTYLE lineStyle;
    BOOL boldLine;
    TF_DA_ATTR_INFO attribute;
};

// Indices into the descriptor table, in the composition op's wire order.
inline constexpr size_t c_ComposingAttribute = 0;
inline constexpr size_t c_StagedAttribute = 1;
inline constexpr size_t c_EmphasisAttribute = 2;
inline constexpr size_t c_DisplayAttributeCount = 3;

const DisplayAttributeDescriptor &DisplayAttributeAt(size_t index);
// nullptr when the GUID names none of ours.
const DisplayAttributeDescriptor *FindDisplayAttribute(REFGUID guid);

class DisplayAttributeInfo : public ITfDisplayAttributeInfo {
public:
    explicit DisplayAttributeInfo(
        const DisplayAttributeDescriptor &descriptor)
        : _descriptor(descriptor) {}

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
    const DisplayAttributeDescriptor &_descriptor;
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
    size_t _index = 0;
};

} // namespace MacishType::Windows
