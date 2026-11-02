#include "Widgets.h"

#include <UIAutomation.h>

#include <algorithm>

#include "NavigationView.h"

#pragma comment(lib, "uiautomationcore")

namespace MacishType::Windows {

namespace {

// Adds the widget, or in its place its exposed descendants.
void AppendExposed(Widget *widget, std::vector<Widget *> &out) {
    if (widget->ControlType() != 0) {
        out.push_back(widget);
        return;
    }
    for (auto &child : widget->children) {
        if (widget->ShowsChild(child.get())) {
            AppendExposed(child.get(), out);
        }
    }
}

std::vector<Widget *> ExposedChildren(Widget *widget) {
    std::vector<Widget *> out;
    for (auto &child : widget->children) {
        if (widget->ShowsChild(child.get())) {
            AppendExposed(child.get(), out);
        }
    }
    return out;
}

std::vector<Widget *> RootChildren() {
    std::vector<Widget *> out;
    if (Widget *root = TheApp().root.get()) {
        AppendExposed(root, out);
    }
    return out;
}

Widget *ExposedParent(Widget *widget) {
    for (Widget *ancestor = widget->parent; ancestor;
         ancestor = ancestor->parent) {
        if (ancestor->ControlType() != 0) {
            return ancestor;
        }
    }
    return nullptr;
}

// Scrolled out of what its ancestors show.
bool Offscreen(Widget *widget) {
    std::optional<D2D1_RECT_F> clip = ClipOf(widget);
    if (!clip) {
        return false;
    }
    D2D1_RECT_F rect = TheApp().ToWindow(widget, widget->bounds);
    return rect.bottom <= clip->top || rect.top >= clip->bottom;
}

class RootProvider;
RootProvider *Root();
IRawElementProviderFragment *ProviderFor(Widget *widget);

class ElementProvider : public IRawElementProviderSimple,
                        public IRawElementProviderFragment,
                        public IInvokeProvider,
                        public IToggleProvider,
                        public IExpandCollapseProvider,
                        public ISelectionItemProvider,
                        public IValueProvider {
public:
    explicit ElementProvider(int id) : _id(id) {}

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
        } else if (iid == __uuidof(IRawElementProviderFragment)) {
            *out = static_cast<IRawElementProviderFragment *>(this);
        } else if (iid == __uuidof(IInvokeProvider)) {
            *out = static_cast<IInvokeProvider *>(this);
        } else if (iid == __uuidof(IToggleProvider)) {
            *out = static_cast<IToggleProvider *>(this);
        } else if (iid == __uuidof(IExpandCollapseProvider)) {
            *out = static_cast<IExpandCollapseProvider *>(this);
        } else if (iid == __uuidof(ISelectionItemProvider)) {
            *out = static_cast<ISelectionItemProvider *>(this);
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
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (widget->Supports(pattern)) {
            *out = static_cast<IRawElementProviderSimple *>(this);
            AddRef();
        }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID property,
                                    VARIANT *value) override {
        value->vt = VT_EMPTY;
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        switch (property) {
        case UIA_ControlTypePropertyId:
            value->vt = VT_I4;
            value->lVal = widget->ControlType();
            break;
        case UIA_NamePropertyId:
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocString(widget->name.c_str());
            break;
        case UIA_IsKeyboardFocusablePropertyId:
            value->vt = VT_BOOL;
            value->boolVal = widget->Focusable() ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_HasKeyboardFocusPropertyId:
            value->vt = VT_BOOL;
            value->boolVal = widget->Focused() && GetFocus() == TheApp().window
                                 ? VARIANT_TRUE
                                 : VARIANT_FALSE;
            break;
        case UIA_IsEnabledPropertyId:
            value->vt = VT_BOOL;
            value->boolVal = widget->IsEnabled() ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsOffscreenPropertyId:
            value->vt = VT_BOOL;
            value->boolVal = Offscreen(widget) ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_AutomationIdPropertyId: {
            value->vt = VT_BSTR;
            value->bstrVal =
                SysAllocString((L"w" + std::to_wstring(widget->id)).c_str());
            break;
        }
        case UIA_FrameworkIdPropertyId:
            value->vt = VT_BSTR;
            value->bstrVal = SysAllocString(L"MacishTypeUI");
            break;
        }
        return S_OK;
    }
    IFACEMETHODIMP
    get_HostRawElementProvider(IRawElementProviderSimple **out) override {
        *out = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction,
                            IRawElementProviderFragment **out) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY **out) override {
        int runtimeId[] = {UiaAppendRuntimeId, _id};
        *out = SafeArrayCreateVector(VT_I4, 0, 2);
        for (LONG i = 0; i < 2; i++) {
            SafeArrayPutElement(*out, &i, &runtimeId[i]);
        }
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect *out) override {
        *out = {};
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (Offscreen(widget)) {
            return S_OK;
        }
        RECT rect = TheApp().ToScreenPixels(widget, widget->bounds);
        *out = {static_cast<double>(rect.left), static_cast<double>(rect.top),
                static_cast<double>(rect.right - rect.left),
                static_cast<double>(rect.bottom - rect.top)};
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY **out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (Widget *widget = Resolve()) {
            SetFocusWidget(widget, true);
        }
        return S_OK;
    }
    IFACEMETHODIMP
    get_FragmentRoot(IRawElementProviderFragmentRoot **out) override;

