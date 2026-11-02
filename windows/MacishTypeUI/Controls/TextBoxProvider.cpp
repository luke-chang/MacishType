#include "TextBoxProvider.h"

#include <UIAutomation.h>

#include <cwchar>

#pragma comment(lib, "uiautomationcore")

namespace MacishType::Windows {

namespace {

// A text box's edit window as UI Automation sees it: a number box always, as
// a spinner over its range the way a WinUI NumberBox is; a plain box only
// while disabled, which its edit window alone would report as enabled. The
// window's own host provider supplies position, focus and the rest.
class TextBoxProvider : public IRawElementProviderSimple,
                        public IRangeValueProvider,
                        public IValueProvider {
public:
    TextBoxProvider(int id, HWND edit) : _id(id), _edit(edit) {}

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&_references);
    }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG count = InterlockedDecrement(&_references);
        if (count == 0) {
            delete this;
        }
        return count;
    }
    IFACEMETHODIMP QueryInterface(REFIID iid, void **out) override {
        if (iid == __uuidof(IUnknown) ||
            iid == __uuidof(IRawElementProviderSimple)) {
            *out = static_cast<IRawElementProviderSimple *>(this);
        } else if (iid == __uuidof(IRangeValueProvider)) {
            *out = static_cast<IRangeValueProvider *>(this);
        } else if (iid == __uuidof(IValueProvider)) {
            *out = static_cast<IValueProvider *>(this);
        } else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *options) override {
        *options =
            static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider |
                                         ProviderOptions_UseComThreading);
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID pattern,
                                      IUnknown **out) override {
        *out = nullptr;
        if (Resolve() == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (pattern == UIA_RangeValuePatternId && Resolve()->IsNumber()) {
            *out = static_cast<IRangeValueProvider *>(this);
        } else if (pattern == UIA_ValuePatternId) {
            *out = static_cast<IValueProvider *>(this);
        }
        if (*out) {
            AddRef();
        }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID property,
                                    VARIANT *value) override {
        value->vt = VT_EMPTY;
        TextBox *box = Resolve();
        if (box == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (property == UIA_ControlTypePropertyId) {
            value->vt = VT_I4;
            value->lVal = box->IsNumber() ? UIA_SpinnerControlTypeId
                                          : UIA_EditControlTypeId;
        } else if (property == UIA_NamePropertyId) {
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocString(box->name.c_str());
        } else if (property == UIA_IsKeyboardFocusablePropertyId ||
                   property == UIA_IsEnabledPropertyId) {
            // The edit has no WS_TABSTOP and stays enabled while its box is
            // disabled, so its window alone would answer both wrongly.
            value->vt = VT_BOOL;
            value->boolVal = box->IsEnabled() ? VARIANT_TRUE : VARIANT_FALSE;
        }
        return S_OK;
    }
    IFACEMETHODIMP
    get_HostRawElementProvider(IRawElementProviderSimple **out) override {
        return UiaHostProviderFromHwnd(_edit, out);
    }

    // IRangeValueProvider
    IFACEMETHODIMP SetValue(double value) override {
        TextBox *box = Resolve();
        if (box == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        // Clamped into the range, as a WinUI NumberBox does.
        box->SetNumber(value);
        return S_OK;
    }
    IFACEMETHODIMP get_Value(double *value) override {
        TextBox *box = Resolve();
        *value = box ? box->Number() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL *readOnly) override {
        TextBox *box = Resolve();
        *readOnly = box && !box->IsEnabled();
        return S_OK;
    }
    IFACEMETHODIMP get_Maximum(double *value) override {
        TextBox *box = Resolve();
        *value = box ? box->Maximum() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_Minimum(double *value) override {
        TextBox *box = Resolve();
        *value = box ? box->Minimum() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    // The steps the arrow and page keys take.
    IFACEMETHODIMP get_LargeChange(double *value) override {
        TextBox *box = Resolve();
        *value = box ? 10 * box->StepSize() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_SmallChange(double *value) override {
        TextBox *box = Resolve();
        *value = box ? box->StepSize() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR text) override {
        TextBox *box = Resolve();
        if (box == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        box->SetText(text);
        return S_OK;
    }
    IFACEMETHODIMP get_Value(BSTR *text) override {
        TextBox *box = Resolve();
        *text = SysAllocString(box ? box->Text().c_str() : L"");
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

private:
    TextBox *Resolve() const {
        return dynamic_cast<TextBox *>(FindWidget(_id));
    }
    LONG _references = 1;
    int _id;
    HWND _edit;
};

} // namespace

bool TextBoxGetObject(TextBox *box, WPARAM wParam, LPARAM lParam,
                      LRESULT &result) {
    if (static_cast<long>(lParam) != static_cast<long>(UiaRootObjectId) ||
        (!box->IsNumber() && box->IsEnabled())) {
        return false;
    }
    HWND edit = box->FocusWindow();
    auto *provider = new TextBoxProvider(box->id, edit);
    result = UiaReturnRawElementProvider(edit, wParam, lParam, provider);
    provider->Release();
    return true;
}

void RaiseNumberChanged(TextBox *box, double before, double after) {
    if (!UiaClientsAreListening()) {
        return;
    }
    auto *provider = new TextBoxProvider(box->id, box->FocusWindow());
    VARIANT oldNumber{};
    oldNumber.vt = VT_R8;
    oldNumber.dblVal = before;
    VARIANT newNumber{};
    newNumber.vt = VT_R8;
    newNumber.dblVal = after;
    UiaRaiseAutomationPropertyChangedEvent(
        provider, UIA_RangeValueValuePropertyId, oldNumber, newNumber);
    wchar_t previous[64];
    swprintf_s(previous, L"%g", before);
    VARIANT oldText{};
    oldText.vt = VT_BSTR;
    oldText.bstrVal = SysAllocString(previous);
    VARIANT newText{};
    newText.vt = VT_BSTR;
    newText.bstrVal = SysAllocString(box->Text().c_str());
    UiaRaiseAutomationPropertyChangedEvent(provider, UIA_ValueValuePropertyId,
                                           oldText, newText);
    VariantClear(&oldText);
    VariantClear(&newText);
    provider->Release();
}

} // namespace MacishType::Windows
