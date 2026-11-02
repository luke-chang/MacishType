#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>

namespace MacishType::Windows {

class Widget;
class Window;

// A window's UI Automation root, over the exposed widgets of its tree, with
// a reference for the caller. UI Automation may hold it past the window, so
// the window detaches it as it goes; it then answers as gone.
IRawElementProviderSimple *CreateRootProvider(Window *window);
void DetachRootProvider(IRawElementProviderSimple *root);

void RaiseFocusChanged(Widget *widget);
void RaiseToggleChanged(Widget *widget, ToggleState before, ToggleState after);
// The window's tree of exposed widgets changed.
void RaiseStructureChanged(Window *window);

} // namespace MacishType::Windows
