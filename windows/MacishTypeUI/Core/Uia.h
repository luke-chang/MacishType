#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>

namespace MacishType::Windows {

class Widget;
class Window;

// Whether a provider may act on its widget, or the error UI Automation
// expects: gone or hidden, or disabled.
HRESULT ActionStatus(const Widget *widget);

// The providers here: in the process, and called through COM on the UI
// thread, so they must not be agile.
inline constexpr ProviderOptions c_ProviderOptions =
    static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider |
                                 ProviderOptions_UseComThreading);

// A window's UI Automation root, over the exposed widgets of its tree, with
// a reference for the caller. UI Automation may hold it past the window, so
// the window detaches it as it goes; it then answers as gone.
IRawElementProviderSimple *CreateRootProvider(Window *window);
void DetachRootProvider(IRawElementProviderSimple *root);

void RaiseFocusChanged(Widget *widget);
// After the widget flipped between on and off.
void RaiseToggleChanged(Widget *widget);
// After the widget became the selected one of its group.
void RaiseElementSelected(Widget *widget);
// The window's tree of exposed widgets changed.
void RaiseStructureChanged(Window *window);

} // namespace MacishType::Windows
