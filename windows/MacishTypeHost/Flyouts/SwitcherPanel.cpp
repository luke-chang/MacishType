#include "SwitcherPanel.h"

#include <windowsx.h>

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>

#include "../HostStrings.h"
#include "FlyoutDrawing.h"
#include "FlyoutStrings.h"
#include "SwitcherMetrics.h"

#pragma comment(lib, "shcore")

namespace MacishType::Windows {

namespace M = SwitcherMetrics;
using Microsoft::WRL::ComPtr;

namespace {

UINT DpiForMonitor(HMONITOR monitor) {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor == nullptr ||
        FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return 96;
    }
    return dpiX;
}

constexpr SwitcherChrome c_FullChrome = {M::c_HeaderHeight, M::c_FooterHeight,
                                         true, M::c_RailOpenHoldMs};
constexpr SwitcherChrome c_HudChrome = {0.0f, 0.0f, false,
                                        M::c_HudRailOpenHoldMs};

} // namespace

SwitcherPanel::SwitcherPanel(EventSink sink) : _sink(std::move(sink)) {}

SwitcherPanel::~SwitcherPanel() {
    if (Window() != nullptr) {
        KillTimer(Window(), c_AnimationTimer);
        KillTimer(Window(), c_RevealTimer);
    }
}

// Everything hanging off the old handle goes with it: the shield posts its
// dismiss there, the formats bake the DPI the window comes up with, and mouse
// tracking is per window.
bool SwitcherPanel::OnWindowCreated() {
    _tracking = false;
    _shield = std::make_unique<FlyoutShield>(Window(), c_DismissMessage);
    if (!CreateFormats()) {
        return false;
    }
    _title = LoadHostString(IDS_SWITCHER_TITLE);
    _settingsLabel = LoadHostString(IDS_SWITCHER_SETTINGS);
    return true;
}

