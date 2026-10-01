#pragma once

#include <windows.h>

#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "ContextMenuTypes.h"
#include "FlyoutKey.h"
#include "FlyoutShield.h"
#include "FlyoutTiming.h"
#include "FlyoutWindow.h"

namespace MacishType::Windows {

// UI-thread half of the input method's menu: toggles and actions in groups,
// sliding out from behind the taskbar centered on its anchor, over a shield
// for light dismiss, and gone at once when it closes. A chosen row is
// reported by its id ahead of the close; both go out through the sink, and
// the loop thread never touches this class directly.
class ContextMenuPanel : public FlyoutWindow {
public:
    using EventSink = std::function<void(
        ContextMenuEvent kind, const std::string &id, uint64_t generation)>;

    explicit ContextMenuPanel(EventSink sink);
    ~ContextMenuPanel() override;

    // Lays out, positions and slides the menu in; one already up takes the
    // new rows in place.
    void Show(ContextMenuSnapshot snapshot);
    // The arrows, Tab, Enter and Escape; the chord never reaches the menu.
    void Key(FlyoutKey key);
    void Dismiss();

protected:
    ResolvedFlyoutTheme ThemeFor(ThemeMode mode) const override;
    POINT Layout(const RECT &work) override;
    D2D1_RECT_F PanelRect() const override;
    void DrawFill(const D2D1_ROUNDED_RECT &panel) override;
    void DrawContent() override;
    void OnScaleChanged() override;
    bool OnWindowCreated() override;
    void OnDisplayChanged() override;
    LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) override;

private:
    static constexpr UINT c_DismissMessage = c_FirstSubclassMessage;
    static constexpr UINT_PTR c_AnimationTimer = 1;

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
    int HitTest(POINT point) const;
    void DrawRow(ID2D1DeviceContext *d2d, ID2D1SolidColorBrush *brush,
                 int index, float top);
    void StartSlide();
    void Tick();
    void OnMouseMove(POINT point);
    void OnMouseLeave();
    void OnButtonDown(POINT point);
    void OnButtonUp(POINT point);

    EventSink _sink;
    ContextMenuSnapshot _snapshot;
    std::unique_ptr<FlyoutShield> _shield;
    bool _shown = false;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _titleFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _acceleratorFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _checkFormat;
    // Text is placed by its ink, which only the text and the scale decide:
    // the offset from a row's center to the top of its layout box, per row,
    // taken once per layout. The check mark sits high in its line box, so it
    // is placed by its ink box as well.
    std::vector<float> _labelTops;
    std::vector<float> _acceleratorTops;
    D2D1_RECT_F _checkInk = {};

    // Logical.
    float _panelWidth = 0.0f;
    float _panelHeight = 0.0f;
    // Device pixels: where the panel rests inside the window.
    D2D1_POINT_2F _panelOrigin = {};
    // The slide in: how far down the panel starts, and where it is now.
    float _slideDistance = 0.0f;
    float _slideOffset = 0.0f;
    FlyoutClock::time_point _slideStart = {};
    bool _sliding = false;

    int _hoverRow = -1;
    int _pressedRow = -1;
    int _focusRow = -1;
    bool _tracking = false;
};

} // namespace MacishType::Windows
