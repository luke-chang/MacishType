#pragma once

#include <windows.h>

#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "../../MacishTypeUI/Platform/FlyoutScroller.h"
#include "../../MacishTypeUI/Platform/FlyoutTiming.h"
#include "ContextMenuTypes.h"
#include "FlyoutKey.h"
#include "FlyoutShield.h"
#include "FlyoutWindow.h"

namespace MacishType::Windows {

// UI-thread half of the input method's menu: toggles and actions in groups,
// sliding out from behind the taskbar centered on its anchor, over a shield
// for light dismiss, and gone at once when it closes. Too tall for the work
// area, the rows scroll the way the switcher's do; too wide, the labels are
// cut off. A chosen row is reported by its id ahead of the close; both go
// out through the sink, and the loop thread never touches this class
// directly.
class ContextMenuPanel : public FlyoutWindow {
public:
    using EventSink = std::function<void(
        ContextMenuEvent kind, const std::string &id, uint64_t generation)>;

    explicit ContextMenuPanel(EventSink sink);

    // Lays out, positions and slides the menu in; one already up takes the
    // new rows in place.
    void Show(ContextMenuSnapshot snapshot);
    // The arrows, Tab, Enter and Escape; the chord never reaches the menu.
    void Key(FlyoutKey key);
    void Dismiss();

protected:
    ResolvedFlyoutTheme ThemeFor(ThemeMode mode) const override;
    POINT Layout(const FlyoutDock &dock) override;
    D2D1_RECT_F PanelRect() const override;
    void DrawFill(const D2D1_ROUNDED_RECT &panel) override;
    void DrawContent() override;
    void OnScaleChanged() override;
    bool OnWindowCreated() override;
    void OnDisplayChanged() override;
    bool Advance(bool *repaint) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnButtonDown(POINT point) override;
    void OnButtonUp(POINT point) override;
    void OnCaptureLost() override;
    void OnWheel(int delta) override;
    LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) override;

private:
    static constexpr UINT c_DismissMessage = c_FirstSubclassMessage;

    // Where a row and its text go, taken once per layout.
    struct RowLayout {
        // Logical: where the row starts down the list, and how much room the
        // label leaves at the panel's right.
        float top = 0.0f;
        float labelTail = 0.0f;
        // Device pixels. Text is placed by its ink, which only the text and
        // the scale decide: the offset from the row's center to the top of
        // the text's layout box.
        float labelTop = 0.0f;
        float acceleratorTop = 0.0f;
    };

    bool CreateFormats();
    void Close();
    void Choose(int index);
    void Emit(ContextMenuEvent kind, const std::string &id);
    void MoveFocus(int step);
    int ItemCount() const;
    // A row that takes the pointer and the focus ring: enabled, and not a
    // separator.
    bool Selectable(int index) const;
    // Logical.
    float ItemHeight(int index) const;
    bool InPanel(POINT point) const;
    // Where the rows scroll: the panel less its padding above and below.
    D2D1_RECT_F ListBounds() const;
    int HitTest(POINT point) const;
    int HoverRow();
    void DrawRow(ID2D1DeviceContext *d2d, ID2D1SolidColorBrush *brush,
                 int index, float top);

    EventSink _sink;
    ContextMenuSnapshot _snapshot;
    std::unique_ptr<FlyoutShield> _shield;
    bool _shown = false;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _titleFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _acceleratorFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _checkFormat;
    // The check mark sits high in its line box, so it is placed by its ink
    // box as well.
    D2D1_RECT_F _checkInk = {};
    std::vector<RowLayout> _rows;
    // Logical.
    float _textLeft = 0.0f;
    // The work area is narrower than the longest row.
    bool _cutLabels = false;
    FlyoutScroller _scroller;

    // The slide in: where the panel is now, device pixels along the way out.
    float _slideOffset = 0.0f;
    FlyoutClock::time_point _slideStart = {};
    bool _sliding = false;

    int _hoverRow = -1;
    int _pressedRow = -1;
    int _focusRow = -1;
};

} // namespace MacishType::Windows