    // IInvokeProvider
    IFACEMETHODIMP Invoke() override {
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        widget->Activate();
        return S_OK;
    }

    // IToggleProvider
    IFACEMETHODIMP Toggle() override {
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        widget->Toggle();
        return S_OK;
    }
    IFACEMETHODIMP get_ToggleState(ToggleState *state) override {
        Widget *widget = Resolve();
        *state = widget ? widget->GetToggleState() : ToggleState_Off;
        return widget ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // IExpandCollapseProvider
    IFACEMETHODIMP Expand() override { return SetExpanded(true); }
    IFACEMETHODIMP Collapse() override { return SetExpanded(false); }
    IFACEMETHODIMP
    get_ExpandCollapseState(ExpandCollapseState *state) override {
        Widget *widget = Resolve();
        *state =
            widget ? widget->GetExpandState() : ExpandCollapseState_LeafNode;
        return widget ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // ISelectionItemProvider
    IFACEMETHODIMP Select() override { return Invoke(); }
    IFACEMETHODIMP AddToSelection() override { return Invoke(); }
    IFACEMETHODIMP RemoveFromSelection() override {
        return UIA_E_INVALIDOPERATION;
    }
    IFACEMETHODIMP get_IsSelected(BOOL *selected) override {
        Widget *widget = Resolve();
        *selected = widget && widget->IsSelected();
        return widget ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP
    get_SelectionContainer(IRawElementProviderSimple **out) override {
        *out = nullptr;
        Widget *widget = Resolve();
        Widget *container = widget ? ExposedParent(widget) : nullptr;
        if (container) {
            IRawElementProviderFragment *fragment = ProviderFor(container);
            fragment->QueryInterface(IID_PPV_ARGS(out));
            fragment->Release();
        }
        return S_OK;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR) override { return UIA_E_INVALIDOPERATION; }
    IFACEMETHODIMP get_Value(BSTR *value) override {
        Widget *widget = Resolve();
        *value = SysAllocString(widget ? widget->Value().c_str() : L"");
        return widget ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL *readOnly) override {
        *readOnly = TRUE;
        return S_OK;
    }

private:
    Widget *Resolve() const { return FindWidget(_id); }
    HRESULT SetExpanded(bool expanded) {
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        widget->SetExpanded(expanded);
        return S_OK;
    }
    LONG _references = 1;
    int _id;
};

class RootProvider : public IRawElementProviderSimple,
                     public IRawElementProviderFragment,
                     public IRawElementProviderFragmentRoot {
public:
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP QueryInterface(REFIID iid, void **out) override {
        if (iid == __uuidof(IUnknown) ||
            iid == __uuidof(IRawElementProviderSimple)) {
            *out = static_cast<IRawElementProviderSimple *>(this);
        } else if (iid == __uuidof(IRawElementProviderFragment)) {
            *out = static_cast<IRawElementProviderFragment *>(this);
        } else if (iid == __uuidof(IRawElementProviderFragmentRoot)) {
            *out = static_cast<IRawElementProviderFragmentRoot *>(this);
        } else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        return S_OK;
    }
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *options) override {
        *options =
            static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider |
                                         ProviderOptions_UseComThreading);
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown **out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID, VARIANT *value) override {
        value->vt = VT_EMPTY;
        return S_OK;
    }
    IFACEMETHODIMP
    get_HostRawElementProvider(IRawElementProviderSimple **out) override {
        return UiaHostProviderFromHwnd(TheApp().window, out);
    }
    IFACEMETHODIMP Navigate(NavigateDirection direction,
                            IRawElementProviderFragment **out) override {
        *out = nullptr;
        if (direction == NavigateDirection_FirstChild ||
            direction == NavigateDirection_LastChild) {
            auto children = RootChildren();
            if (!children.empty()) {
                *out = ProviderFor(direction == NavigateDirection_FirstChild
                                       ? children.front()
                                       : children.back());
            }
        }
        return S_OK;
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY **out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect *out) override {
        *out = {};
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY **out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override { return S_OK; }
    IFACEMETHODIMP
    get_FragmentRoot(IRawElementProviderFragmentRoot **out) override {
        *out = this;
        return S_OK;
    }
    IFACEMETHODIMP
    ElementProviderFromPoint(double x, double y,
                             IRawElementProviderFragment **out) override {
        *out = nullptr;
        App &app = TheApp();
        POINT point{static_cast<LONG>(x), static_cast<LONG>(y)};
        ScreenToClient(app.window, &point);
        Widget *hit = WidgetAt(ToEpx(point));
        while (hit && hit->ControlType() == 0) {
            hit = hit->parent;
        }
        if (hit) {
            *out = ProviderFor(hit);
        }
        return S_OK;
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment **out) override {
        *out = nullptr;
        Widget *focused = TheApp().focused;
        if (focused && focused->ControlType() != 0 && !focused->FocusWindow()) {
            *out = ProviderFor(focused);
        }
        return S_OK;
    }
};

RootProvider *Root() {
    static RootProvider root;
    return &root;
}

IRawElementProviderFragment *ProviderFor(Widget *widget) {
    return new ElementProvider(widget->id);
}

IFACEMETHODIMP ElementProvider::Navigate(NavigateDirection direction,
                                         IRawElementProviderFragment **out) {
    *out = nullptr;
    Widget *widget = Resolve();
    if (widget == nullptr) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    Widget *parent = ExposedParent(widget);
    switch (direction) {
    case NavigateDirection_Parent:
        if (parent) {
            *out = ProviderFor(parent);
        } else {
            *out = Root();
        }
        break;
    case NavigateDirection_NextSibling:
    case NavigateDirection_PreviousSibling: {
        auto siblings = parent ? ExposedChildren(parent) : RootChildren();
        auto at = std::find(siblings.begin(), siblings.end(), widget);
        if (at == siblings.end()) {
            break;
        }
        if (direction == NavigateDirection_NextSibling &&
            at + 1 != siblings.end()) {
            *out = ProviderFor(*(at + 1));
        } else if (direction == NavigateDirection_PreviousSibling &&
                   at != siblings.begin()) {
            *out = ProviderFor(*(at - 1));
        }
        break;
    }
    case NavigateDirection_FirstChild:
    case NavigateDirection_LastChild: {
        auto children = ExposedChildren(widget);
        if (!children.empty()) {
            *out = ProviderFor(direction == NavigateDirection_FirstChild
                                   ? children.front()
                                   : children.back());
        }
        break;
    }
    }
    return S_OK;
}

IFACEMETHODIMP
ElementProvider::get_FragmentRoot(IRawElementProviderFragmentRoot **out) {
    *out = Root();
    return S_OK;
}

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

LRESULT HandleGetObject(HWND window, WPARAM wParam, LPARAM lParam) {
    if (static_cast<long>(lParam) == static_cast<long>(UiaRootObjectId)) {
        return UiaReturnRawElementProvider(window, wParam, lParam, Root());
    }
    return DefWindowProcW(window, WM_GETOBJECT, wParam, lParam);
}

void RaiseFocusChanged(Widget *widget) {
    if (widget == nullptr || widget->ControlType() == 0 ||
        !UiaClientsAreListening()) {
        return;
    }
    IRawElementProviderFragment *provider = ProviderFor(widget);
    ComPtr<IRawElementProviderSimple> simple;
    provider->QueryInterface(IID_PPV_ARGS(&simple));
    UiaRaiseAutomationEvent(simple.Get(), UIA_AutomationFocusChangedEventId);
    provider->Release();
}

void RaiseToggleChanged(Widget *widget, ToggleState before, ToggleState after) {
    if (!UiaClientsAreListening()) {
        return;
    }
    IRawElementProviderFragment *provider = ProviderFor(widget);
    ComPtr<IRawElementProviderSimple> simple;
    provider->QueryInterface(IID_PPV_ARGS(&simple));
    VARIANT oldValue{};
    oldValue.vt = VT_I4;
    oldValue.lVal = before;
    VARIANT newValue{};
    newValue.vt = VT_I4;
    newValue.lVal = after;
    UiaRaiseAutomationPropertyChangedEvent(
        simple.Get(), UIA_ToggleToggleStatePropertyId, oldValue, newValue);
    provider->Release();
}

void RaiseStructureChanged() {
    if (!UiaClientsAreListening()) {
        return;
    }
    UiaRaiseStructureChangedEvent(
        Root(), StructureChangeType_ChildrenInvalidated, nullptr, 0);
}

} // namespace MacishType::Windows