bool SwitcherPanel::CreateFormats() {
    auto make = [&](float size, ComPtr<IDWriteTextFormat> &format) {
        return MakeTextFormat(DWrite(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                              size * Scale(), format);
    };
    if (!make(M::c_HeaderSize, _headerFormat) ||
        !make(M::c_FooterSize, _footerFormat) ||
        !make(M::c_ChipSize, _chipFormat)) {
        return false;
    }
    _chipFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    return _list.PrepareFormats(DWrite(), Scale());
}

void SwitcherPanel::Show(SwitcherSnapshot snapshot) {
    _snapshot = std::move(snapshot);
    if (!EnsureWindow()) {
        _list.SetEntries(std::move(_snapshot.entries), _snapshot.selected);
        if (_snapshot.hud) {
            // No window, but the chord still works: a release picks the
            // way the blind switch always did, the panel just never shows.
            _phase = Phase::Pending;
            return;
        }
        // No flyout, but the owner has to hear that none is up, or the TIP
        // keeps taking keys for it.
        Emit(SwitcherEvent::Closed, -1);
        return;
    }
    _list.SetEntries(std::move(_snapshot.entries), _snapshot.selected);
    _list.PrepareFormats(DWrite(), Scale());
    _list.SetRailOpenHold(Chrome().railOpenHold);
    RefreshMaterial(_snapshot.themeMode);
    Reposition();
    _list.ResetTransient();
    _hoverFooter = false;
    _pressedFooter = false;
    _tabRow = -1;
    if (_snapshot.hud &&
        (_phase == Phase::Hidden || _phase == Phase::Pending)) {
        // Laid out and waiting: a chord let go inside the delay picks
        // without the panel ever appearing. The user leaving for another
        // window meanwhile takes it down the way it takes the full flyout.
        _phase = Phase::Pending;
        ArmDismiss();
        SetTimer(Window(), c_RevealTimer, static_cast<UINT>(M::c_HudDelayMs),
                 nullptr);
        return;
    }
    Reveal();
}

void SwitcherPanel::Reveal() {
    CancelReveal();
    if (_phase == Phase::Hidden || _phase == Phase::Pending) {
        _slideOffset = _slideDistance;
    }
    // Drawn before it is shown, so the first frame on screen is the panel.
    Render();
    ArmDismiss();
    Raise(true);
    StartSlide(false);
}

void SwitcherPanel::CancelReveal() {
    if (Window() != nullptr) {
        KillTimer(Window(), c_RevealTimer);
    }
}

// The HUD goes on a key release, so nothing has to catch the pointer under
// it; a foreground change still has to take it down.
void SwitcherPanel::ArmDismiss() {
    if (Chrome().shield) {
        _shield->Show();
    } else {
        _shield->Watch();
    }
}

const SwitcherChrome &SwitcherPanel::Chrome() const {
    return _snapshot.hud ? c_HudChrome : c_FullChrome;
}

void SwitcherPanel::Key(SwitcherKey key) {
    // Waiting out the delay, or without a window at all, only the chord's
    // own keys and Escape count; on the way out, nothing does.
    bool chordKey = key == SwitcherKey::ChordNext ||
                    key == SwitcherKey::ChordReleased ||
                    key == SwitcherKey::Escape;
    if (_phase == Phase::Pending ? !chordKey : !Interactive()) {
        return;
    }
    // Without a footer the ring has no stop past the rows.
    int extraStops = Chrome().footer > 0.0f ? 1 : 0;
    int footer = _list.Count();
    switch (key) {
    case SwitcherKey::Down:
        _list.MoveFocus(1, extraStops);
        break;
    case SwitcherKey::Up:
        _list.MoveFocus(-1, extraStops);
        break;
    case SwitcherKey::Left:
    case SwitcherKey::Right:
        // Nothing to move to sideways: the stock brings the ring up on the
        // current entry and then ignores the key.
        if (_list.Focus() < 0) {
            _list.MoveFocus(0, extraStops);
        }
        break;
    case SwitcherKey::Tab:
        if (extraStops == 0) {
            break;
        }
        // Not another arrow key: it toggles between the list and the
        // footer, and the list keeps the entry it was on.
        if (_list.Focus() == footer) {
            _list.SetFocus(_tabRow >= 0 ? _tabRow : _list.Selected());
        } else {
            _tabRow = _list.Focus() < 0 ? _list.Selected() : _list.Focus();
            _list.SetFocus(footer);
        }
        _list.MoveFocus(0, 1);
        break;
    case SwitcherKey::Enter: {
        int focus = _list.Focus();
        if (focus < 0) {
            Close();
            return;
        }
        if (focus < footer) {
            Pick(focus);
            return;
        }
        // The settings page is not wired up yet: the footer only looks the
        // part.
        break;
    }
    case SwitcherKey::Escape:
        Close();
        return;
    case SwitcherKey::ChordNext:
        _list.SelectNext(_phase != Phase::Pending);
        break;
    case SwitcherKey::ChordReleased:
        Pick(_list.Selected());
        return;
    }
    if (_phase != Phase::Pending) {
        Invalidate();
    }
}

void SwitcherPanel::Dismiss() { Close(); }

bool SwitcherPanel::Interactive() const { return _phase == Phase::Shown; }

void SwitcherPanel::Emit(SwitcherEvent kind, int index) {
    if (_sink) {
        _sink(kind, index, _snapshot.generation);
    }
}

void SwitcherPanel::Pick(int index) {
    _list.SetSelected(index);
    Emit(SwitcherEvent::Picked, index);
    Close();
}

// Reported as closed the moment the slide out starts: the TIP hands the
// keyboard back at once rather than after the animation.
void SwitcherPanel::Close() {
    switch (_phase) {
    case Phase::Pending:
        // Never shown: nothing to slide, but the owner still hears it.
        CancelReveal();
        if (_shield) {
            _shield->Hide();
        }
        _phase = Phase::Hidden;
        Emit(SwitcherEvent::Closed, -1);
        return;
    case Phase::Shown:
        Emit(SwitcherEvent::Closed, -1);
        StartSlide(true);
        return;
    default:
        return;
    }
}

void SwitcherPanel::Reposition() {
    if (_repositioning) {
        return;
    }
    _repositioning = true;
    HMONITOR monitor =
        MonitorFromPoint(_snapshot.anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
    }
    SetDpi(DpiForMonitor(monitor));
    Layout(info.rcWork);
    SIZE size = WindowSize();
    SetWindowPos(Window(), HWND_TOPMOST, _windowOrigin.x, _windowOrigin.y,
                 size.cx, size.cy, SWP_NOACTIVATE);
    _repositioning = false;
}

void SwitcherPanel::Layout(const RECT &work) {
    float scale = Scale();
    _listHeight = _list.Height();
    _panelHeight = Chrome().header + _listHeight + Chrome().footer;
    LONG margin = std::lround(FlyoutMetrics::c_ShadowMargin * scale);
    LONG inset = static_cast<LONG>(M::c_CornerInset * scale);
    _panelOrigin = {static_cast<float>(margin), static_cast<float>(margin)};
    // The window reaches all the way down to the taskbar so the panel can be
    // slid out from behind it and clipped by the window edge, the way the
    // stock flyout is clipped by the work area.
    SIZE size = {
        std::lround((M::c_PanelWidth + 2 * FlyoutMetrics::c_ShadowMargin) *
                    scale),
        std::lround(_panelHeight * scale) + margin + inset};
    SetWindowSize(size);
    _slideDistance = static_cast<float>(size.cy - margin);
    // The stock flyout sits 13 logical in from the work area's bottom-right
    // corner, located by matching its screenshot against the tray icons. The
    // window is wider than the panel by the shadow margin on both sides, so
    // add that back; vertically it already ends at the taskbar.
    _windowOrigin = {work.right - inset + margin - size.cx,
                     work.bottom - size.cy};
}

void SwitcherPanel::Raise(bool show) {
    SetWindowPos(Window(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                     (show ? SWP_SHOWWINDOW : 0));
}

D2D1_RECT_F SwitcherPanel::PanelRect() const {
    float top = _panelOrigin.y + _slideOffset;
    return D2D1::RectF(_panelOrigin.x, top,
                       _panelOrigin.x + M::c_PanelWidth * Scale(),
                       top + _panelHeight * Scale());
}

D2D1_RECT_F SwitcherPanel::ListBounds() const {
    D2D1_RECT_F panel = PanelRect();
    float top = panel.top + Chrome().header * Scale();
    return D2D1::RectF(panel.left, top, panel.right,
                       top + _listHeight * Scale());
}

bool SwitcherPanel::InFooter(POINT point) const {
    D2D1_RECT_F panel = PanelRect();
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    return y >= ListBounds().bottom && y < panel.bottom && x >= panel.left &&
           x < panel.right;
}

void SwitcherPanel::DrawFill(const D2D1_ROUNDED_RECT &panel) {
    const FlyoutTheme &theme = Theme();
    const D2D1_RECT_F &rect = panel.rect;
    float footerTop = ListBounds().bottom;
    // Over acrylic the footer is not a separate solid but the same material
    // with less tint: its remaining backdrop share measures 1.34x the body's.
    PaintFill(panel, D2D1::RectF(rect.left, footerTop, rect.right, rect.bottom),
              theme.footer, theme.footerTintLevel,
              1.0f - theme.footerTintScale * (1.0f - theme.tintOpacity));
    PaintFill(panel, D2D1::RectF(rect.left, rect.top, rect.right, footerTop),
              theme.panel, theme.tintLevel, theme.tintOpacity);
}

void SwitcherPanel::DrawContent() {
    ID2D1DeviceContext *d2d = Context();
    if (Chrome().header > 0.0f) {
        DrawHeader(d2d);
    }
    _list.SetBounds(ListBounds());
    _list.Draw(d2d, Theme(), Accent());
    if (Chrome().footer > 0.0f) {
        DrawFooter(d2d);
    }
}

// The title, then the chord that cycles engines beside it, the way the stock
// header names the one that cycles layouts.
void SwitcherPanel::DrawHeader(ID2D1DeviceContext *d2d) {
    const FlyoutTheme &theme = Theme();
    float scale = Scale();
    D2D1_RECT_F panel = PanelRect();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(theme.textPrimary),
                                          &brush))) {
        return;
    }
    d2d->DrawTextW(_title.c_str(), static_cast<UINT32>(_title.size()),
                   _headerFormat.Get(),
                   D2D1::RectF(panel.left + M::c_HeaderTextLeft * scale,
                               panel.top + M::c_HeaderTextTop * scale,
                               panel.right,
                               panel.top + M::c_HeaderHeight * scale),
                   brush.Get());
    if (!_snapshot.chordHint) {
        return;
    }
    const std::wstring chips[] = {L"Ctrl", L"Shift"};
    float chipLeft = panel.left + M::c_HeaderTextLeft * scale +
                     MeasureTextWidth(DWrite(), _headerFormat.Get(), _title) +
                     M::c_ChipGap * scale;
    float chipTop = Snap(panel.top + M::c_ChipTop * scale);
    float chipBottom = Snap(panel.top + M::c_ChipBottom * scale);
    bool first = true;
    for (const std::wstring &chip : chips) {
        if (!first) {
            brush->SetColor(WashColor(theme.chipText));
            d2d->DrawTextW(L"+", 1, _chipFormat.Get(),
                           D2D1::RectF(chipLeft, chipTop,
                                       chipLeft + M::c_ChipGap * scale,
                                       chipBottom),
                           brush.Get());
            chipLeft += M::c_ChipGap * scale;
        }
        first = false;
        float chipWidth =
            std::max(M::c_ChipMinWidth * scale,
                     MeasureTextWidth(DWrite(), _chipFormat.Get(), chip) +
                         M::c_ChipPadding * scale);
        float boxLeft = Snap(chipLeft);
        float boxRight = Snap(chipLeft + chipWidth);
        float stroke = Snap(M::c_ChipBorderWidth * scale);
        D2D1_ROUNDED_RECT box = {
            D2D1::RectF(boxLeft + stroke / 2, chipTop + stroke / 2,
                        boxRight - stroke / 2, chipBottom - stroke / 2),
            M::c_ChipRadius * scale, M::c_ChipRadius * scale};
        brush->SetColor(WashColor(theme.chipBorder));
        d2d->DrawRoundedRectangle(box, brush.Get(), stroke);
        // Centered on the letters' ink, not on their line box: caps with no
        // descender fill the upper half of the line, so the line box sits
        // right while the letters read low.
        float textTop = chipTop;
        D2D1_RECT_F ink = {};
        if (InkBox(DWrite(), _chipFormat.Get(), chip, &ink)) {
            textTop += (chipBottom - chipTop - (ink.bottom - ink.top)) / 2 -
                       ink.top;
        }
        brush->SetColor(WashColor(theme.chipText));
        d2d->DrawTextW(chip.c_str(), static_cast<UINT32>(chip.size()),
                       _chipFormat.Get(),
                       D2D1::RectF(boxLeft, textTop, boxRight,
                                   textTop + (chipBottom - chipTop)),
                       brush.Get());
        chipLeft += chipWidth;
    }
}

