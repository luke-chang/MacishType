#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../MacishTypeUI/Core/Uia.h"
#include "../MacishTypeUI/Core/Widget.h"
#include "../MacishTypeUI/Core/Window.h"
#include "../MacishTypeUI/Look/Theme.h"
#include "../MacishTypeUI/Platform/Canvas.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"

namespace MacishType::Windows {

class NavigationView;

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------- model

enum class FieldType { System, Toggle, Picker, Number, Text, MultiSelect };

struct Field {
    FieldType type;
    std::wstring label;
    std::wstring description;
    std::vector<std::wstring> options;
    double value = 0;
    std::vector<int> selected;
    std::wstring placeholder;
    double minimum = 0;
    double maximum = 0;
    double step = 1;
    // What a disabledWhen that holds shows.
    bool disabled = false;
};

struct Section {
    std::wstring title;
    std::vector<Field> fields;
    std::wstring description;
};

enum class EngineState { Unloaded, Loaded, Failed };

struct Engine {
    std::wstring id;
    std::wstring name;
    std::wstring badge;
    bool native = false;
    bool enabled = true;
    EngineState state = EngineState::Loaded;
    std::wstring error;
    std::vector<Section> sections;
};

std::vector<Engine> &Engines();
std::wstring DisplayName(const Engine &engine);
// The engine's place in Engines(), or -1.
int EngineIndex(const std::wstring &engineId);

// ---------------------------------------------------------------- the app

struct Options {
    // --page=ID: the page shown first.
    std::wstring page = L"general";
};

struct App {
    Options options;
    std::wstring pageId;
    // The settings window.
    Window *window = nullptr;

    // The window's root, the navigation pane and the page shown; null
    // before there are any.
    NavigationView *Navigation() const;
    Widget *Pane() const;
    Widget *Page() const;
    // Where the overlaid pane stops covering the page; 0 when nothing
    // covers it.
    float OverlayRight() const;
};

App &TheApp();

// Widgets.cpp
// Draws the focus ring when the focused widget lies under `scope` and its
// window draws its ring; the canvas is in the widget's space.
void DrawFocusWithin(Canvas &canvas, const Widget *scope);

// Main.cpp
// Scrolls the page to its end at once.
void ScrollToEnd();
// The app icon on the thread's current device.
ID2D1Bitmap *AppIcon();
void ShowPage(const std::wstring &pageId);
void RebuildPane();

// Pages.cpp
void MoveEngine(const std::wstring &engineId, int to);
void RemoveEngine(const std::wstring &engineId);
void RefreshPage();
std::unique_ptr<Widget> BuildPane();
std::unique_ptr<Widget> BuildPage(const std::wstring &pageId,
                                  std::wstring &title);

// A row of a combo box's list or a menu.
struct PopupItem {
    std::wstring text;
    wchar_t glyph = 0;
    bool enabled = true;
    std::wstring shortcut;
};

// Accessibility.cpp
class TextBox;
// Answers UI Automation for a text box's edit window when the edit's own
// answer would be wrong; false leaves the message to the edit.
bool TextBoxGetObject(TextBox *box, WPARAM wParam, LPARAM lParam,
                      LRESULT &result);
void RaiseNumberChanged(TextBox *box, double before, double after);

} // namespace MacishType::Windows
