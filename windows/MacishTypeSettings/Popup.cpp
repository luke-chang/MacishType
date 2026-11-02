#include "App.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>

#include <algorithm>
#include <chrono>

#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/D2DHelpers.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"
#include "../MacishTypeUI/Platform/Material.h"
#include "../MacishTypeUI/Platform/UICompositor.h"
#include "../MacishTypeUI/Platform/UIEffects.h"
#include "../MacishTypeUI/Platform/WindowComposition.h"

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace {

namespace WUC = winrt::Windows::UI::Composition;
using namespace std::chrono_literals;

constexpr wchar_t c_PopupClass[] = L"MacishTypeSettingsPopup";
// Measured on the WinUI combo box: rows 37 apart, each a 33-tall fill inset
// 5 from the panel's sides, the panel 4 taller than its rows at both ends
// and 5 narrower than the control on each side.
constexpr float c_RowPitch = 37;
constexpr float c_RowInset = 2;
constexpr float c_RowSide = 5;
constexpr float c_PanelPadding = 4;
constexpr float c_ControlInset = 5;
constexpr float c_TextLeft = 17.5f;
// Measured on the WinUI menu flyout: rows 32 apart with the same 2 inset, the
// fill 4 in from the panel's sides, 2 of padding at both ends, icons 15 and
// text 43 in from the panel's inner edge (16 without icons), and at least 96
// wide inside.
constexpr float c_MenuRowPitch = 32;
constexpr float c_MenuRowSide = 4;
constexpr float c_MenuPadding = 2;
constexpr float c_MenuIconLeft = 15;
constexpr float c_MenuTextLeft = 43;
constexpr float c_MenuPlainTextLeft = 16;
constexpr float c_MenuTextRight = 15;
constexpr float c_MenuMinWidth = 96;
// A menu opens 4 away from its button, centered on it, and slides half its
// height into place from behind an edge 18.5 past the panel.
constexpr float c_MenuGap = 4;
constexpr float c_MenuClipEdge = 18.5f;
constexpr auto c_MenuSlideDuration = 260ms;
// Measured on a WinUI text box's context menu: the menus' rows with 3 of
// padding at both ends, icons 16 and text 43.5 in, at least 156 wide inside,
// shortcuts in caption type ending 16 from the right; its outline's top-left
// 4.5 right of and 2 below the pointer. It fades in where it opens.
constexpr float c_ContextPadding = 3;
constexpr float c_ContextTextLeft = 42.5f;
constexpr float c_ContextMinWidth = 156;
constexpr float c_ContextShortcutRight = 16;
constexpr float c_ContextShortcutGap = 24;
constexpr float c_ContextOffsetY = 2;
// Measured on the WinUI flyout confirming a removal: content padded 16, 15,
// 16, 17 and at most 320 wide, the detail 4 under the question, the button
// at least 100 wide and 16 under the detail; the outline right-aligned with
// its anchor, 4 under it. It fades in while sliding 10 down into place.
constexpr float c_ConfirmPaddingLeft = 16;
constexpr float c_ConfirmPaddingTop = 14;
constexpr float c_ConfirmPaddingRight = 16;
constexpr float c_ConfirmPaddingBottom = 17;
constexpr float c_ConfirmMaxWidth = 320;
constexpr float c_ConfirmDetailGap = 4;
constexpr float c_ConfirmButtonGap = 16;
constexpr float c_ConfirmButtonWidth = 100;
constexpr float c_ConfirmButtonHeight = 32;
constexpr float c_ConfirmGap = 4;
constexpr float c_ConfirmSlide = 10;
constexpr auto c_ConfirmSlideDuration = 300ms;
constexpr auto c_FadeDuration = 83ms;
constexpr auto c_TooltipFadeDuration = 167ms;
constexpr float c_Radius = 8;
// The WinUI menu flyout's shadow, fitted to its falloff below, beside and
// above the panel: one blur pushed down, in room left around the panel.
constexpr float c_ShadowMargin = 24;
constexpr auto c_RevealDuration = 250ms;

struct ShadowLook {
    float blur;
    float offset;
    float opacity;
};

constexpr ShadowLook c_MenuShadow{6, 8, 0.125f};

// ---------------------------------------------------------------- shared

// A popup's client pixel position in epx, at the settings window's scale.
D2D1_POINT_2F ToEpx(POINT point) { return TheApp().window->ToEpx(point); }
D2D1_POINT_2F ToEpx(LPARAM lParam) { return TheApp().window->ToEpx(lParam); }

// Draws a panel's shadow, the mask the given size; clearPanel then clears the
// panel's own area, for a translucent material drawn under the canvas.
void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look, bool clearPanel) {
    ID2D1DeviceContext *context = canvas.Context();
    DrawRoundedShadow(context, panel, size, look.blur,
                      D2D1::ColorF(0, 0, 0, look.opacity),
                      D2D1::Point2F(0, look.offset));
    if (clearPanel) {
        ComPtr<ID2D1SolidColorBrush> eraser;
        context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f), &eraser);
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        context->FillRoundedRectangle(panel, eraser.Get());
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
}

// What a flyout's EffectsWatch posts to its window.
constexpr UINT c_EffectsMessage = WM_APP;

// The stock menu's acrylic, the recipe the host's context menu uses too.
constexpr MaterialRecipe c_LightMaterial{0.976f, 0.855f, 0.85f};
constexpr MaterialRecipe c_DarkMaterial{0.175f, 0.961f, 0.36f};

// A popup window that never takes activation, composed over the host
// backdrop: the material under the swap chain, clipped to the panel's shape.
// It shows the material when effects are live, as the host's flyouts do;
// without it it keeps its shadow, as WinUI's do, and only high contrast
// drops that too.
struct Flyout {
    HWND window = nullptr;
    Surface surface;
    WUC::SpriteVisual material{nullptr};
    WUC::CompositionRoundedRectangleGeometry shape{nullptr};
    EffectsWatch effects;
    // A window made while the backdrop was not ready keeps a dead one.
    bool bornLive = false;
};

