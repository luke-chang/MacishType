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
#include "../MacishTypeUI/Platform/Canvas.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"

namespace MacishType::Windows {

class NavigationView;

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------- theme

// The system colors a high contrast theme sets, by the names WinUI's theme
// resources give them.
struct SystemColors {
    D2D1_COLOR_F window;
    D2D1_COLOR_F windowText;
    D2D1_COLOR_F highlight;
    D2D1_COLOR_F highlightText;
    D2D1_COLOR_F hotlight;
    D2D1_COLOR_F grayText;
    D2D1_COLOR_F buttonFace;
    D2D1_COLOR_F buttonText;
    // The window frame's, active and not.
    D2D1_COLOR_F activeCaption;
    D2D1_COLOR_F inactiveCaption;
};

struct Palette {
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textTertiary;
    D2D1_COLOR_F textDisabled;
    D2D1_COLOR_F cardBackground;
    D2D1_COLOR_F cardBackgroundHover;
    D2D1_COLOR_F cardBackgroundSolid;
    D2D1_COLOR_F cardStroke;
    D2D1_COLOR_F controlFill;
    D2D1_COLOR_F controlFillHover;
    D2D1_COLOR_F controlFillPressed;
    D2D1_COLOR_F controlStroke;
    D2D1_COLOR_F controlStrokeBottom;
    D2D1_COLOR_F controlStrong;
    D2D1_COLOR_F controlAlt;
    D2D1_COLOR_F controlAltHover;
    D2D1_COLOR_F inputActive;
    D2D1_COLOR_F subtleHover;
    D2D1_COLOR_F subtlePressed;
    D2D1_COLOR_F divider;
    D2D1_COLOR_F critical;
    D2D1_COLOR_F criticalBackground;
    D2D1_COLOR_F focusOuter;
    D2D1_COLOR_F focusInner;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentSecondary;
    D2D1_COLOR_F accentTertiary;
    D2D1_COLOR_F accentText;
    D2D1_COLOR_F textOnAccent;
    D2D1_COLOR_F scrollThumb;
    D2D1_COLOR_F controlFillDisabled;
    D2D1_COLOR_F controlStrongFillDisabled;
    D2D1_COLOR_F controlStrongStrokeDisabled;
    D2D1_COLOR_F accentDisabled;
    D2D1_COLOR_F textOnAccentDisabled;
    COLORREF editText;
    COLORREF editBackground;
    COLORREF editBackgroundFocused;
    COLORREF editPlaceholder;
    COLORREF editTextDisabled;
    COLORREF editBackgroundDisabled;
    SystemColors system;
};

// A control's colors in a high contrast theme, in one of its states.
struct ContrastLook {
    D2D1_COLOR_F fill;
    D2D1_COLOR_F stroke;
    D2D1_COLOR_F text;
};

struct Fonts {
    ComPtr<IDWriteTextFormat> body;
    ComPtr<IDWriteTextFormat> bodyStrong;
    ComPtr<IDWriteTextFormat> caption;
    ComPtr<IDWriteTextFormat> title;
    ComPtr<IDWriteTextFormat> glyph12;
    ComPtr<IDWriteTextFormat> glyph14;
    ComPtr<IDWriteTextFormat> glyph16;
    ComPtr<IDWriteTextFormat> glyph20;
    ComPtr<IDWriteTextFormat> glyph8;
    ComPtr<IDWriteTextFormat> glyph10;
    ComPtr<IDWriteTextFormat> badge;
};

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

// The height of the caption buttons DWM draws.
inline constexpr float c_TitleBarHeight = 29;

App &TheApp();

// The look every window of the process shares.
struct Theme {
    bool dark = false;
    bool highContrast = false;
    Palette colors{};
    Fonts fonts;
    // The text boxes' font, at the window's DPI.
    HFONT editFont = nullptr;
};

Theme &TheTheme();
inline const Palette &Colors() { return TheTheme().colors; }
inline const Fonts &Font() { return TheTheme().fonts; }

// Theme.cpp
void LoadTheme();
void CreateFonts(UINT dpi);
bool HighContrast();
// WinUI's high contrast button, accent or not, in the state given.
ContrastLook ButtonContrastLook(bool accent, bool hovered, bool pressed,
                                bool enabled);
// Fills a high contrast control and outlines it 1 epx wide.
void ContrastFrame(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   const ContrastLook &look);
// The elevation border WinUI draws around controls: a 1-pixel stroke whose
// bottom edge is darker. A disabled control loses its fill and that edge.
void ControlFrame(Canvas &canvas, D2D1_RECT_F rect, D2D1_COLOR_F fill,
                  bool active = true);
// The subtle fill of a held or hovered control, which high contrast's
// palette makes the selection color.
void SubtleFill(Canvas &canvas, D2D1_RECT_F rect, bool pressed, bool hovered);
// The focus ring: 2 epx from 3 outside the rect, then 1 epx right outside
// it, its corners rounded to follow the rect's radius unless the inner ring
// is given its own.
void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   float innerRadius);
inline void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius) {
    DrawFocusRing(canvas, rect, radius, radius + 1);
}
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

// Popup.cpp
struct PopupItem {
    std::wstring text;
    wchar_t glyph = 0;
    bool enabled = true;
    std::wstring shortcut;
};
void OpenPopup(Widget *anchor, std::vector<PopupItem> items, int selected,
               bool alignSelected, std::function<void(int)> onChoose);
void ClosePopup();
bool PopupOpen();
Widget *PopupAnchor();
HWND PopupWindow();
bool PopupKey(UINT key);
// A text box's context menu near the screen pixel it was asked for at.
void OpenContextMenu(POINT screen, bool keyboard, std::vector<PopupItem> items,
                     std::function<void(int)> onChoose);
// A flyout under the anchor asking to confirm an action.
void OpenConfirm(Widget *anchor, const std::wstring &question,
                 const std::wstring &detail, std::wstring action,
                 std::function<void()> onConfirm);
// A number box's spin buttons: a flyout beside the box while it has the
// focus. onStep gets +1 or -1.
void OpenSpin(Widget *owner, std::function<void(int)> onStep);
void UpdateSpin(bool upEnabled, bool downEnabled);
// Follows the owner box after it moved.
void PlaceSpin();
void CloseSpin(const Widget *owner);
void ShowTooltip(Widget *target);
void HideTooltip();
// What the settings window shows its popup and tooltips through.
PopupHost &ThePopupHost();
TooltipHost &TheTooltipHost();

// Accessibility.cpp
class TextBox;
// Answers UI Automation for a text box's edit window when the edit's own
// answer would be wrong; false leaves the message to the edit.
bool TextBoxGetObject(TextBox *box, WPARAM wParam, LPARAM lParam,
                      LRESULT &result);
void RaiseNumberChanged(TextBox *box, double before, double after);

} // namespace MacishType::Windows
