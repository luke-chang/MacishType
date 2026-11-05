#include "Uia.h"

#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <string>
#include <vector>

#include "Widget.h"
#include "Window.h"

#pragma comment(lib, "uiautomationcore")

namespace MacishType::Windows {

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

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

std::vector<Widget *> RootChildren(const Window *window) {
    std::vector<Widget *> out;
    if (window != nullptr && window->Root() != nullptr) {
        AppendExposed(window->Root(), out);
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
    D2D1_POINT_2F origin = OriginOf(widget);
    return widget->bounds.bottom + origin.y <= clip->top ||
           widget->bounds.top + origin.y >= clip->bottom;
}

class ElementProvider;
ComPtr<ElementProvider> ProviderFor(Widget *widget);

// The root of the widget's window as a fragment, with a reference; none
// while the widget shows in no window.
template <typename T> T *RootOf(Widget *widget) {
    Window *window = widget->OwnerWindow();
    T *root = nullptr;
    if (window != nullptr) {
        window->AutomationRoot()->QueryInterface(IID_PPV_ARGS(&root));
    }
    return root;
}

class ElementProvider
    : public RuntimeClass<
          RuntimeClassFlags<ClassicCom>, IRawElementProviderSimple,
          IRawElementProviderFragment, IInvokeProvider, IToggleProvider,
          IExpandCollapseProvider, ISelectionProvider, ISelectionItemProvider,
          IValueProvider> {
public:
    explicit ElementProvider(int id) : _id(id) {}

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *options) override {
        *options = c_ProviderOptions;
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
                                    VARIANT *out) override {
        out->vt = VT_EMPTY;
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        switch (property) {
        case UIA_ControlTypePropertyId:
            out->vt = VT_I4;
            out->lVal = widget->ControlType();
            break;
        case UIA_NamePropertyId:
            out->vt = VT_BSTR;
            out->bstrVal = SysAllocString(widget->name.c_str());
            break;
        case UIA_IsKeyboardFocusablePropertyId:
            out->vt = VT_BOOL;
            out->boolVal =
                widget->Focusable() && widget->IsEnabled() && IsShown(widget)
                    ? VARIANT_TRUE
                    : VARIANT_FALSE;
            break;
        case UIA_HasKeyboardFocusPropertyId: {
            Window *window = widget->OwnerWindow();
            out->vt = VT_BOOL;
            out->boolVal = widget->Focused() && window != nullptr &&
                                   GetFocus() == window->Hwnd()
                               ? VARIANT_TRUE
                               : VARIANT_FALSE;
            break;
        }
        case UIA_IsEnabledPropertyId:
            out->vt = VT_BOOL;
            out->boolVal = widget->IsEnabled() ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsOffscreenPropertyId:
            out->vt = VT_BOOL;
            out->boolVal = Offscreen(widget) ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_AutomationIdPropertyId:
            out->vt = VT_BSTR;
            out->bstrVal =
                SysAllocString((L"w" + std::to_wstring(widget->id)).c_str());
            break;
        case UIA_FrameworkIdPropertyId:
            out->vt = VT_BSTR;
            out->bstrVal = SysAllocString(L"MacishTypeUI");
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
        Window *window = widget->OwnerWindow();
        if (window == nullptr || Offscreen(widget)) {
            return S_OK;
        }
        RECT rect = window->ToScreenPixels(widget, widget->bounds);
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
        Widget *widget = Resolve();
        if (HRESULT result = ActionStatus(widget); FAILED(result)) {
            return result;
        }
        if (Window *window = widget->OwnerWindow()) {
            window->SetFocusWidget(widget, true);
        }
        return S_OK;
    }
    IFACEMETHODIMP
    get_FragmentRoot(IRawElementProviderFragmentRoot **out) override {
        Widget *widget = Resolve();
        *out = widget != nullptr
                   ? RootOf<IRawElementProviderFragmentRoot>(widget)
                   : nullptr;
        return widget != nullptr ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }

    // IInvokeProvider
    IFACEMETHODIMP Invoke() override {
        Widget *widget = Resolve();
        if (HRESULT result = ActionStatus(widget); FAILED(result)) {
            return result;
        }
        widget->Activate();
        return S_OK;
    }

    // IToggleProvider
    IFACEMETHODIMP Toggle() override {
        Widget *widget = Resolve();
        if (HRESULT result = ActionStatus(widget); FAILED(result)) {
            return result;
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

    // ISelectionProvider, for a group whose exposed children are its
    // choices, one of them chosen.
    IFACEMETHODIMP GetSelection(SAFEARRAY **out) override {
        *out = nullptr;
        Widget *widget = Resolve();
        if (widget == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        std::vector<Widget *> chosen = ExposedChildren(widget);
        std::erase_if(chosen,
                      [](const Widget *child) { return !child->IsSelected(); });
        *out = SafeArrayCreateVector(VT_UNKNOWN, 0,
                                     static_cast<ULONG>(chosen.size()));
        if (*out == nullptr) {
            return E_OUTOFMEMORY;
        }
        for (LONG i = 0; i < static_cast<LONG>(chosen.size()); i++) {
            ComPtr<IRawElementProviderSimple> provider =
                ProviderFor(chosen[static_cast<size_t>(i)]);
            SafeArrayPutElement(*out, &i, provider.Get());
        }
        return S_OK;
    }
    IFACEMETHODIMP get_CanSelectMultiple(BOOL *multiple) override {
        *multiple = FALSE;
        return S_OK;
    }
    IFACEMETHODIMP get_IsSelectionRequired(BOOL *required) override {
        *required = TRUE;
        return S_OK;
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
            *out = ProviderFor(container).Detach();
        }
        return S_OK;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR) override { return UIA_E_INVALIDOPERATION; }
    IFACEMETHODIMP get_Value(BSTR *out) override {
        Widget *widget = Resolve();
        *out = SysAllocString(widget ? widget->Value().c_str() : L"");
        return widget ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL *readOnly) override {
        *readOnly = TRUE;
        return S_OK;
    }

private:
    Widget *Resolve() const { return FindWidget(_id); }
    // Closing takes no enabled widget: a list stays closable after its box
    // is disabled.
    HRESULT SetExpanded(bool expanded) {
        Widget *widget = Resolve();
        if (widget == nullptr || !IsShown(widget)) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        if (expanded && !widget->IsEnabled()) {
            return UIA_E_ELEMENTNOTENABLED;
        }
        widget->SetExpanded(expanded);
        return S_OK;
    }
    int _id;
};

class RootProvider
    : public RuntimeClass<
          RuntimeClassFlags<ClassicCom>, IRawElementProviderSimple,
          IRawElementProviderFragment, IRawElementProviderFragmentRoot> {
public:
    explicit RootProvider(Window *window) : _window(window) {}

    void Detach() { _window = nullptr; }

    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *options) override {
        *options = c_ProviderOptions;
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown **out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID, VARIANT *out) override {
        out->vt = VT_EMPTY;
        return S_OK;
    }
    IFACEMETHODIMP
    get_HostRawElementProvider(IRawElementProviderSimple **out) override {
        *out = nullptr;
        if (_window == nullptr || _window->Hwnd() == nullptr) {
            return UIA_E_ELEMENTNOTAVAILABLE;
        }
        return UiaHostProviderFromHwnd(_window->Hwnd(), out);
    }
    IFACEMETHODIMP Navigate(NavigateDirection direction,
                            IRawElementProviderFragment **out) override {
        *out = nullptr;
        if (direction == NavigateDirection_FirstChild ||
            direction == NavigateDirection_LastChild) {
            auto children = RootChildren(_window);
            if (!children.empty()) {
                *out = ProviderFor(direction == NavigateDirection_FirstChild
                                       ? children.front()
                                       : children.back())
                           .Detach();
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
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP
    ElementProviderFromPoint(double x, double y,
                             IRawElementProviderFragment **out) override {
        *out = nullptr;
        if (_window == nullptr || _window->Hwnd() == nullptr) {
            return S_OK;
        }
        POINT point{static_cast<LONG>(x), static_cast<LONG>(y)};
        ScreenToClient(_window->Hwnd(), &point);
        Widget *hit = _window->WidgetAt(_window->ToEpx(point));
        while (hit && hit->ControlType() == 0) {
            hit = hit->parent;
        }
        if (hit) {
            *out = ProviderFor(hit).Detach();
        }
        return S_OK;
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment **out) override {
        *out = nullptr;
        Widget *focused =
            _window != nullptr ? _window->FocusedWidget() : nullptr;
        if (focused && focused->ControlType() != 0 && !focused->FocusWindow()) {
            *out = ProviderFor(focused).Detach();
        }
        return S_OK;
    }

private:
    Window *_window;
};

ComPtr<ElementProvider> ProviderFor(Widget *widget) {
    return Make<ElementProvider>(widget->id);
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
        *out = parent ? ProviderFor(parent).Detach()
                      : RootOf<IRawElementProviderFragment>(widget);
        break;
    case NavigateDirection_NextSibling:
    case NavigateDirection_PreviousSibling: {
        auto siblings = parent ? ExposedChildren(parent)
                               : RootChildren(widget->OwnerWindow());
        auto at = std::find(siblings.begin(), siblings.end(), widget);
        if (at == siblings.end()) {
            break;
        }
        if (direction == NavigateDirection_NextSibling &&
            at + 1 != siblings.end()) {
            *out = ProviderFor(*(at + 1)).Detach();
        } else if (direction == NavigateDirection_PreviousSibling &&
                   at != siblings.begin()) {
            *out = ProviderFor(*(at - 1)).Detach();
        }
        break;
    }
    case NavigateDirection_FirstChild:
    case NavigateDirection_LastChild: {
        auto children = ExposedChildren(widget);
        if (!children.empty()) {
            *out = ProviderFor(direction == NavigateDirection_FirstChild
                                   ? children.front()
                                   : children.back())
                       .Detach();
        }
        break;
    }
    }
    return S_OK;
}

} // namespace

HRESULT ActionStatus(const Widget *widget) {
    if (widget == nullptr || !IsShown(widget)) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    return widget->IsEnabled() ? S_OK : UIA_E_ELEMENTNOTENABLED;
}

IRawElementProviderSimple *CreateRootProvider(Window *window) {
    return Make<RootProvider>(window).Detach();
}

void DetachRootProvider(IRawElementProviderSimple *root) {
    static_cast<RootProvider *>(root)->Detach();
}

void RaiseFocusChanged(Widget *widget) {
    if (widget == nullptr || widget->ControlType() == 0 ||
        !UiaClientsAreListening()) {
        return;
    }
    UiaRaiseAutomationEvent(ProviderFor(widget).Get(),
                            UIA_AutomationFocusChangedEventId);
}

void RaiseToggleChanged(Widget *widget) {
    if (!UiaClientsAreListening()) {
        return;
    }
    ToggleState after = widget->GetToggleState();
    ToggleState before =
        after == ToggleState_On ? ToggleState_Off : ToggleState_On;
    VARIANT oldValue{};
    oldValue.vt = VT_I4;
    oldValue.lVal = before;
    VARIANT newValue{};
    newValue.vt = VT_I4;
    newValue.lVal = after;
    UiaRaiseAutomationPropertyChangedEvent(ProviderFor(widget).Get(),
                                           UIA_ToggleToggleStatePropertyId,
                                           oldValue, newValue);
}

void RaiseElementSelected(Widget *widget) {
    if (!UiaClientsAreListening()) {
        return;
    }
    UiaRaiseAutomationEvent(ProviderFor(widget).Get(),
                            UIA_SelectionItem_ElementSelectedEventId);
}

void RaiseStructureChanged(Window *window) {
    if (window == nullptr || !UiaClientsAreListening()) {
        return;
    }
    UiaRaiseStructureChangedEvent(window->AutomationRoot(),
                                  StructureChangeType_ChildrenInvalidated,
                                  nullptr, 0);
}

} // namespace MacishType::Windows
