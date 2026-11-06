#include "TextBoxProvider.h"

#include <UIAutomation.h>
#include <wrl/implements.h>

#include <cwchar>

#pragma comment(lib, "uiautomationcore")

namespace MacishType::Windows {

namespace {

// A text box's edit window as UI Automation sees it: a number box always, as
// a spinner over its range the way a WinUI NumberBox is; a plain box only
// while disabled, which its edit window alone would report as enabled. The
// window's own host provider supplies position, focus and the rest.
class TextBoxProvider
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          IRawElementProviderSimple, IRangeValueProvider, IValueProvider> {
public:
    TextBoxProvider(int id, HWND edit) : _id(id), _edit(edit) {}

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *options) override {
        *options = c_ProviderOptions;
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
                                    VARIANT *out) override {
        out->vt = VT_EMPTY;
        TextBox *box = Resolve();
        if (box == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (property == UIA_ControlTypePropertyId) {
            out->vt = VT_I4;
            out->lVal = box->IsNumber() ? UIA_SpinnerControlTypeId
                                        : UIA_EditControlTypeId;
        } else if (property == UIA_NamePropertyId) {
            out->vt = VT_BSTR;
            out->bstrVal = SysAllocString(box->name.c_str());
        } else if (property == UIA_IsKeyboardFocusablePropertyId ||
                   property == UIA_IsEnabledPropertyId) {
            // The edit has no WS_TABSTOP and stays enabled while its box is
            // disabled, so its window alone would answer both wrongly.
            out->vt = VT_BOOL;
            out->boolVal = box->IsEnabled() ? VARIANT_TRUE : VARIANT_FALSE;
        }
        return S_OK;
    }
    IFACEMETHODIMP
    get_HostRawElementProvider(IRawElementProviderSimple **out) override {
        return UiaHostProviderFromHwnd(_edit, out);
    }

    // IRangeValueProvider
    IFACEMETHODIMP SetValue(double number) override {
        TextBox *box = Resolve();
        if (HRESULT result = ActionStatus(box); FAILED(result)) {
            return result;
        }
        // Clamped into the range, as a WinUI NumberBox does.
        box->SetNumber(number);
        box->Commit();
        return S_OK;
    }
    IFACEMETHODIMP get_Value(double *out) override {
        TextBox *box = Resolve();
        *out = box ? box->Number() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL *readOnly) override {
        TextBox *box = Resolve();
        *readOnly = box && !box->IsEnabled();
        return S_OK;
    }
    IFACEMETHODIMP get_Maximum(double *out) override {
        TextBox *box = Resolve();
        *out = box ? box->Maximum() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_Minimum(double *out) override {
        TextBox *box = Resolve();
        *out = box ? box->Minimum() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    // The steps the arrow and page keys take.
    IFACEMETHODIMP get_LargeChange(double *out) override {
        TextBox *box = Resolve();
        *out = box ? 10 * box->StepSize() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_SmallChange(double *out) override {
        TextBox *box = Resolve();
        *out = box ? box->StepSize() : 0;
        return box ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR text) override {
        TextBox *box = Resolve();
        if (HRESULT result = ActionStatus(box); FAILED(result)) {
            return result;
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
    result = UiaReturnRawElementProvider(
        edit, wParam, lParam,
        Microsoft::WRL::Make<TextBoxProvider>(box->id, edit).Get());
    return true;
}

void RaiseNumberChanged(TextBox *box, double before, double after) {
    if (!UiaClientsAreListening()) {
        return;
    }
    ComPtr<TextBoxProvider> provider =
        Microsoft::WRL::Make<TextBoxProvider>(box->id, box->FocusWindow());
    VARIANT oldNumber{};
    oldNumber.vt = VT_R8;
    oldNumber.dblVal = before;
    VARIANT newNumber{};
    newNumber.vt = VT_R8;
    newNumber.dblVal = after;
    UiaRaiseAutomationPropertyChangedEvent(
        provider.Get(), UIA_RangeValueValuePropertyId, oldNumber, newNumber);
    VARIANT oldText{};
    oldText.vt = VT_BSTR;
    oldText.bstrVal = SysAllocString(box->Format(before).c_str());
    VARIANT newText{};
    newText.vt = VT_BSTR;
    newText.bstrVal = SysAllocString(box->Text().c_str());
    UiaRaiseAutomationPropertyChangedEvent(
        provider.Get(), UIA_ValueValuePropertyId, oldText, newText);
    VariantClear(&oldText);
    VariantClear(&newText);
}

} // namespace MacishType::Windows