// The footer is one wide button: its wash runs edge to edge and takes the
// panel's bottom corners, unlike the inset row washes. In high contrast it
// takes no fill at all -- only its label changes color, which is the one
// place the rows and the footer diverge.
void SwitcherPanel::DrawFooter(ID2D1DeviceContext *d2d) {
    const FlyoutTheme &theme = Theme();
    float scale = Scale();
    D2D1_RECT_F panel = PanelRect();
    float footerTop = ListBounds().bottom;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(theme.divider), &brush))) {
        return;
    }
    d2d->FillRectangle(D2D1::RectF(panel.left, footerTop, panel.right,
                                   footerTop + M::c_DividerHeight * scale),
                       brush.Get());

    Wash fill = Wash{0x000000, 0.0f};
    if (!theme.highContrast && (_hoverFooter || _pressedFooter)) {
        fill = _pressedFooter ? theme.subtleTertiary : theme.subtleSecondary;
    }
    if (fill.alpha > 0.0f) {
        float radius = FlyoutMetrics::c_CornerRadius * scale;
        D2D1_ROUNDED_RECT rounded = {panel, radius, radius};
        d2d->PushAxisAlignedClip(
            D2D1::RectF(panel.left, footerTop + M::c_DividerHeight * scale,
                        panel.right, panel.bottom),
            D2D1_ANTIALIAS_MODE_ALIASED);
        brush->SetColor(WashColor(fill));
        d2d->FillRoundedRectangle(rounded, brush.Get());
        d2d->PopAxisAlignedClip();
    }

    brush->SetColor(WashColor(_pressedFooter ? theme.footerTextPressed
                              : _hoverFooter ? theme.footerTextHover
                                             : theme.footerText));
    d2d->DrawTextW(_settingsLabel.c_str(),
                   static_cast<UINT32>(_settingsLabel.size()),
                   _footerFormat.Get(),
                   D2D1::RectF(panel.left + M::c_FooterTextLeft * scale,
                               footerTop + M::c_FooterTextTop * scale,
                               panel.right,
                               footerTop + M::c_FooterHeight * scale),
                   brush.Get());

    if (_list.Focus() == _list.Count()) {
        DrawFocusRing(
            d2d, theme,
            D2D1::RectF(panel.left + M::c_FocusFooterInset * scale,
                        footerTop +
                            (M::c_DividerHeight + M::c_FocusFooterTop) * scale,
                        panel.right - M::c_FocusFooterInset * scale,
                        panel.bottom - M::c_FocusInset * scale / 2),
            scale);
    }
}