// Makes the window on first use, and again before it shows when it was born
// without a backdrop that is ready now. True when the window is new.
bool PrepareFlyout(Flyout &flyout, const wchar_t *className, WNDPROC proc) {
    if (flyout.window != nullptr &&
        (flyout.bornLive || !flyout.effects.BackdropReady())) {
        return false;
    }
    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = proc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = className;
    RegisterClassExW(&windowClass);
    HWND window = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        className, L"", WS_POPUP, 0, 0, 10, 10, TheApp().window->Hwnd(),
        nullptr, GetModuleHandleW(nullptr), nullptr);
    if (window == nullptr) {
        return false;
    }
    BOOL useHostBackdrop = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_HOSTBACKDROPBRUSH, &useHostBackdrop,
                          sizeof(useHostBackdrop));
    Surface surface;
    if (!surface.Create(window, false)) {
        DestroyWindow(window);
        return false;
    }
    // The old window, if any, goes only once the new one stands.
    if (flyout.window != nullptr) {
        DestroyWindow(flyout.window);
    }
    WUC::Compositor compositor = UICompositor();
    flyout.window = window;
    flyout.surface = surface;
    flyout.material = compositor.CreateSpriteVisual();
    flyout.shape = compositor.CreateRoundedRectangleGeometry();
    flyout.material.Clip(compositor.CreateGeometricClip(flyout.shape));
    flyout.surface.Composition().Root().Children().InsertAtBottom(
        flyout.material);
    flyout.effects.Release();
    flyout.effects.Watch(window, c_EffectsMessage);
    flyout.bornLive = flyout.effects.BackdropReady();
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(&flyout));
    return true;
}

// The flyout tone is also its flat fallback while effects are off, and while
// the window keeps a dead backdrop until it is rebuilt.
void ApplyMaterial(const Flyout &flyout) {
    WUC::Compositor compositor = UICompositor();
    if (flyout.bornLive && flyout.effects.BackdropReady()) {
        flyout.material.Brush(MakeMaterial(
            compositor, TheTheme().dark ? c_DarkMaterial : c_LightMaterial));
    } else if (HighContrast()) {
        D2D1_COLOR_F window = Colors().system.window;
        auto channel = [](float value) {
            return static_cast<uint8_t>(std::lround(value * 255));
        };
        flyout.material.Brush(
            compositor.CreateColorBrush(winrt::Windows::UI::Color{
                255, channel(window.r), channel(window.g), channel(window.b)}));
    } else {
        uint8_t tone = TheTheme().dark ? 0x2C : 0xF9;
        flyout.material.Brush(compositor.CreateColorBrush(
            winrt::Windows::UI::Color{255, tone, tone, tone}));
    }
}

void PlaceMaterial(const Flyout &flyout, D2D1_RECT_F rect, float radius) {
    float scale = TheApp().window->Scale();
    winrt::Windows::Foundation::Numerics::float2 size{
        (rect.right - rect.left) * scale, (rect.bottom - rect.top) * scale};
    flyout.material.Offset({rect.left * scale, rect.top * scale, 0});
    flyout.material.Size(size);
    flyout.shape.Size(size);
    flyout.shape.CornerRadius({radius * scale, radius * scale});
    ApplyMaterial(flyout);
}

// The flyout theme's outline: a black wash 1 epx wide just outside a panel,
// the window text color in high contrast.
void DrawOutline(Canvas &canvas, D2D1_RECT_F panel, float radius) {
    Window &owner = *TheApp().window;
    D2D1_COLOR_F border =
        HighContrast() ? Colors().system.windowText
                       : D2D1::ColorF(0, TheTheme().dark ? 51.0f / 255.0f
                                                         : 15.0f / 255.0f);
    canvas.StrokeRounded(D2D1::RectF(panel.left - 1, panel.top - 1,
                                     panel.right + 1, panel.bottom + 1),
                         radius + 0.5f, border, owner.Scale());
}

void FadeIn(const WUC::Visual &visual,
            std::chrono::milliseconds duration = c_FadeDuration) {
    WUC::Compositor compositor = UICompositor();
    auto animation = compositor.CreateScalarKeyFrameAnimation();
    animation.InsertKeyFrame(0.0f, 0.0f);
    animation.InsertKeyFrame(1.0f, 1.0f,
                             compositor.CreateLinearEasingFunction());
    animation.Duration(duration);
    visual.StartAnimation(L"Opacity", animation);
}

// Moves the window's layers from `distance` away back to where they rest.
void SlideIn(const Flyout &flyout, float distance,
             std::chrono::milliseconds duration) {
    WUC::Compositor compositor = UICompositor();
    auto easing =
        compositor.CreateCubicBezierEasingFunction({0.0f, 0.0f}, {0.0f, 1.0f});
    for (WUC::Visual layer : flyout.surface.Composition().Root().Children()) {
        float rest = layer.Offset().y;
        auto animation = compositor.CreateScalarKeyFrameAnimation();
        animation.InsertKeyFrame(0.0f, rest + distance);
        animation.InsertKeyFrame(1.0f, rest, easing);
        animation.Duration(duration);
        layer.StartAnimation(L"Offset.Y", animation);
    }
}

HMONITOR AppMonitor() {
    return MonitorFromWindow(TheApp().window->Hwnd(), MONITOR_DEFAULTTONEAREST);
}

RECT WorkArea() {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(AppMonitor(), &monitor);
    return monitor.rcWork;
}

// Puts the window around a panel whose top-left lands on the screen pixel,
// with the margin around it for the shadow.
void PlaceFlyoutWindow(HWND window, float panelLeft, float panelTop,
                       D2D1_SIZE_F panel, float margin, UINT flags) {
    float scale = TheApp().window->Scale();
    SetWindowPos(
        window, HWND_TOP,
        static_cast<int>(std::lround(panelLeft - margin * scale)),
        static_cast<int>(std::lround(panelTop - margin * scale)),
        static_cast<int>(std::lround((panel.width + 2 * margin) * scale)),
        static_cast<int>(std::lround((panel.height + 2 * margin) * scale)),
        flags);
}

