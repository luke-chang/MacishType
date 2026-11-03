#include "Uia.h"

#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <vector>

#include "Widget.h"
#include "Window.h"

#pragma comment(lib, "uiautomationcore")

namespace MacishType::Windows {

namespace {

using Microsoft::WRL::ComPtr;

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

IRawElementProviderFragment *ProviderFor(Widget *widget);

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
        case UIA_HasKeyboardFocusPropertyId: {
            Window *window = widget->OwnerWindow();
            value->vt = VT_BOOL;
            value->boolVal = widget->Focused() && window != nullptr &&
                                     GetFocus() == window->Hwnd()
                                 ? VARIANT_TRUE
                                 : VARIANT_FALSE;
            break;
        }
        case UIA_IsEnabledPropertyId:
            value->vt = VT_BOOL;
            value->boolVal = widget->IsEnabled() ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsOffscreenPropertyId:
            value->vt = VT_BOOL;
            value->boolVal = Offscreen(widget) ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_AutomationIdPropertyId:
            value->vt = VT_BSTR;
            value->bstrVal =
                SysAllocString((L"w" + std::to_wstring(widget->id)).c_str());
            break;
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
        Window *window = widget != nullptr ? widget->OwnerWindow() : nullptr;
        if (window != nullptr) {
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
    explicit RootProvider(Window *window) : _window(window) {}

    void Detach() { _window = nullptr; }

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
        } else if (iid == __uuidof(IRawElementProviderFragmentRoot)) {
            *out = static_cast<IRawElementProviderFragmentRoot *>(this);
        } else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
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
            *out = ProviderFor(hit);
        }
        return S_OK;
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment **out) override {
        *out = nullptr;
        Widget *focused =
            _window != nullptr ? _window->FocusedWidget() : nullptr;
        if (focused && focused->ControlType() != 0 && !focused->FocusWindow()) {
            *out = ProviderFor(focused);
        }
        return S_OK;
    }

private:
    LONG _references = 1;
    Window *_window;
};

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
        *out = parent ? ProviderFor(parent)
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

} // namespace

IRawElementProviderSimple *CreateRootProvider(Window *window) {
    return new RootProvider(window);
}

void DetachRootProvider(IRawElementProviderSimple *root) {
    static_cast<RootProvider *>(root)->Detach();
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

void RaiseToggleChanged(Widget *widget) {
    if (!UiaClientsAreListening()) {
        return;
    }
    ToggleState after = widget->GetToggleState();
    ToggleState before =
        after == ToggleState_On ? ToggleState_Off : ToggleState_On;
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

void RaiseStructureChanged(Window *window) {
    if (window == nullptr || !UiaClientsAreListening()) {
        return;
    }
    UiaRaiseStructureChangedEvent(window->AutomationRoot(),
                                  StructureChangeType_ChildrenInvalidated,
                                  nullptr, 0);
}

} // namespace MacishType::Windows