void SwitcherPanel::OnScaleChanged() { CreateFormats(); }

void SwitcherPanel::OnDisplayChanged() {
    Reposition();
    ArmDismiss();
    Raise(false);
}

void SwitcherPanel::StartTimer() {
    SetTimer(Window(), c_AnimationTimer, 8, nullptr);
}

void SwitcherPanel::Invalidate() {
    StartTimer();
    Render();
}

// Retargeting mid-slide starts from wherever the panel currently is, so a
// fast toggle does not jump.
void SwitcherPanel::StartSlide(bool hiding) {
    _phase = hiding ? Phase::Hiding : Phase::Shown;
    _sliding = true;
    _slideFrom = _slideOffset;
    _slideStart = FlyoutClock::now();
    StartTimer();
}

void SwitcherPanel::Tick() {
    bool busy = false;
    bool repaint = false;
    if (_sliding) {
        repaint = true;
        bool hiding = _phase == Phase::Hiding;
        float progress = std::min(1.0f, ElapsedMs(_slideStart) / M::c_SlideMs);
        // Out is a hard decelerate; in is its mirror, so the panel leaves
        // the way it arrived.
        float eased =
            hiding ? 1.0f - EaseOut(1.0f - progress) : EaseOut(progress);
        float target = hiding ? _slideDistance : 0.0f;
        _slideOffset = _slideFrom + (target - _slideFrom) * eased;
        if (progress >= 1.0f) {
            _sliding = false;
            if (hiding) {
                ShowWindow(Window(), SW_HIDE);
                _shield->Hide();
                _phase = Phase::Hidden;
                _hoverFooter = false;
                _pressedFooter = false;
                _list.OnMouseLeave();
            } else {
                _list.Settled();
            }
        } else {
            busy = true;
        }
    }
    bool listMoved = false;
    if (_list.Tick(&listMoved)) {
        busy = true;
    }
    // The scrollbar's holds keep the timer alive without moving a pixel;
    // only a frame that moved one is worth drawing.
    if ((repaint || listMoved) && _phase != Phase::Hidden) {
        Render();
    }
    if (!busy) {
        KillTimer(Window(), c_AnimationTimer);
    }
}