// What every flyout window answers alike: it never takes activation, and
// its content is composed rather than painted.
LRESULT FlyoutDefProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case c_EffectsMessage:
        if (auto *flyout = reinterpret_cast<Flyout *>(
                GetWindowLongPtrW(window, GWLP_USERDATA));
            flyout != nullptr && flyout->window == window) {
            ApplyMaterial(*flyout);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// ---------------------------------------------------------------- popup

enum class Kind { Combo, Menu, Context, Confirm };

struct PopupState {
    Flyout flyout;
    WUC::InsetClip reveal{nullptr};
    Kind kind = Kind::Menu;
    std::vector<PopupItem> items;
    int selected = -1;
    int hovered = -1;
    // The row the mouse button went down on, until it comes up.
    int pressed = -1;
    int anchorId = 0;
    bool open = false;
    // A menu or flyout that did not fit on its preferred side.
    bool above = true;
    // Opened from the keyboard: the focus ring sits on the current row until
    // the pointer moves over the popup.
    bool keyboard = false;
    float width = 0;
    float height = 0;
    std::function<void(int)> onChoose;
    // The confirmation flyout.
    ComPtr<IDWriteTextLayout> question;
    ComPtr<IDWriteTextLayout> detail;
    std::wstring action;
    std::function<void()> onConfirm;
    bool buttonHovered = false;
    bool buttonPressed = false;
};

PopupState &State() {
    static PopupState state;
    return state;
}

D2D1_RECT_F PanelRect() {
    PopupState &state = State();
    return D2D1::RectF(c_ShadowMargin, c_ShadowMargin,
                       c_ShadowMargin + state.width,
                       c_ShadowMargin + state.height);
}

float Padding() {
    switch (State().kind) {
    case Kind::Combo:
        return c_PanelPadding;
    case Kind::Context:
        return c_ContextPadding;
    default:
        return c_MenuPadding;
    }
}

// The row's whole share of the panel: the pointer's target and, on menus,
// the focus ring's.
D2D1_RECT_F SlotRect(int index) {
    D2D1_RECT_F panel = PanelRect();
    float pitch = State().kind == Kind::Combo ? c_RowPitch : c_MenuRowPitch;
    float top = panel.top + Padding() + pitch * static_cast<float>(index);
    return D2D1::RectF(panel.left, top, panel.right, top + pitch);
}

// The row's fill.
D2D1_RECT_F RowRect(int index) {
    D2D1_RECT_F slot = SlotRect(index);
    float side = State().kind == Kind::Combo ? c_RowSide : c_MenuRowSide;
    return D2D1::RectF(slot.left + side, slot.top + c_RowInset,
                       slot.right - side, slot.bottom - c_RowInset);
}

bool Enabled(int index) {
    PopupState &state = State();
    return index >= 0 && index < static_cast<int>(state.items.size()) &&
           state.items[static_cast<size_t>(index)].enabled;
}

bool HasGlyphs() {
    return std::any_of(State().items.begin(), State().items.end(),
                       [](const PopupItem &item) { return item.glyph; });
}

float MenuTextLeft() {
    if (!HasGlyphs()) {
        return c_MenuPlainTextLeft;
    }
    return State().kind == Kind::Context ? c_ContextTextLeft : c_MenuTextLeft;
}

D2D1_RECT_F ConfirmButtonRect() {
    PopupState &state = State();
    D2D1_RECT_F panel = PanelRect();
    float width = std::max(c_ConfirmButtonWidth,
                           MeasureTextWidth(UIDevices().dwrite.Get(),
                                            Font().body.Get(), state.action) +
                               22);
    float right = panel.right - c_ConfirmPaddingRight;
    float bottom = panel.bottom - c_ConfirmPaddingBottom;
    return D2D1::RectF(right - width, bottom - c_ConfirmButtonHeight, right,
                       bottom);
}

void DrawComboRow(Canvas &canvas, int index) {
    PopupState &state = State();
    const Palette &colors = Colors();
    D2D1_RECT_F row = RowRect(index);
    bool selected = index == state.selected;
    bool contrast = HighContrast();
    bool lit = index == state.hovered || selected;
    D2D1_COLOR_F ink = contrast ? (lit ? colors.system.highlightText
                                       : colors.system.buttonText)
                                : colors.textPrimary;
    SubtleFill(canvas, row, index == state.pressed && index == state.hovered,
               lit);
    // High contrast marks the selection by its fill alone.
    if (selected && !contrast) {
        float middle = (row.top + row.bottom) / 2;
        canvas.FillRounded(D2D1::RectF(row.left + 1.5f, middle - 8,
                                       row.left + 4.5f, middle + 8),
                           1.5f, colors.accent);
    }
    const PopupItem &item = state.items[static_cast<size_t>(index)];
    float textLeft = PanelRect().left + c_TextLeft;
    if (item.glyph) {
        canvas.Glyph(
            item.glyph, Font().glyph16.Get(),
            D2D1::RectF(textLeft, row.top + 4, textLeft + 16, row.bottom - 4),
            ink);
        textLeft += 28;
    }
    canvas.Text(item.text, Font().body.Get(),
                D2D1::RectF(textLeft, row.top, row.right - 11, row.bottom), ink,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (state.keyboard && index == state.hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(row.left + 1, row.top + 1, row.right - 1,
                                  row.bottom - 1),
                      3);
    }
}

void DrawMenuRow(Canvas &canvas, int index) {
    PopupState &state = State();
    const Palette &colors = Colors();
    const PopupItem &item = state.items[static_cast<size_t>(index)];
    D2D1_RECT_F slot = SlotRect(index);
    // The keyboard's row gets the ring alone; a held row is lighter than a
    // hovered one, its text unchanged.
    bool held = index == state.pressed && index == state.hovered;
    bool lit =
        held || (index == state.hovered && item.enabled && !state.keyboard);
    D2D1_COLOR_F ink = item.enabled ? colors.textPrimary : colors.textDisabled;
    D2D1_COLOR_F shortcut =
        item.enabled ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        ink = !item.enabled ? s.grayText : lit ? s.highlightText : s.buttonText;
        shortcut = !item.enabled ? s.grayText
                   : lit         ? s.highlightText
                                 : s.windowText;
    }
    SubtleFill(canvas, RowRect(index), held, lit);
    float textLeft = slot.left + MenuTextLeft();
    if (item.glyph) {
        float middle = (slot.top + slot.bottom) / 2 - 0.5f;
        float iconLeft = slot.left + c_MenuIconLeft;
        canvas.Glyph(
            item.glyph, Font().glyph16.Get(),
            D2D1::RectF(iconLeft, middle - 8, iconLeft + 16, middle + 8), ink);
    }
    // Menu items set no line height, so their text sits 1 above body text
    // centered in the same slot.
    canvas.Text(item.text, Font().body.Get(),
                D2D1::RectF(textLeft, slot.top - 1,
                            slot.right - c_MenuTextRight, slot.bottom - 1),
                ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (!item.shortcut.empty()) {
        canvas.Text(item.shortcut, Font().caption.Get(),
                    D2D1::RectF(textLeft, slot.top - 1,
                                slot.right - c_ContextShortcutRight,
                                slot.bottom - 1),
                    shortcut, DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    // The ring spans the whole slot, flush with the panel's inner edges: 2
    // outside, 1 inside, in epx.
    if (state.keyboard && index == state.hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(slot.left + 3, slot.top + 3, slot.right - 3,
                                  slot.bottom - 3),
                      1, 3);
    }
}

void DrawConfirm(Canvas &canvas) {
    PopupState &state = State();
    const Palette &colors = Colors();
    D2D1_RECT_F panel = PanelRect();
    float left = panel.left + c_ConfirmPaddingLeft;
    float top = panel.top + c_ConfirmPaddingTop;
    canvas.Layout(state.question.Get(), D2D1::Point2F(left, top),
                  colors.textPrimary);
    top += LayoutHeight(state.question.Get()) + c_ConfirmDetailGap;
    canvas.Layout(state.detail.Get(), D2D1::Point2F(left, top),
                  colors.textSecondary);
    D2D1_RECT_F button = ConfirmButtonRect();
    bool held = state.buttonPressed && state.buttonHovered;
    D2D1_COLOR_F text = held ? colors.textSecondary : colors.textPrimary;
    if (HighContrast()) {
        ContrastLook look =
            ButtonContrastLook(false, state.buttonHovered, held, true);
        ContrastFrame(canvas, button, 4, look);
        text = look.text;
    } else {
        ControlFrame(canvas, button,
                     held                  ? colors.controlFillPressed
                     : state.buttonHovered ? colors.controlFillHover
                                           : colors.controlFill);
    }
    canvas.Text(state.action, Font().body.Get(), button, text,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (state.keyboard) {
        DrawFocusRing(canvas, button, 4);
    }
}

void RenderPopup() {
    PopupState &state = State();
    state.flyout.surface.Render([&](Canvas &canvas) {
        D2D1_RECT_F rect = PanelRect();
        if (!HighContrast()) {
            DrawShadow(canvas, D2D1_ROUNDED_RECT{rect, c_Radius, c_Radius},
                       D2D1::SizeF(state.width + 2 * c_ShadowMargin,
                                   state.height + 2 * c_ShadowMargin),
                       c_MenuShadow, true);
        }
        DrawOutline(canvas, rect, c_Radius);
        if (state.kind == Kind::Confirm) {
            DrawConfirm(canvas);
            return;
        }
        for (int i = 0; i < static_cast<int>(state.items.size()); i++) {
            if (state.kind == Kind::Combo) {
                DrawComboRow(canvas, i);
            } else {
                DrawMenuRow(canvas, i);
            }
        }
    });
}

// Combo boxes split open from the chosen row; menus slide in whole, labels
// and all, past a fixed edge; the context menu fades in; the confirmation
// fades in while sliding a little.
void StartReveal() {
    PopupState &state = State();
    WUC::Compositor compositor = UICompositor();
    float scale = TheApp().window->Scale();
    float windowHeight = (state.height + 2 * c_ShadowMargin) * scale;
    WUC::ContainerVisual root = state.flyout.surface.Composition().Root();
    state.reveal.StopAnimation(L"TopInset");
    state.reveal.StopAnimation(L"BottomInset");
    state.reveal.TopInset(0);
    state.reveal.BottomInset(0);
    root.StopAnimation(L"Opacity");
    root.Opacity(1);
    for (WUC::Visual layer : root.Children()) {
        layer.StopAnimation(L"Offset.Y");
    }
    switch (state.kind) {
    case Kind::Menu: {
        float edge = (c_ShadowMargin - c_MenuClipEdge) * scale;
        state.reveal.TopInset(state.above ? 0.0f : edge);
        state.reveal.BottomInset(state.above ? edge : 0.0f);
        SlideIn(state.flyout,
                (state.height + 2) / 2 * scale * (state.above ? 1.0f : -1.0f),
                c_MenuSlideDuration);
        return;
    }
    case Kind::Context:
        FadeIn(root);
        return;
    case Kind::Confirm:
        FadeIn(root);
        SlideIn(state.flyout,
                c_ConfirmSlide * scale * (state.above ? 1.0f : -1.0f),
                c_ConfirmSlideDuration);
        return;
    case Kind::Combo:
        break;
    }
    float topInset = 0;
    float bottomInset = 0;
    if (state.selected >= 0) {
        D2D1_RECT_F row = RowRect(state.selected);
        topInset = row.top * scale;
        bottomInset = windowHeight - row.bottom * scale;
    } else {
        bottomInset = windowHeight - c_ShadowMargin * scale;
    }
    auto easing =
        compositor.CreateCubicBezierEasingFunction({0.0f, 0.0f}, {0.0f, 1.0f});
    auto animate = [&](const wchar_t *property, float from) {
        auto animation = compositor.CreateScalarKeyFrameAnimation();
        animation.InsertKeyFrame(0.0f, from);
        animation.InsertKeyFrame(1.0f, 0.0f, easing);
        animation.Duration(c_RevealDuration);
        state.reveal.StartAnimation(property, animation);
    };
    state.reveal.TopInset(topInset);
    state.reveal.BottomInset(bottomInset);
    animate(L"TopInset", topInset);
    animate(L"BottomInset", bottomInset);
}

// The shadow's margin lets the pointer through to what lies under it, such
// as the control that opened the popup; the outline lies 1 outside the panel.
LRESULT HitPanel(HWND window, LPARAM lParam, D2D1_RECT_F panel) {
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(window, &point);
    D2D1_RECT_F outline = D2D1::RectF(panel.left - 1, panel.top - 1,
                                      panel.right + 1, panel.bottom + 1);
    return Contains(outline, ToEpx(point)) ? HTCLIENT : HTTRANSPARENT;
}

int ItemAt(LPARAM lParam) {
    D2D1_POINT_2F point = ToEpx(lParam);
    for (int i = 0; i < static_cast<int>(State().items.size()); i++) {
        D2D1_RECT_F row = RowRect(i);
        D2D1_RECT_F slot = SlotRect(i);
        if (point.x >= row.left && point.x < row.right && point.y >= slot.top &&
            point.y < slot.bottom) {
            return Enabled(i) ? i : -1;
        }
    }
    return -1;
}

void Choose(int index) {
    PopupState &state = State();
    if (index >= 0 && !Enabled(index)) {
        return;
    }
    auto onChoose = std::move(state.onChoose);
    ClosePopup();
    if (onChoose && index >= 0) {
        onChoose(index);
    }
}

void Confirm() {
    auto onConfirm = std::move(State().onConfirm);
    ClosePopup();
    if (onConfirm) {
        onConfirm();
    }
}

// The next enabled row from `from` in `step` direction, wrapping around.
int NextEnabled(int from, int step) {
    int count = static_cast<int>(State().items.size());
    for (int i = 1; i <= count; i++) {
        int index = ((from + step * i) % count + count) % count;
        if (Enabled(index)) {
            return index;
        }
    }
    return -1;
}

LRESULT ConfirmMouse(HWND window, UINT message, LPARAM lParam) {
    PopupState &state = State();
    bool hovered = state.buttonHovered;
    bool pressed = state.buttonPressed;
    bool keyboard = state.keyboard;
    bool over = Contains(ConfirmButtonRect(), ToEpx(lParam));
    switch (message) {
    case WM_LBUTTONDOWN:
        if (over) {
            state.buttonPressed = true;
            state.keyboard = false;
            SetCapture(window);
        }
        break;
    case WM_LBUTTONUP: {
        bool chosen = state.buttonPressed && over;
        state.buttonPressed = false;
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        if (chosen) {
            Confirm();
            return 0;
        }
        break;
    }
    case WM_MOUSELEAVE:
        over = false;
        break;
    }
    state.buttonHovered = over;
    if (state.buttonHovered != hovered || state.buttonPressed != pressed ||
        state.keyboard != keyboard) {
        RenderPopup();
    }
    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
    }
    return 0;
}

LRESULT CALLBACK PopupProc(HWND window, UINT message, WPARAM wParam,
                           LPARAM lParam) {
    PopupState &state = State();
    if (state.kind == Kind::Confirm &&
        (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE ||
         message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)) {
        return ConfirmMouse(window, message, lParam);
    }
    switch (message) {
    case WM_NCHITTEST:
        return HitPanel(window, lParam, PanelRect());
    case WM_LBUTTONDOWN:
        state.pressed = ItemAt(lParam);
        if (state.pressed >= 0) {
            SetCapture(window);
            state.hovered = state.pressed;
            state.keyboard = false;
            RenderPopup();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (state.pressed >= 0 || state.buttonPressed) {
            state.pressed = -1;
            state.buttonPressed = false;
            RenderPopup();
        }
        return 0;
    case WM_MOUSEMOVE: {
        int index = ItemAt(lParam);
        // While a row is held, no other row reacts.
        if (state.pressed >= 0 && index != state.pressed) {
            index = -1;
        }
        if (index != state.hovered || state.keyboard) {
            state.hovered = index;
            state.keyboard = false;
            RenderPopup();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        state.hovered = -1;
        RenderPopup();
        return 0;
    case WM_LBUTTONUP: {
        int pressed = state.pressed;
        state.pressed = -1;
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        int index = ItemAt(lParam);
        if (index >= 0 && index == pressed) {
            Choose(index);
        } else {
            state.hovered = index;
            RenderPopup();
        }
        return 0;
    }
    }
    return FlyoutDefProc(window, message, wParam, lParam);
}

bool PreparePopupWindow() {
    PopupState &state = State();
    if (PrepareFlyout(state.flyout, c_PopupClass, PopupProc)) {
        state.reveal = UICompositor().CreateInsetClip();
        state.flyout.surface.Composition().Root().Clip(state.reveal);
    }
    return state.flyout.window != nullptr;
}

// Begins a popup of the given kind: resets its state and makes sure the
// window exists. False when it could not be made.
bool BeginPopup(Kind kind, int anchorId) {
    ClosePopup();
    HideTooltip();
    PopupState &state = State();
    if (!PreparePopupWindow()) {
        return false;
    }
    state.kind = kind;
    state.anchorId = anchorId;
    state.keyboard = TheApp().window->FocusVisible();
    state.hovered = -1;
    state.pressed = -1;
    state.buttonHovered = false;
    state.buttonPressed = false;
    state.open = true;
    return true;
}

// Places the panel's top-left at the given screen pixel, kept on the work
// area, and shows the popup.
void ShowPopupAt(float panelLeft, float panelTop) {
    PopupState &state = State();
    float scale = TheApp().window->Scale();
    RECT work = WorkArea();
    panelLeft =
        std::clamp(panelLeft, static_cast<float>(work.left),
                   static_cast<float>(work.right) - state.width * scale);
    panelTop =
        std::clamp(panelTop, static_cast<float>(work.top),
                   static_cast<float>(work.bottom) - state.height * scale);
    PlaceFlyoutWindow(state.flyout.window, panelLeft, panelTop,
                      D2D1::SizeF(state.width, state.height), c_ShadowMargin,
                      SWP_NOACTIVATE);
    PlaceMaterial(state.flyout, PanelRect(), c_Radius);
    RenderPopup();
    StartReveal();
    ShowWindow(state.flyout.window, SW_SHOWNOACTIVATE);
    TheApp().window->Invalidate();
}

float WidestText(std::wstring PopupItem::*field, IDWriteTextFormat *format) {
    float widest = 0;
    for (const auto &item : State().items) {
        widest = std::max(widest, MeasureTextWidth(UIDevices().dwrite.Get(),
                                                   format, item.*field));
    }
    return widest;
}

// ---------------------------------------------------------------- spin buttons

// Measured on the WinUI number box: a 48 by 88 panel inside its outline,
// the outline 5 left of the box's right edge and 37 above its top, holding
// two 36 square buttons 6 in from its edges and 4 apart; its shadow is a
// shallower blur than the menus'. The buttons repeat while held.
constexpr wchar_t c_SpinClass[] = L"MacishTypeSettingsSpin";
constexpr float c_SpinWidth = 48;
constexpr float c_SpinHeight = 88;
constexpr float c_SpinLeft = -5;
constexpr float c_SpinTop = -37;
constexpr float c_SpinButton = 36;
constexpr float c_SpinInset = 6;
constexpr float c_SpinGap = 4;
constexpr float c_SpinMargin = 16;
constexpr ShadowLook c_SmallShadow{3, 3.5f, 0.12f};
constexpr UINT_PTR c_SpinRepeatTimer = 1;
constexpr UINT c_SpinRepeatDelay = 250;
constexpr UINT c_SpinRepeatInterval = 250;

struct SpinState {
    Flyout flyout;
    int ownerId = 0;
    bool open = false;
    // 0 is the up button, 1 the down one.
    bool enabled[2] = {true, true};
    int hovered = -1;
    int pressed = -1;
    std::function<void(int)> onStep;
};

SpinState &Spin() {
    static SpinState state;
    return state;
}

D2D1_RECT_F SpinPanel() {
    return D2D1::RectF(c_SpinMargin, c_SpinMargin, c_SpinMargin + c_SpinWidth,
                       c_SpinMargin + c_SpinHeight);
}

D2D1_RECT_F SpinButtonRect(int index) {
    D2D1_RECT_F panel = SpinPanel();
    float top = panel.top + c_SpinInset +
                (c_SpinButton + c_SpinGap) * static_cast<float>(index);
    return D2D1::RectF(panel.left + c_SpinInset, top,
                       panel.left + c_SpinInset + c_SpinButton,
                       top + c_SpinButton);
}

void RenderSpin() {
    SpinState &state = Spin();
    state.flyout.surface.Render([&](Canvas &canvas) {
        const Palette &colors = Colors();
        D2D1_RECT_F rect = SpinPanel();
        if (!HighContrast()) {
            DrawShadow(canvas, D2D1_ROUNDED_RECT{rect, c_Radius, c_Radius},
                       D2D1::SizeF(c_SpinWidth + 2 * c_SpinMargin,
                                   c_SpinHeight + 2 * c_SpinMargin),
                       c_SmallShadow, true);
        }
        DrawOutline(canvas, rect, c_Radius);
        for (int i = 0; i < 2; i++) {
            D2D1_RECT_F button = SpinButtonRect(i);
            bool hot = state.enabled[i] && state.hovered == i;
            bool held = hot && state.pressed == i;
            D2D1_COLOR_F ink = !state.enabled[i] ? colors.textDisabled
                               : held            ? colors.textTertiary
                                                 : colors.textSecondary;
            if (HighContrast()) {
                const SystemColors &s = colors.system;
                ink = !state.enabled[i] ? s.grayText
                      : hot             ? s.highlightText
                                        : s.buttonText;
            }
            SubtleFill(canvas, button, held, hot);
            canvas.Glyph(i == 0 ? L'\xE70E' : L'\xE70D', Font().glyph16.Get(),
                         button, ink);
        }
    });
}

int SpinAt(LPARAM lParam) {
    D2D1_POINT_2F point = ToEpx(lParam);
    for (int i = 0; i < 2; i++) {
        if (Contains(SpinButtonRect(i), point)) {
            return i;
        }
    }
    return -1;
}

void FireSpin(int index) {
    SpinState &state = Spin();
    if (state.onStep && state.enabled[index]) {
        state.onStep(index == 0 ? 1 : -1);
    }
}

LRESULT CALLBACK SpinProc(HWND window, UINT message, WPARAM wParam,
                          LPARAM lParam) {
    SpinState &state = Spin();
    switch (message) {
    case WM_NCHITTEST:
        return HitPanel(window, lParam, SpinPanel());
    case WM_MOUSEMOVE: {
        int index = SpinAt(lParam);
        if (state.pressed >= 0 && index != state.pressed) {
            index = -1;
        }
        if (index != state.hovered) {
            state.hovered = index;
            RenderSpin();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (state.pressed < 0 && state.hovered >= 0) {
            state.hovered = -1;
            RenderSpin();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int index = SpinAt(lParam);
        if (index >= 0 && state.enabled[index]) {
            state.pressed = index;
            state.hovered = index;
            SetCapture(window);
            FireSpin(index);
            SetTimer(window, c_SpinRepeatTimer, c_SpinRepeatDelay, nullptr);
            RenderSpin();
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == c_SpinRepeatTimer && state.pressed >= 0) {
            if (state.hovered == state.pressed) {
                FireSpin(state.pressed);
            }
            SetTimer(window, c_SpinRepeatTimer, c_SpinRepeatInterval, nullptr);
        }
        return 0;
    case WM_LBUTTONUP:
        state.pressed = -1;
        KillTimer(window, c_SpinRepeatTimer);
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        state.hovered = SpinAt(lParam);
        RenderSpin();
        return 0;
    case WM_CAPTURECHANGED:
        if (state.pressed >= 0) {
            state.pressed = -1;
            KillTimer(window, c_SpinRepeatTimer);
            RenderSpin();
        }
        return 0;
    }
    return FlyoutDefProc(window, message, wParam, lParam);
}

// ---------------------------------------------------------------- tooltip

// Measured on the WinUI tooltip: caption type padded 9, 6, 9, 8 in a panel
// at most 320 wide with corners of 4, centered 4.5 above its target; it
// fades in and lets the pointer through.
constexpr wchar_t c_TooltipClass[] = L"MacishTypeSettingsTooltip";
constexpr float c_TooltipPaddingX = 9;
constexpr float c_TooltipPaddingTop = 6;
constexpr float c_TooltipPaddingBottom = 8;
constexpr float c_TooltipMaxWidth = 320;
constexpr float c_TooltipRadius = 4;
constexpr float c_TooltipGap = 4.5f;
constexpr float c_TooltipMargin = 16;

struct TooltipState {
    Flyout flyout;
    bool open = false;
    ComPtr<IDWriteTextLayout> layout;
    float width = 0;
    float height = 0;
};

TooltipState &Tip() {
    static TooltipState state;
    return state;
}

D2D1_RECT_F TooltipPanel() {
    TooltipState &state = Tip();
    return D2D1::RectF(c_TooltipMargin, c_TooltipMargin,
                       c_TooltipMargin + state.width,
                       c_TooltipMargin + state.height);
}

LRESULT CALLBACK TooltipProc(HWND window, UINT message, WPARAM wParam,
                             LPARAM lParam) {
    return message == WM_NCHITTEST
               ? HTTRANSPARENT
               : FlyoutDefProc(window, message, wParam, lParam);
}

} // namespace

// ---------------------------------------------------------------- popup api

void OpenPopup(Widget *anchor, std::vector<PopupItem> items, int selected,
               bool alignSelected, std::function<void(int)> onChoose) {
    if (!BeginPopup(alignSelected ? Kind::Combo : Kind::Menu, anchor->id)) {
        return;
    }
    Window &owner = *TheApp().window;
    PopupState &state = State();
    state.items = std::move(items);
    state.selected = selected;
    state.onChoose = std::move(onChoose);
    if (state.keyboard) {
        state.hovered = Enabled(selected) ? selected : NextEnabled(-1, 1);
    }

    float scale = owner.Scale();
    RECT anchorRect = owner.ToScreenPixels(anchor, anchor->bounds);
    float widest = WidestText(&PopupItem::text, Font().body.Get());
    if (state.kind == Kind::Combo) {
        float anchorWidth =
            static_cast<float>(anchorRect.right - anchorRect.left) / scale;
        float natural =
            widest + (HasGlyphs() ? 28.0f : 0.0f) + c_TextLeft + 11 + c_RowSide;
        state.width = std::max(anchorWidth - 2 * c_ControlInset, natural);
        state.height = 2 * c_PanelPadding +
                       c_RowPitch * static_cast<float>(state.items.size());
    } else {
        state.width =
            std::max(c_MenuMinWidth, MenuTextLeft() + widest + c_MenuTextRight);
        state.height = 2 * c_MenuPadding +
                       c_MenuRowPitch * static_cast<float>(state.items.size());
    }

    float panelLeft;
    float panelTop;
    if (state.kind == Kind::Combo && selected >= 0) {
        panelLeft =
            static_cast<float>(anchorRect.left) + c_ControlInset * scale;
        float anchorMiddle =
            static_cast<float>(anchorRect.top + anchorRect.bottom) / 2;
        panelTop = anchorMiddle -
                   (c_PanelPadding +
                    c_RowPitch * (static_cast<float>(selected) + 0.5f)) *
                       scale;
    } else if (state.kind == Kind::Combo) {
        panelLeft = static_cast<float>(anchorRect.right) - state.width * scale;
        panelTop = static_cast<float>(anchorRect.bottom) + 4 * scale;
    } else {
        // The gap is measured from the outline, one outside the panel.
        float anchorCenter =
            static_cast<float>(anchorRect.left + anchorRect.right) / 2;
        panelLeft = anchorCenter - state.width * scale / 2;
        float aboveTop = static_cast<float>(anchorRect.top) -
                         (c_MenuGap + 1 + state.height) * scale;
        state.above = aboveTop - scale >= static_cast<float>(WorkArea().top);
        panelTop = state.above ? aboveTop
                               : static_cast<float>(anchorRect.bottom) +
                                     (c_MenuGap + 1) * scale;
    }
    ShowPopupAt(panelLeft, panelTop);
}

void OpenContextMenu(POINT screen, bool keyboard, std::vector<PopupItem> items,
                     std::function<void(int)> onChoose) {
    if (!BeginPopup(Kind::Context, 0)) {
        return;
    }
    Window &owner = *TheApp().window;
    PopupState &state = State();
    state.items = std::move(items);
    state.selected = -1;
    state.onChoose = std::move(onChoose);
    state.keyboard = keyboard;
    if (keyboard) {
        state.hovered = NextEnabled(-1, 1);
    }
    float widest = WidestText(&PopupItem::text, Font().body.Get());
    float shortcuts = WidestText(&PopupItem::shortcut, Font().caption.Get());
    float right = shortcuts > 0 ? c_ContextShortcutGap + shortcuts +
                                      c_ContextShortcutRight
                                : c_MenuTextRight;
    state.width = std::max(c_ContextMinWidth, MenuTextLeft() + widest + right);
    state.height = 2 * c_ContextPadding +
                   c_MenuRowPitch * static_cast<float>(state.items.size());
    float scale = owner.Scale();
    // The outline's corner sits at the point, one outside the panel.
    float panelLeft = static_cast<float>(screen.x) + scale;
    float panelTop =
        static_cast<float>(screen.y) + (c_ContextOffsetY + 1) * scale;
    RECT work = WorkArea();
    if (panelTop + state.height * scale > static_cast<float>(work.bottom)) {
        panelTop = static_cast<float>(screen.y) -
                   (c_ContextOffsetY + 1 + state.height) * scale;
    }
    if (panelLeft + state.width * scale > static_cast<float>(work.right)) {
        panelLeft = static_cast<float>(screen.x) - (1 + state.width) * scale;
    }
    ShowPopupAt(panelLeft, panelTop);
}

void OpenConfirm(Widget *anchor, const std::wstring &question,
                 const std::wstring &detail, std::wstring action,
                 std::function<void()> onConfirm) {
    if (!BeginPopup(Kind::Confirm, anchor->id)) {
        return;
    }
    Window &owner = *TheApp().window;
    PopupState &state = State();
    state.items.clear();
    state.action = std::move(action);
    state.onConfirm = std::move(onConfirm);
    float buttonWidth =
        std::max(c_ConfirmButtonWidth,
                 MeasureTextWidth(UIDevices().dwrite.Get(), Font().body.Get(),
                                  state.action) +
                     22);
    float content =
        std::min(c_ConfirmMaxWidth,
                 std::max({MeasureTextWidth(UIDevices().dwrite.Get(),
                                            Font().body.Get(), question),
                           MeasureTextWidth(UIDevices().dwrite.Get(),
                                            Font().caption.Get(), detail),
                           buttonWidth}));
    state.question = WrappedLayout(UIDevices().dwrite.Get(), question,
                                   Font().body.Get(), content);
    state.detail = WrappedLayout(UIDevices().dwrite.Get(), detail,
                                 Font().caption.Get(), content);
    state.width = c_ConfirmPaddingLeft + content + c_ConfirmPaddingRight;
    state.height = c_ConfirmPaddingTop + LayoutHeight(state.question.Get()) +
                   c_ConfirmDetailGap + LayoutHeight(state.detail.Get()) +
                   c_ConfirmButtonGap + c_ConfirmButtonHeight +
                   c_ConfirmPaddingBottom;
    float scale = owner.Scale();
    RECT anchorRect = owner.ToScreenPixels(anchor, anchor->bounds);
    // Right-aligned outlines; the panel is one inside its outline.
    float panelLeft =
        static_cast<float>(anchorRect.right) - (state.width + 1) * scale;
    float belowTop =
        static_cast<float>(anchorRect.bottom) + (c_ConfirmGap + 1) * scale;
    state.above =
        belowTop + state.height * scale > static_cast<float>(WorkArea().bottom);
    float panelTop = state.above ? static_cast<float>(anchorRect.top) -
                                       (c_ConfirmGap + 1 + state.height) * scale
                                 : belowTop;
    ShowPopupAt(panelLeft, panelTop);
}

void ClosePopup() {
    PopupState &state = State();
    if (!state.open) {
        return;
    }
    state.open = false;
    state.onChoose = nullptr;
    state.onConfirm = nullptr;
    if (GetCapture() == state.flyout.window) {
        ReleaseCapture();
    }
    ShowWindow(state.flyout.window, SW_HIDE);
    state.flyout.surface.Detach();
    TheApp().window->Invalidate();
}

bool PopupOpen() { return State().open; }

HWND PopupWindow() { return State().flyout.window; }

Widget *PopupAnchor() {
    return State().open ? FindWidget(State().anchorId) : nullptr;
}

bool PopupKey(UINT key) {
    PopupState &state = State();
    if (!state.open) {
        return false;
    }
    if (state.kind == Kind::Confirm) {
        if (key == VK_ESCAPE) {
            ClosePopup();
        } else if (key == VK_RETURN || key == VK_SPACE) {
            Confirm();
        } else if (key == VK_TAB && !state.keyboard) {
            state.keyboard = true;
            RenderPopup();
        }
        return true;
    }
    switch (key) {
    case VK_ESCAPE:
    case VK_TAB:
        ClosePopup();
        return key == VK_ESCAPE;
    case VK_UP:
    case VK_DOWN: {
        int from = state.hovered >= 0 ? state.hovered : state.selected;
        int step = key == VK_DOWN ? 1 : -1;
        int next = NextEnabled(
            from >= 0 ? from
                      : (step > 0 ? -1 : static_cast<int>(state.items.size())),
            step);
        if (next >= 0) {
            state.hovered = next;
            state.keyboard = true;
            RenderPopup();
        }
        return true;
    }
    case VK_RETURN:
    case VK_SPACE:
        Choose(state.hovered >= 0 ? state.hovered : state.selected);
        return true;
    }
    return true;
}

// ---------------------------------------------------------------- spin api

void OpenSpin(Widget *owner, std::function<void(int)> onStep) {
    SpinState &state = Spin();
    PrepareFlyout(state.flyout, c_SpinClass, SpinProc);
    if (state.flyout.window == nullptr) {
        return;
    }
    state.ownerId = owner->id;
    state.onStep = std::move(onStep);
    state.open = true;
    state.hovered = -1;
    state.pressed = -1;
    // Sized before the first frame, so the swap chain matches the window.
    PlaceFlyoutWindow(state.flyout.window, 0, 0,
                      D2D1::SizeF(c_SpinWidth, c_SpinHeight), c_SpinMargin,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    PlaceMaterial(state.flyout, SpinPanel(), c_Radius);
    RenderSpin();
    PlaceSpin();
}

void UpdateSpin(bool upEnabled, bool downEnabled) {
    SpinState &state = Spin();
    if (state.enabled[0] == upEnabled && state.enabled[1] == downEnabled) {
        return;
    }
    state.enabled[0] = upEnabled;
    state.enabled[1] = downEnabled;
    if (state.open) {
        RenderSpin();
    }
}

void PlaceSpin() {
    SpinState &state = Spin();
    if (!state.open) {
        return;
    }
    Widget *owner = FindWidget(state.ownerId);
    HWND edit = owner ? owner->FocusWindow() : nullptr;
    if (edit == nullptr || !IsWindowVisible(edit)) {
        ShowWindow(state.flyout.window, SW_HIDE);
        return;
    }
    Window &window = *TheApp().window;
    float scale = window.Scale();
    RECT box = window.ToScreenPixels(owner, owner->bounds);
    // The panel sits 1 inside its outline.
    float panelLeft = static_cast<float>(box.right) + (c_SpinLeft + 1) * scale;
    float panelTop = static_cast<float>(box.top) + (c_SpinTop + 1) * scale;
    PlaceFlyoutWindow(state.flyout.window, panelLeft, panelTop,
                      D2D1::SizeF(c_SpinWidth, c_SpinHeight), c_SpinMargin,
                      SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CloseSpin(const Widget *owner) {
    SpinState &state = Spin();
    if (!state.open || owner->id != state.ownerId) {
        return;
    }
    state.open = false;
    state.onStep = nullptr;
    state.pressed = -1;
    KillTimer(state.flyout.window, c_SpinRepeatTimer);
    if (GetCapture() == state.flyout.window) {
        ReleaseCapture();
    }
    ShowWindow(state.flyout.window, SW_HIDE);
    state.flyout.surface.Detach();
}

// ---------------------------------------------------------------- tooltip api

void ShowTooltip(Widget *target) {
    const std::wstring text = target->TooltipText();
    TooltipState &state = Tip();
    HideTooltip();
    PrepareFlyout(state.flyout, c_TooltipClass, TooltipProc);
    if (state.flyout.window == nullptr || text.empty()) {
        return;
    }
    Window &owner = *TheApp().window;
    float scale = owner.Scale();
    float textWidth = std::min(
        MeasureTextWidth(UIDevices().dwrite.Get(), Font().caption.Get(), text),
        c_TooltipMaxWidth - 2 * c_TooltipPaddingX - 2);
    state.layout = WrappedLayout(UIDevices().dwrite.Get(), text,
                                 Font().caption.Get(), textWidth + 0.5f);
    state.width = textWidth + 2 * c_TooltipPaddingX;
    state.height = LayoutHeight(state.layout.Get()) + c_TooltipPaddingTop +
                   c_TooltipPaddingBottom;
    RECT anchor = owner.ToScreenPixels(target, target->bounds);
    RECT work = WorkArea();
    float panelLeft = static_cast<float>(anchor.left + anchor.right) / 2 -
                      state.width * scale / 2;
    float panelTop = static_cast<float>(anchor.top) -
                     (c_TooltipGap + 1 + state.height) * scale;
    if (panelTop < static_cast<float>(work.top)) {
        panelTop =
            static_cast<float>(anchor.bottom) + (c_TooltipGap + 1) * scale;
    }
    panelLeft =
        std::clamp(panelLeft, static_cast<float>(work.left),
                   static_cast<float>(work.right) - state.width * scale);
    PlaceFlyoutWindow(state.flyout.window, panelLeft, panelTop,
                      D2D1::SizeF(state.width, state.height), c_TooltipMargin,
                      SWP_NOACTIVATE);
    PlaceMaterial(state.flyout, TooltipPanel(), c_TooltipRadius);
    state.flyout.surface.Render([&](Canvas &canvas) {
        D2D1_RECT_F panel = TooltipPanel();
        if (!HighContrast()) {
            DrawShadow(
                canvas,
                D2D1_ROUNDED_RECT{panel, c_TooltipRadius, c_TooltipRadius},
                D2D1::SizeF(state.width + 2 * c_TooltipMargin,
                            state.height + 2 * c_TooltipMargin),
                c_SmallShadow, true);
        }
        DrawOutline(canvas, panel, c_TooltipRadius);
        canvas.Layout(state.layout.Get(),
                      D2D1::Point2F(panel.left + c_TooltipPaddingX,
                                    panel.top + c_TooltipPaddingTop),
                      Colors().textPrimary);
    });
    FadeIn(state.flyout.surface.Composition().Root(), c_TooltipFadeDuration);
    ShowWindow(state.flyout.window, SW_SHOWNOACTIVATE);
    state.open = true;
}

void HideTooltip() {
    TooltipState &state = Tip();
    if (!state.open) {
        return;
    }
    state.open = false;
    ShowWindow(state.flyout.window, SW_HIDE);
    state.flyout.surface.Detach();
}

namespace {

class SettingsPopupHost : public PopupHost {
public:
    bool IsOpen() const override { return PopupOpen(); }
    void Close() override { ClosePopup(); }
    bool Key(UINT key) override { return PopupKey(key); }
    Widget *Anchor() const override { return PopupAnchor(); }
    HWND Hwnd() const override { return PopupWindow(); }
    void OwnerMoved() override { PlaceSpin(); }
};

class SettingsTooltipHost : public TooltipHost {
public:
    void Show(Widget *target) override { ShowTooltip(target); }
    void Hide() override { HideTooltip(); }
};

} // namespace

PopupHost &ThePopupHost() {
    static SettingsPopupHost host;
    return host;
}

TooltipHost &TheTooltipHost() {
    static SettingsTooltipHost host;
    return host;
}

} // namespace MacishType::Windows
