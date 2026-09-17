#pragma once

#include <windows.h>

#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../ThemeMode.h"
#include "FlyoutShield.h"
#include "FlyoutTiming.h"
#include "FlyoutWindow.h"
#include "SwitcherList.h"
#include "SwitcherTypes.h"

namespace MacishType::Windows {

// What frames the list: the full flyout's header, footer and shield, or
// nothing for the HUD, whose scrollbar also lingers a little longer.
struct SwitcherChrome {
    float header;
    float footer;
    bool shield;
    float railOpenHold;
};

// UI-thread half of the switcher: the full flyout -- header with the chord
// chips, the list, the settings footer -- sliding out from behind the taskbar
// at the work area's bottom-right corner, with a shield underneath for light
// dismiss. As the chord's HUD it is the list alone, no shield, and it waits
// out a delay before showing. Picks and closes go out through the sink; the
// loop thread never touches this class directly.
class SwitcherPanel : public FlyoutWindow {
public:
    using EventSink =
        std::function<void(SwitcherEvent kind, int index, uint64_t generation)>;

    explicit SwitcherPanel(EventSink sink);
    ~SwitcherPanel() override;

    // Lays out, positions and slides the flyout in for the snapshot; a
    // flyout already up takes the new content in place.
    void Show(SwitcherSnapshot snapshot);
    void Key(SwitcherKey key);
    void Dismiss();

protected:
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
    static constexpr UINT_PTR c_RevealTimer = 2;

    bool CreateFormats();
    // Lays the panel out against the work area and DPI of the anchor's
    // monitor and moves the window there; taken again before every show and
    // whenever the desktop changes under an open flyout.
    void Reposition();
    void Layout(const RECT &work);
    // Puts the window at the top of the topmost band, showing it if asked.
    void Raise(bool show);
    // Puts a laid-out panel on screen and slides it in.
    void Reveal();
    // Drops a reveal still waiting on its timer.
    void CancelReveal();
    // The full flyout's shield, or the HUD's bare foreground watch.
    void ArmDismiss();
    // Repaints now and keeps ticking for whatever animates.
    void Invalidate();
    const SwitcherChrome &Chrome() const;
    // Shown and not on its way out.
    bool Interactive() const;
    D2D1_RECT_F ListBounds() const;
    bool InFooter(POINT point) const;
    void DrawHeader(ID2D1DeviceContext *d2d);
    void DrawFooter(ID2D1DeviceContext *d2d);
    void StartSlide(bool hiding);
    void StartTimer();
    void Tick();
    void Pick(int index);
    void Close();
    void Emit(SwitcherEvent kind, int index);
    void OnMouseMove(POINT point);
    void OnMouseLeave();
    void OnButtonDown(POINT point);
    void OnButtonUp(POINT point);
    void OnWheel(int delta);

    EventSink _sink;
    SwitcherSnapshot _snapshot;
    SwitcherList _list;
    std::unique_ptr<FlyoutShield> _shield;
    // Pending is a HUD waiting out its delay, or one with no window at all:
    // laid out, not shown, though the chord still reaches it and a release
    // picks unseen. Hiding is the slide out, when nothing answers any more.
    enum class Phase { Hidden, Pending, Shown, Hiding };
    Phase _phase = Phase::Hidden;
    bool _repositioning = false;
    std::wstring _title;
    std::wstring _settingsLabel;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _headerFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _footerFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _chipFormat;

    // Logical.
    float _listHeight = 0.0f;
    float _panelHeight = 0.0f;
    // Device pixels: where the panel sits inside the window, and where the
    // window sits on the screen.
    D2D1_POINT_2F _panelOrigin = {};
    POINT _windowOrigin = {};
    // The slide: how far down the panel starts, and where it is now.
    float _slideDistance = 0.0f;
    float _slideOffset = 0.0f;
    float _slideFrom = 0.0f;
    FlyoutClock::time_point _slideStart = {};
    bool _sliding = false;

    bool _hoverFooter = false;
    bool _pressedFooter = false;
    // The row the ring was on before Tab moved it to the footer.
    int _tabRow = -1;
    bool _tracking = false;
};

} // namespace MacishType::Windows