void SwitcherPanel::OnMouseMove(POINT point) {
    if (!_tracking) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, Window(), 0};
        TrackMouseEvent(&track);
        _tracking = true;
    }
    if (!Interactive()) {
        return;
    }
    _list.OnMouseMove(point);
    _hoverFooter = !_list.Pressed() && InFooter(point);
    Invalidate();
}

void SwitcherPanel::OnMouseLeave() {
    _tracking = false;
    bool repaint = _list.OnMouseLeave();
    if (_hoverFooter) {
        _hoverFooter = false;
        repaint = true;
    }
    if (repaint) {
        Render();
    }
}

void SwitcherPanel::OnButtonDown(POINT point) {
    if (!Interactive()) {
        return;
    }
    if (InFooter(point)) {
        _pressedFooter = true;
        SetCapture(Window());
        Render();
        return;
    }
    if (_list.OnButtonDown(point)) {
        SetCapture(Window());
        Invalidate();
    }
}

void SwitcherPanel::OnButtonUp(POINT point) {
    if (_pressedFooter) {
        // The settings page is not wired up yet: the footer only looks the
        // part.
        _pressedFooter = false;
        ReleaseCapture();
        Render();
        return;
    }
    if (!_list.Pressed()) {
        return;
    }
    std::optional<int> picked = _list.OnButtonUp(point);
    ReleaseCapture();
    if (picked && Interactive()) {
        Pick(*picked);
        return;
    }
    Invalidate();
}

void SwitcherPanel::OnWheel(int delta) {
    if (!Interactive()) {
        return;
    }
    _list.OnWheel(delta);
    StartTimer();
}

LRESULT SwitcherPanel::HandleMessage(UINT message, WPARAM wparam,
                                     LPARAM lparam) {
    switch (message) {
    case WM_TIMER:
        if (wparam == c_AnimationTimer) {
            Tick();
        } else if (wparam == c_RevealTimer) {
            Reveal();
        }
        return 0;
    // The footer reads as a link, and the stock flyout swaps to the hand
    // cursor over it.
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && Interactive()) {
            POINT point = {};
            GetCursorPos(&point);
            ScreenToClient(Window(), &point);
            if (InFooter(point)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_MOUSEMOVE:
        OnMouseMove({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_MOUSELEAVE:
        OnMouseLeave();
        return 0;
    case WM_LBUTTONDOWN:
        OnButtonDown({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_LBUTTONUP:
        OnButtonUp({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(GET_WHEEL_DELTA_WPARAM(wparam));
        return 0;
    case c_DismissMessage:
        Close();
        return 0;
    default:
        break;
    }
    return FlyoutWindow::HandleMessage(message, wparam, lparam);
}

} // namespace MacishType::Windows
