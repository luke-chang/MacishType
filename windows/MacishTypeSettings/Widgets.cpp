#include "Widgets.h"

#include <commctrl.h>
#include <oleacc.h>
#include <richedit.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../MacishTypeUI/Look/ButtonLook.h"
#include "../MacishTypeUI/Look/CardLook.h"
#include "../MacishTypeUI/Look/InputLook.h"
#include "../MacishTypeUI/Look/Metrics.h"
#include "../MacishTypeUI/Look/Motion.h"
#include "../MacishTypeUI/Look/NavigationLook.h"
#include "ComboBoxDropdown.h"
#include "ConfirmFlyout.h"
#include "MenuFlyout.h"
#include "SpinFlyout.h"

#pragma comment(lib, "comctl32")

namespace MacishType::Windows {

namespace {

// oleacc.h only declares these; the values are the header's DEFINE_GUIDs.
constexpr GUID c_AccPropServices = {
    0xb5f8350b,
    0x0548,
    0x48b1,
    {0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7}};
constexpr GUID c_AccNameProperty = {
    0x608d3df8,
    0x8128,
    0x4aa7,
    {0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91}};
constexpr GUID c_AccStateProperty = {
    0xa8d4d5b0,
    0x0a21,
    0x42d0,
    {0xa5, 0xc0, 0x51, 0x4e, 0x98, 0x4f, 0x45, 0x7b}};

float Pixel() { return 1.0f / TheApp().window->Scale(); }

Look::ControlVisual VisualOf(const Widget &widget) {
    return {widget.Hovered(), widget.Pressed(), widget.IsEnabled()};
}

float Center(const D2D1_RECT_F &rect) { return (rect.top + rect.bottom) / 2; }

} // namespace

namespace {

// The WinUI NavigationView's indicator move, as measured: for the first
// third the indicator stretches from the old item toward the new one,
// anchored at its old end and easing in; for the rest it shrinks into the
// new item, anchored at its new end and easing out, while the old item's
// copy fades. Each item clips its own copy, so the stretch shows as a short
// grow in the old item and the shrink as a short one in the new.
constexpr float c_IndicatorHalf = 8;

struct IndicatorMove {
    std::wstring from;
    std::wstring to;
    float fromCenter = 0;
    float toCenter = 0;
    float elapsed = 0;
    bool active = false;
};

IndicatorMove &TheIndicatorMove() {
    static IndicatorMove move;
    return move;
}

// The indicator's extent for the item of pageId, in the pane's coordinates;
// none when that item shows none.
std::optional<Look::IndicatorSpan> IndicatorSpan(const std::wstring &pageId,
                                                 float middle) {
    const IndicatorMove &move = TheIndicatorMove();
    if (!move.active) {
        if (pageId != TheApp().pageId) {
            return std::nullopt;
        }
        return Look::IndicatorSpan{middle - c_IndicatorHalf,
                                   middle + c_IndicatorHalf, 1};
    }
    bool outgoing = pageId == move.from;
    if (!outgoing && pageId != move.to) {
        return std::nullopt;
    }
    float progress =
        std::min(move.elapsed / Look::c_IndicatorMilliseconds, 1.0f);
    float distance = move.toCenter - move.fromCenter;
    bool down = distance > 0;
    if (progress < 1.0f / 3) {
        float stretch =
            std::abs(distance) * Look::IndicatorStretch(progress * 3);
        return Look::IndicatorSpan{
            move.fromCenter - c_IndicatorHalf - (down ? 0 : stretch),
            move.fromCenter + c_IndicatorHalf + (down ? stretch : 0), 1};
    }
    float settle = Look::IndicatorSettle((progress - 1.0f / 3) * 1.5f);
    float travel = std::abs(distance) * settle;
    Look::IndicatorSpan span{0, 0, outgoing ? 1 - settle : 1};
    if (down) {
        span.top = move.fromCenter - c_IndicatorHalf + travel;
        span.bottom = move.toCenter + c_IndicatorHalf;
    } else {
        span.top = move.toCenter - c_IndicatorHalf;
        span.bottom = move.fromCenter + c_IndicatorHalf - travel;
    }
    return span;
}

LRESULT CALLBACK RichEditSubclass(HWND edit, UINT message, WPARAM wParam,
                                  LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    auto *box = reinterpret_cast<TextBox *>(data);
    if (message == WM_PAINT) {
        LRESULT result = DefSubclassProc(edit, message, wParam, lParam);
        if (!box->Placeholder().empty() && GetWindowTextLengthW(edit) == 0) {
            RECT format;
            SendMessageW(edit, EM_GETRECT, 0,
                         reinterpret_cast<LPARAM>(&format));
            HDC dc = GetDC(edit);
            HGDIOBJ previous =
                SelectObject(dc, Look::EditFont(GetDpiForWindow(edit)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, Look::EditPlaceholder(box->IsEnabled()));
            DrawTextW(dc, box->Placeholder().c_str(), -1, &format,
                      DT_SINGLELINE | DT_NOPREFIX | DT_LEFT | DT_TOP);
            SelectObject(dc, previous);
            ReleaseDC(edit, dc);
        }
        return result;
    }
    if (!box->IsEnabled()) {
        switch (message) {
        case WM_SETFOCUS:
            SetFocus(GetParent(edit));
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_CONTEXTMENU:
            return 0;
        }
    }
    // A rich edit has no menu of its own.
    if (message == WM_CONTEXTMENU) {
        box->ShowContextMenu(lParam);
        return 0;
    }
    // Selecting through the end would include the final paragraph mark, which
    // the selection highlight draws as an extra cell.
    if (message == WM_KEYDOWN && wParam == 'A' && GetKeyState(VK_CONTROL) < 0 &&
        GetKeyState(VK_MENU) >= 0) {
        SendMessageW(edit, EM_SETSEL, 0, GetWindowTextLengthW(edit));
        return 0;
    }
    if (message == WM_GETOBJECT) {
        LRESULT result = 0;
        if (TextBoxGetObject(box, wParam, lParam, result)) {
            return result;
        }
    }
    // A focused number box takes the wheel.
    if (message == WM_MOUSEWHEEL && GetFocus() == edit && box->IsNumber()) {
        box->Wheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, RichEditSubclass, 1);
    }
    return DefSubclassProc(edit, message, wParam, lParam);
}

} // namespace

// ---------------------------------------------------------------- pane

NavItem::NavItem(std::wstring page, wchar_t glyph, std::wstring badge,
                 std::wstring label, bool dimmed, bool failed)
    : pageId(std::move(page)), _glyph(glyph), _badge(std::move(badge)),
      _dimmed(dimmed), _failed(failed) {
    _text = std::move(label);
    name = _text;
}

bool NavItem::IsSelected() const { return TheApp().pageId == pageId; }

float NavItem::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left + 16, top + 2, left + width - 4, top + 38);
    return 40;
}

void NavItem::Draw(Canvas &canvas) {
    Look::NavItemVisual visual;
    visual.glyph = _glyph;
    visual.badge = _badge;
    visual.text = _text;
    visual.hovered = Hovered();
    visual.pressed = Pressed();
    visual.selected = IsSelected();
    visual.dimmed = _dimmed;
    visual.failed = _failed;
    visual.indicator = IndicatorSpan(pageId, Center(bounds));
    Look::DrawNavItem(canvas, bounds, visual);
}

void NavItem::Activate() { ShowPage(pageId); }

const Widget *NavItem::TabGroup() const {
    auto *pane = dynamic_cast<const Pane *>(parent);
    return pane != nullptr && pane->footer != this ? pane : nullptr;
}

bool NavItem::OnKey(UINT key) {
    return FocusNeighbor(FindAll<NavItem>(TheApp().Pane()), this, key);
}

void MoveIndicator(const std::wstring &fromPage, const std::wstring &toPage) {
    IndicatorMove &move = TheIndicatorMove();
    move.active = false;
    if (fromPage == toPage || TheApp().Pane() == nullptr) {
        return;
    }
    auto itemOf = [](const std::wstring &pageId) {
        return FindFirst<NavItem>(TheApp().Pane(), [&](NavItem *item) {
            return item->pageId == pageId;
        });
    };
    NavItem *from = itemOf(fromPage);
    NavItem *to = itemOf(toPage);
    if (from == nullptr || to == nullptr) {
        return;
    }
    move.from = fromPage;
    move.to = toPage;
    move.fromCenter = Center(from->bounds);
    move.toCenter = Center(to->bounds);
    move.elapsed = 0;
    move.active = true;
}

bool StepIndicator(float milliseconds) {
    IndicatorMove &move = TheIndicatorMove();
    if (!move.active) {
        return false;
    }
    move.elapsed += milliseconds;
    move.active = move.elapsed < Look::c_IndicatorMilliseconds;
    return true;
}

float NavHeader::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 109.5f);
    return 109.5f;
}

void NavHeader::Draw(Canvas &canvas) {
    canvas.Bitmap(AppIcon(), D2D1::RectF(bounds.left + 16, bounds.top + 24,
                                         bounds.left + 76, bounds.top + 84));
    float textTop = bounds.top + 35.5f;
    canvas.Text(
        L"MacishType", Look::Font().bodyStrong.Get(),
        D2D1::RectF(bounds.left + 90, textTop, bounds.right, textTop + 20),
        Look::Colors().textPrimary);
    canvas.Text(
        L"版本 0.3.0", Look::Font().caption.Get(),
        D2D1::RectF(bounds.left + 90, textTop + 20, bounds.right, textTop + 36),
        Look::Colors().textSecondary);
}

float Separator::Layout(float left, float top, float width) {
    bounds =
        D2D1::RectF(left + 16, top + 3, left + width - 4, top + 3 + Pixel());
    return 7;
}

void Separator::Draw(Canvas &canvas) { Look::DrawSeparator(canvas, bounds); }

float Pane::Layout(float left, float top, float width) {
    float y = top;
    for (auto &child : children) {
        if (child.get() != footer) {
            y += child->Layout(left, y, width);
        }
    }
    Window *window = OwnerWindow();
    float bottom = window != nullptr ? window->ClientHeight() : top;
    if (footer) {
        footer->Layout(left, bottom - 44, width);
    }
    bounds = D2D1::RectF(left, top, left + width, bottom);
    return bounds.bottom - top;
}

// ---------------------------------------------------------------- page
// structure

float PageRoot::Layout(float left, float top, float width) {
    return StackChildren(*this, left, top, width, 4);
}

// The page's first header takes no margin above.
float SectionHeader::Layout(float left, float top, float width) {
    float margin =
        parent && parent->children.front().get() == this ? 0.0f : 24.0f;
    bounds =
        D2D1::RectF(left + 1, top + margin, left + width, top + margin + 20);
    return margin + 24;
}

void SectionHeader::Draw(Canvas &canvas) {
    canvas.Text(_text, Look::Font().bodyStrong.Get(), bounds,
                Look::Colors().textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

float SectionFooter::Layout(float left, float top, float width) {
    _layout = WrappedLayout(UIDevices().dwrite.Get(), _text,
                            Look::Font().caption.Get(), width - 2);
    float height = LayoutHeight(_layout.Get());
    bounds = D2D1::RectF(left + 1, top + 4, left + width - 1, top + 4 + height);
    return 4 + height;
}

void SectionFooter::Draw(Canvas &canvas) {
    canvas.Layout(_layout.Get(), D2D1::Point2F(bounds.left, bounds.top),
                  Look::Colors().textSecondary);
}

Card::Card(wchar_t icon, std::wstring header, std::wstring description,
           std::unique_ptr<Widget> control)
    : _icon(icon), _header(std::move(header)),
      _description(std::move(description)) {
    name = _header;
    if (control) {
        if (control->name.empty()) {
            control->name = _header;
        }
        _control = Add(std::move(control));
    }
}

float Card::Layout(float left, float top, float width) {
    float controlWidth = _control ? _control->DesiredWidth() : 0;
    float textLeft =
        left + Look::c_CardPadding + (_icon ? Look::c_CardIconSpace : 0.0f);
    float textRight = left + width - Look::c_CardPadding -
                      (_control ? controlWidth + Look::c_CardPadding : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, textWidth);
    float textHeight = _text.Height();
    float height = std::max(68.0f, textHeight + 32);
    _textTop = top + (height - textHeight) / 2;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    if (_control) {
        float controlHeight = _control->DesiredHeight();
        _control->Layout(left + width - 16 - controlWidth,
                         top + (height - controlHeight) / 2, controlWidth);
    }
    return height;
}

void Card::Draw(Canvas &canvas) {
    Look::DrawCard(canvas, bounds, _icon, _text, _textTop, IsEnabled());
    DrawChildren(canvas);
}

InfoBar::InfoBar(std::wstring title, std::wstring message,
                 std::unique_ptr<Widget> action)
    : _title(std::move(title)), _message(std::move(message)) {
    name = _title + L"：" + _message;
    _action = Add(std::move(action));
}

float InfoBar::Layout(float left, float top, float width) {
    float textLeft = left + 16 + 16 + 12;
    float textWidth = std::max(left + width - 16 - textLeft, 40.0f);
    std::wstring text = _title + L"  " + _message;
    _layout = MakeLayout(UIDevices().dwrite.Get(), text,
                         Look::Font().body.Get(), textWidth);
    _layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    _layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           {0, static_cast<UINT32>(_title.size())});
    float textHeight = LayoutHeight(_layout.Get());
    _action->Layout(textLeft, top + 14 + textHeight + 8,
                    _action->DesiredWidth());
    float height = 14 + textHeight + 8 + 32 + 14;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height + 8;
}

void InfoBar::Draw(Canvas &canvas) {
    Look::DrawInfoBar(canvas, bounds, _layout.Get());
    DrawChildren(canvas);
}

// ---------------------------------------------------------------- toggle
// switch

ToggleSwitch::ToggleSwitch(bool on, std::function<void(bool)> onChange)
    : _on(on), _knob(on ? 1.0f : 0.0f), _onChange(std::move(onChange)) {}

float ToggleSwitch::DesiredWidth() {
    return Look::ToggleSwitchWidth(L"開啟", L"關閉");
}

void ToggleSwitch::Draw(Canvas &canvas) {
    Look::DrawToggleSwitch(canvas, bounds, _on ? L"開啟" : L"關閉", _on, _knob,
                           VisualOf(*this));
}

void ToggleSwitch::Toggle() {
    ToggleState before = GetToggleState();
    _on = !_on;
    StartAnimation();
    Invalidate();
    if (_onChange) {
        _onChange(_on);
    }
    RaiseToggleChanged(this, before, GetToggleState());
}

bool ToggleSwitch::Animate(float milliseconds) {
    return Approach(_knob, _on ? 1.0f : 0.0f,
                    milliseconds / Look::c_ToggleMilliseconds);
}

// ---------------------------------------------------------------- combo box

ComboBox::ComboBox(std::vector<std::wstring> options, int index,
                   std::function<void(int)> onChange)
    : _options(std::move(options)), _index(index),
      _onChange(std::move(onChange)) {}

float ComboBox::DesiredWidth() {
    float widest = 0;
    for (const auto &option : _options) {
        widest =
            std::max(widest, MeasureTextWidth(UIDevices().dwrite.Get(),
                                              Look::Font().body.Get(), option));
    }
    return Look::ComboBoxWidth(widest);
}

void ComboBox::Draw(Canvas &canvas) {
    Look::DrawComboBox(canvas, bounds, Value(), VisualOf(*this));
}

void ComboBox::Activate() { SetExpanded(true); }

void ComboBox::Choose(int index) {
    index = std::clamp(index, 0, static_cast<int>(_options.size()) - 1);
    if (index == _index) {
        return;
    }
    _index = index;
    Invalidate();
    if (_onChange) {
        _onChange(index);
    }
}

bool ComboBox::OnKey(UINT key) {
    bool alt = GetKeyState(VK_MENU) < 0;
    if ((key == VK_DOWN && alt) || key == VK_F4) {
        Activate();
        return true;
    }
    if (key == VK_UP || key == VK_DOWN) {
        Choose(_index + (key == VK_DOWN ? 1 : -1));
        return true;
    }
    return false;
}

ExpandCollapseState ComboBox::GetExpandState() const {
    const ComboBoxDropdown &dropdown = ComboBoxDropdown::Shared();
    return dropdown.IsOpen() && dropdown.Anchor() == this
               ? ExpandCollapseState_Expanded
               : ExpandCollapseState_Collapsed;
}

void ComboBox::SetExpanded(bool expanded) {
    if (!expanded) {
        ComboBoxDropdown::Shared().Close();
        return;
    }
    std::vector<PopupItem> items;
    for (const auto &option : _options) {
        items.push_back({option});
    }
    ComboBoxDropdown::Shared().Open(this, std::move(items), _index,
                                    [this](int chosen) { Choose(chosen); });
}

// ---------------------------------------------------------------- buttons

Button::Button(std::wstring text, bool accent, std::function<void()> onClick)
    : _accent(accent), _onClick(std::move(onClick)) {
    _text = std::move(text);
    name = _text;
}

float Button::DesiredWidth() { return Look::ButtonWidth(_text); }

void Button::Draw(Canvas &canvas) {
    Look::DrawButton(canvas, bounds, _text, _accent, VisualOf(*this));
}

void Button::Activate() {
    if (_onClick) {
        _onClick();
    }
}

GlyphButton::GlyphButton(wchar_t glyph, std::wstring accessibleName,
                         std::function<void()> onClick, std::wstring tooltip)
    : _glyph(glyph), _onClick(std::move(onClick)),
      _tooltip(std::move(tooltip)) {
    name = std::move(accessibleName);
}

void GlyphButton::Draw(Canvas &canvas) {
    Look::DrawGlyphButton(canvas, bounds, _glyph, VisualOf(*this));
}

void PaneToggle::OnPress(D2D1_POINT_2F) {
    _held = true;
    _moving = true;
    _clock = 0;
    StartAnimation();
}

void PaneToggle::OnRelease(bool inside) {
    _held = false;
    _moving = true;
    _clock = 0;
    _from = _squeeze;
    StartAnimation();
    GlyphButton::OnRelease(inside);
}

bool PaneToggle::Animate(float milliseconds) {
    if (!_moving) {
        return false;
    }
    _clock += milliseconds;
    float t = 0;
    if (_held) {
        t = std::min(1.0f, _clock / Look::c_SqueezeMilliseconds);
        _squeeze = 1 - (1 - Look::c_SqueezedWidth) * Look::Squeeze(t);
    } else {
        t = std::min(1.0f, _clock / Look::c_SpringMilliseconds);
        _squeeze = _from + (1 - _from) * Look::Spring(t);
    }
    _moving = t < 1;
    return _moving;
}

void PaneToggle::Draw(Canvas &canvas) {
    Window *window = OwnerWindow();
    Look::DrawPaneToggle(canvas, bounds, Glyph(), VisualOf(*this),
                         window == nullptr || window->Active(), _squeeze);
}

bool PaneToggle::KeepsHoverAfterRelease() const {
    auto *navigation = dynamic_cast<const NavigationView *>(parent);
    return navigation == nullptr || !navigation->PaneOpen();
}

void GlyphButton::Activate() {
    if (_onClick) {
        _onClick();
    }
}

CheckBox::CheckBox(std::wstring label, bool checked) : _checked(checked) {
    _text = std::move(label);
    name = _text;
}

float CheckBox::DesiredWidth() { return Look::CheckBoxWidth(_text); }

void CheckBox::Draw(Canvas &canvas) {
    Look::DrawCheckBox(canvas, bounds, _text, _checked, VisualOf(*this));
}

void CheckBox::Toggle() {
    ToggleState before = GetToggleState();
    _checked = !_checked;
    Invalidate();
    RaiseToggleChanged(this, before, GetToggleState());
}

float Label::DesiredWidth() {
    return MeasureTextWidth(UIDevices().dwrite.Get(), Look::Font().body.Get(),
                            _text);
}

void Label::Draw(Canvas &canvas) {
    canvas.Text(_text, Look::Font().body.Get(), bounds,
                Look::Colors().textSecondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

Link::Link(std::wstring text, std::wstring url) : _url(std::move(url)) {
    _text = std::move(text);
    name = _text;
}

float Link::DesiredWidth() { return Look::LinkWidth(_text); }

void Link::Draw(Canvas &canvas) {
    Look::DrawLink(canvas, bounds, _text, VisualOf(*this));
}

void Link::Activate() {
    ShellExecuteW(nullptr, L"open", _url.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

// ---------------------------------------------------------------- text box

TextBox::TextBox(std::wstring text, std::wstring placeholder, float width,
                 bool number, double minimum, double maximum, double step)
    : _placeholder(std::move(placeholder)), _width(width), _number(number),
      _minimum(minimum), _maximum(maximum), _step(step) {
    // A whole step shows whole numbers; a fractional one as many decimals as
    // it has itself.
    wchar_t digits[32];
    swprintf_s(digits, L"%.6f", _step);
    std::wstring fraction = wcschr(digits, L'.') + 1;
    fraction.erase(fraction.find_last_not_of(L'0') + 1);
    _decimals = static_cast<int>(fraction.size());
    // The library registers the rich edit class.
    [[maybe_unused]] static HMODULE richEdit = LoadLibraryW(L"msftedit.dll");
    _edit = CreateWindowExW(WS_EX_LAYERED, MSFTEDIT_CLASS, text.c_str(),
                            WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10,
                            TheApp().window->Hwnd(), nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(_edit, 0, 255, LWA_ALPHA);
    SendMessageW(_edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(0, 0));
    SendMessageW(_edit, EM_SETEDITSTYLE, SES_USECTF, SES_USECTF);
    SendMessageW(_edit, EM_SETEDITSTYLEEX, SES_EX_NOACETATESELECTION,
                 SES_EX_NOACETATESELECTION);
    SendMessageW(_edit, EM_SETEVENTMASK, 0, ENM_CHANGE);
    SetWindowSubclass(_edit, RichEditSubclass, 1,
                      reinterpret_cast<DWORD_PTR>(this));
    if (_number) {
        _value = std::clamp(Parse(text).value_or(_minimum), _minimum, _maximum);
        SetWindowTextW(_edit, Format(_value).c_str());
    }
    ApplyFont();
    _empty = GetWindowTextLengthW(_edit) == 0;
}

std::wstring TextBox::Format(double value) const {
    wchar_t text[64];
    swprintf_s(text, L"%.*f", _decimals, value);
    return text;
}

std::optional<double> TextBox::Parse(const std::wstring &text) {
    wchar_t *end = nullptr;
    double value = std::wcstod(text.c_str(), &end);
    while (end && *end == L' ') {
        end++;
    }
    if (text.empty() || end == text.c_str() || *end != L'\0' ||
        !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

TextBox::~TextBox() {
    RemoveWindowSubclass(_edit, RichEditSubclass, 1);
    SpinFlyout::Shared().CloseFor(this);
    DestroyWindow(_edit);
}

void TextBox::ApplyFont() {
    HFONT font = Look::EditFont(GetDpiForWindow(_edit));
    SendMessageW(_edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    HDC dc = GetDC(_edit);
    HGDIOBJ previous = SelectObject(dc, font);
    TEXTMETRICW metrics;
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, previous);
    ReleaseDC(_edit, dc);
    _editHeight = metrics.tmHeight + 2;
    ApplyColors();
}

void TextBox::ApplyColors() {
    Look::EditColors colors = Look::EditLook(Focused(), IsEnabled());
    SendMessageW(_edit, EM_SETBKGNDCOLOR, 0, colors.background);
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = colors.text;
    SendMessageW(_edit, EM_SETCHARFORMAT, SCF_DEFAULT,
                 reinterpret_cast<LPARAM>(&format));
    SendMessageW(_edit, EM_SETCHARFORMAT, SCF_ALL,
                 reinterpret_cast<LPARAM>(&format));
    InvalidateRect(_edit, nullptr, TRUE);
}

float TextBox::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 32);
    static ComPtr<IAccPropServices> services;
    if (services == nullptr) {
        CoCreateInstance(c_AccPropServices, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&services));
    }
    if (services && !name.empty()) {
        services->SetHwndPropStr(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                 CHILDID_SELF, c_AccNameProperty, name.c_str());
    }
    // A disabled edit window would paint the system's gray, so a disabled box
    // keeps it enabled but read-only, and the subclass turns input away.
    bool active = IsEnabled();
    if (active != _appliedEnabled) {
        _appliedEnabled = active;
        SendMessageW(_edit, EM_SETREADONLY, !active, 0);
        if (services) {
            VARIANT state{};
            state.vt = VT_I4;
            state.lVal = active ? 0 : STATE_SYSTEM_UNAVAILABLE;
            services->SetHwndProp(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                  CHILDID_SELF, c_AccStateProperty, state);
        }
        if (!active && GetFocus() == _edit) {
            SetFocus(GetParent(_edit));
        }
        ApplyColors();
    }
    PlaceWindow();
    return 32;
}

void TextBox::PlaceWindow() {
    Window *window = OwnerWindow();
    if (window == nullptr) {
        return;
    }
    float scale = window->Scale();
    D2D1_RECT_F rect = window->ToWindow(this, bounds);
    // The text stops 6 short of the buttons drawn at the right end.
    float textRight = DeleteVisible() ? IndicatorWidth() + 46
                      : _number       ? IndicatorWidth() + 6
                                      : 8;
    int left = static_cast<int>(std::lround((rect.left + 11) * scale));
    int right = static_cast<int>(std::lround((rect.right - textRight) * scale));
    int top = static_cast<int>(
        std::lround(rect.top * scale + (32 * scale - _editHeight) / 2));
    // A plain container child would paint opaque over the composition
    // content, so the edit clips itself to what its ancestors show, and away
    // from an overlaid pane, with a region.
    D2D1_RECT_F viewport =
        ClipOf(this).value_or(D2D1::RectF(-1e6f, -1e6f, 1e6f, 1e6f));
    RECT placed{left, top, right, top + _editHeight};
    RECT visible{
        std::max(left, static_cast<int>(
                           std::lround(TheApp().OverlayRight() * scale))),
        std::max(top, static_cast<int>(std::lround(viewport.top * scale))),
        right,
        std::min(top + _editHeight,
                 static_cast<int>(std::lround(viewport.bottom * scale)))};
    if (IsRectEmpty(&visible)) {
        placed = visible = {};
    }
    if (!EqualRect(&placed, &_placed) || !EqualRect(&visible, &_visible)) {
        _placed = placed;
        _visible = visible;
        if (IsRectEmpty(&placed)) {
            ShowWindow(_edit, SW_HIDE);
        } else {
            SetWindowPos(_edit, nullptr, left, top, right - left, _editHeight,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetWindowRgn(_edit,
                         EqualRect(&visible, &placed)
                             ? nullptr
                             : CreateRectRgn(visible.left - left,
                                             visible.top - top, right - left,
                                             visible.bottom - top),
                         TRUE);
        }
    }
    OnWindowMoved();
}

void TextBox::OnWindowMoved() {
    if (_number && GetFocus() == _edit) {
        SpinFlyout::Shared().Follow();
    }
}

void TextBox::Draw(Canvas &canvas) {
    Look::TextBoxVisual visual;
    visual.focused = Focused();
    visual.hovered = Hovered();
    visual.enabled = IsEnabled();
    visual.number = _number;
    visual.clearShown = DeleteVisible();
    visual.clearHovered = _deleteHovered;
    visual.clearPressed = _deletePressed;
    visual.clear = DeleteRect();
    Look::DrawTextBox(canvas, bounds, visual);
}

// The clear button shows while the box has the focus and some text.
bool TextBox::DeleteVisible() const {
    return IsEnabled() && GetFocus() == _edit &&
           GetWindowTextLengthW(_edit) > 0;
}

D2D1_RECT_F TextBox::DeleteRect() const {
    float right = bounds.right - IndicatorWidth();
    return D2D1::RectF(right - 40, bounds.top + 4, right - 4,
                       bounds.bottom - 4);
}

void TextBox::Activate() { SetFocus(_edit); }

bool TextBox::OnDeleteButton(D2D1_POINT_2F point) const {
    return DeleteVisible() && Contains(DeleteRect(), point);
}

void TextBox::OnHover(D2D1_POINT_2F point) {
    bool over = OnDeleteButton(point);
    if (over != _deleteHovered) {
        _deleteHovered = over;
        Invalidate();
    }
}

void TextBox::OnPress(D2D1_POINT_2F point) {
    OnHover(point);
    _deletePressed = _deleteHovered;
}

void TextBox::OnRelease(bool inside) {
    bool clear = _deletePressed && inside && _deleteHovered;
    _deletePressed = false;
    if (clear) {
        SetWindowTextW(_edit, L"");
    }
    if (inside) {
        Activate();
    }
    Invalidate();
}

void TextBox::OnChildCommand(WORD code) {
    switch (code) {
    case EN_SETFOCUS:
        if (Window *window = OwnerWindow()) {
            window->ChildFocused(this);
        }
        ApplyColors();
        FocusChanged(true);
        Invalidate();
        break;
    case EN_KILLFOCUS:
        Commit();
        ApplyColors();
        FocusChanged(false);
        Invalidate();
        break;
    case EN_CHANGE:
        TextChanged();
        break;
    }
}

void TextBox::FocusChanged(bool focused) {
    PlaceWindow();
    Invalidate();
    if (!_number) {
        return;
    }
    SpinFlyout &spin = SpinFlyout::Shared();
    if (focused) {
        spin.Open(this, [this](int delta) { Step(delta); });
        spin.Update(_value < _maximum, _minimum < _value);
    } else {
        spin.CloseFor(this);
    }
}

// The placeholder and the clear button turn on whether the box is empty.
void TextBox::TextChanged() {
    bool empty = GetWindowTextLengthW(_edit) == 0;
    if (empty == _empty) {
        return;
    }
    _empty = empty;
    InvalidateRect(_edit, nullptr, TRUE);
    PlaceWindow();
    Invalidate();
}

bool TextBox::OnChildKey(UINT key) {
    if (!_number) {
        return false;
    }
    switch (key) {
    case VK_UP:
        Step(1);
        return true;
    case VK_DOWN:
        Step(-1);
        return true;
    case VK_PRIOR:
        Step(10);
        return true;
    case VK_NEXT:
        Step(-10);
        return true;
    case VK_RETURN:
        Commit();
        return true;
    }
    return false;
}

// The commands WinUI offers on a text box: cut and copy with a selection,
// paste with text on the clipboard, select all with any text.
void TextBox::ShowContextMenu(LPARAM lParam) {
    CHARRANGE range{};
    SendMessageW(_edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    std::vector<PopupItem> items;
    std::vector<UINT> commands;
    if (range.cpMin != range.cpMax) {
        items.push_back({L"剪下", L'\xE8C6', true, L"Ctrl+X"});
        commands.push_back(WM_CUT);
        items.push_back({L"複製", L'\xE8C8', true, L"Ctrl+C"});
        commands.push_back(WM_COPY);
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        items.push_back({L"貼上", L'\xE77F', true, L"Ctrl+V"});
        commands.push_back(WM_PASTE);
    }
    if (GetWindowTextLengthW(_edit) > 0) {
        items.push_back({L"全選", 0, true, L"Ctrl+A"});
        commands.push_back(EM_SETSEL);
    }
    if (items.empty()) {
        return;
    }
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    // From the keyboard the menu opens under the caret.
    bool keyboard = point.x == -1 && point.y == -1;
    if (keyboard) {
        GetCaretPos(&point);
        RECT client;
        GetClientRect(_edit, &client);
        point.y = client.bottom;
        ClientToScreen(_edit, &point);
    }
    Window *window = OwnerWindow();
    if (window == nullptr) {
        return;
    }
    HWND edit = _edit;
    MenuFlyout::Shared().OpenContext(
        *window, point, keyboard, std::move(items),
        [edit, commands](int chosen) {
            UINT command = commands[static_cast<size_t>(chosen)];
            if (command == EM_SETSEL) {
                SendMessageW(edit, EM_SETSEL, 0, GetWindowTextLengthW(edit));
            } else {
                SendMessageW(edit, command, 0, 0);
            }
        });
}

LPCWSTR TextBox::Cursor(D2D1_POINT_2F point) const {
    return OnDeleteButton(point) ? IDC_ARROW : IDC_IBEAM;
}

bool TextBox::OnWheel(int delta) {
    if (!_number || GetFocus() != _edit) {
        return false;
    }
    Wheel(delta);
    return true;
}

void TextBox::Wheel(int delta) {
    _wheel += delta;
    for (; _wheel >= WHEEL_DELTA; _wheel -= WHEEL_DELTA) {
        Step(1);
    }
    for (; _wheel <= -WHEEL_DELTA; _wheel += WHEEL_DELTA) {
        Step(-1);
    }
}

std::wstring TextBox::Text() const {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(_edit)) + 1,
                      L'\0');
    text.resize(static_cast<size_t>(
        GetWindowTextW(_edit, text.data(), static_cast<int>(text.size()))));
    return text;
}

double TextBox::Number() const { return Parse(Text()).value_or(_value); }

void TextBox::SetText(const std::wstring &text) {
    SetWindowTextW(_edit, text.c_str());
    Commit();
}

void TextBox::Step(int steps) { SetNumber(Number() + steps * _step); }

void TextBox::SetNumber(double value) {
    double before = _value;
    double scale = std::pow(10.0, _decimals);
    _value = std::round(std::clamp(value, _minimum, _maximum) * scale) / scale;
    std::wstring text = Format(_value);
    if (text != Text()) {
        SetWindowTextW(_edit, text.c_str());
    }
    SendMessageW(_edit, EM_SETSEL, text.size(), text.size());
    if (GetFocus() == _edit) {
        SpinFlyout::Shared().Update(_value < _maximum, _minimum < _value);
    }
    if (_value != before) {
        RaiseNumberChanged(this, before, _value);
    }
    Invalidate();
}

// Takes what the box shows when it is a number, clamped; anything else puts
// back the last value.
void TextBox::Commit() {
    if (_number) {
        SetNumber(Number());
    }
}

// ---------------------------------------------------------------- expander

namespace {

class ExpanderContent : public Widget {
public:
    explicit ExpanderContent(Expander *owner) : _owner(owner) {}
    bool ChildrenVisible() const override { return _owner->ItemsVisible(); }

private:
    Expander *_owner;
};

} // namespace

Expander::Expander(wchar_t icon, ID2D1Bitmap *(*bitmap)(), std::wstring header,
                   std::wstring description,
                   std::unique_ptr<Widget> headerControl, bool expanded)
    : _icon(icon), _bitmap(bitmap), _header(std::move(header)),
      _description(std::move(description)), _expanded(expanded),
      _progress(1.0f) {
    name = _header;
    if (headerControl) {
        _headerControl = Add(std::move(headerControl));
    }
    _content = Add(std::make_unique<ExpanderContent>(this));
}

Widget *Expander::AddItem(std::unique_ptr<Widget> item) {
    return _content->Add(std::move(item));
}

float Expander::Layout(float left, float top, float width) {
    float controlWidth = _headerControl ? _headerControl->DesiredWidth() : 0;
    float textLeft = left + 16 + IconSpace();
    float chevronLeft = left + width - 25 - 16;
    float textRight =
        chevronLeft - 8 - (_headerControl ? controlWidth + 16 : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, textWidth);
    _headerHeight = std::max(68.0f, _text.Height() + 32);
    if (_headerControl) {
        float controlHeight = _headerControl->DesiredHeight();
        _headerControl->Layout(chevronLeft - 8 - controlWidth,
                               top + (_headerHeight - controlHeight) / 2,
                               controlWidth);
    }
    float y = top + _headerHeight;
    for (auto &item : _content->children) {
        y += item->Layout(left, y, width);
    }
    _itemsHeight = y - top - _headerHeight;
    _content->bounds = D2D1::RectF(left, top + _headerHeight, left + width, y);
    float height = _headerHeight + (ItemsVisible() ? _itemsHeight : 0.0f);
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

bool Expander::HitSelf(D2D1_POINT_2F point) const {
    return Contains(D2D1::RectF(bounds.left, bounds.top, bounds.right,
                                bounds.top + _headerHeight),
                    point);
}

void Expander::Draw(Canvas &canvas) {
    Look::ExpanderVisual visual;
    visual.hovered = Hovered();
    visual.enabled = IsEnabled();
    visual.bitmap = _bitmap != nullptr ? _bitmap() : nullptr;
    visual.icon = _icon;
    visual.text = &_text;
    visual.textLeft = bounds.left + 16 + IconSpace();
    visual.headerHeight = _headerHeight;
    visual.shown = Look::ExpanderShown(_progress, _expanded);
    Look::DrawExpander(canvas, bounds, visual, [&] {
        if (!ItemsVisible()) {
            return;
        }
        canvas.PushClip(D2D1::RectF(bounds.left, bounds.top + _headerHeight,
                                    bounds.right, bounds.bottom));
        canvas.PushOffset(0, -_itemsHeight * (1.0f - visual.shown));
        _content->Draw(canvas);
        canvas.PopOffset();
        canvas.PopClip();
    });
    if (_headerControl) {
        _headerControl->Draw(canvas);
    }
}

void Expander::SetExpanded(bool expanded) {
    if (expanded == _expanded) {
        return;
    }
    _expanded = expanded;
    _collapsing = !expanded;
    _progress = 0;
    StartAnimation();
    Relayout();
    RaiseStructureChanged(OwnerWindow());
}

bool Expander::Animate(float milliseconds) {
    if (_progress >= 1) {
        return false;
    }
    _progress = std::min(
        1.0f,
        _progress + milliseconds / (_expanded ? Look::c_ExpandMilliseconds
                                              : Look::c_CollapseMilliseconds));
    if (_progress >= 1 && _collapsing) {
        _collapsing = false;
        Relayout();
    }
    Invalidate();
    return _progress < 1;
}

ExpanderItem::ExpanderItem(std::wstring header, std::wstring description,
                           std::unique_ptr<Widget> control, bool leading)
    : _header(std::move(header)), _description(std::move(description)),
      _leading(leading) {
    name = _header;
    if (control && control->name.empty()) {
        control->name = _header;
    }
    _control = control ? Add(std::move(control)) : nullptr;
}

float ExpanderItem::Layout(float left, float top, float width) {
    float height = 52;
    if (_leading) {
        _control->Layout(left + 58, top + (height - 32) / 2,
                         _control->DesiredWidth());
    } else {
        float controlWidth = _control ? _control->DesiredWidth() : 0;
        float textLeft = left + 58;
        float textRight =
            left + width - 44 - (_control ? controlWidth + 16 : 0);
        float textWidth = std::max(textRight - textLeft, 40.0f);
        _text.Layout(_header, _description, textWidth);
        height = std::max(52.0f, _text.Height() + 16);
        if (_control) {
            float controlHeight = _control->DesiredHeight();
            _control->Layout(left + width - 44 - controlWidth,
                             top + (height - controlHeight) / 2, controlWidth);
        }
    }
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void ExpanderItem::Draw(Canvas &canvas) {
    bool first = parent && parent->children.front().get() == this;
    Look::DrawExpanderItem(canvas, bounds, first, _leading ? nullptr : &_text,
                           bounds.left + 58, IsEnabled());
    DrawChildren(canvas);
}

// ---------------------------------------------------------------- engine order

float OrderList::Layout(float left, float top, float width) {
    // WinUI's list leaves room under its last row.
    return StackChildren(*this, left, top, width, 4) + 3;
}

void OrderList::Draw(Canvas &canvas) {
    for (auto &row : children) {
        if (row.get() != draggingRow) {
            row->Draw(canvas);
        }
    }
    if (draggingRow) {
        draggingRow->Draw(canvas);
    }
}

void OrderList::BeginDrag(OrderRow *row, D2D1_POINT_2F point) {
    draggingRow = row;
    _grab = point.y - row->bounds.top;
    Invalidate();
}

void OrderList::Drag(D2D1_POINT_2F point) {
    OrderRow *row = draggingRow;
    if (row == nullptr) {
        return;
    }
    float rowHeight = row->bounds.bottom - row->bounds.top;
    float desiredTop =
        std::clamp(point.y - _grab, bounds.top, bounds.bottom - rowHeight);
    float desiredCenter = desiredTop + rowHeight / 2;
    auto indexOf = [&]() {
        for (size_t i = 0; i < children.size(); i++) {
            if (children[i].get() == row) {
                return i;
            }
        }
        return size_t{0};
    };
    for (bool moved = true; moved;) {
        moved = false;
        size_t index = indexOf();
        if (index > 0) {
            auto *previous = static_cast<OrderRow *>(children[index - 1].get());
            // The drag is clamped to the list, so at the very top the row's
            // center can only reach the first row's center: equality has to
            // count, or the first slot is unreachable.
            if (desiredCenter <= Center(previous->bounds)) {
                float before = previous->bounds.top + previous->offset;
                std::swap(children[index - 1], children[index]);
                Layout(bounds.left, bounds.top, bounds.right - bounds.left);
                previous->offset = before - previous->bounds.top;
                moved = true;
                continue;
            }
        }
        if (index + 1 < children.size()) {
            auto *next = static_cast<OrderRow *>(children[index + 1].get());
            if (desiredCenter >= Center(next->bounds)) {
                float before = next->bounds.top + next->offset;
                std::swap(children[index + 1], children[index]);
                Layout(bounds.left, bounds.top, bounds.right - bounds.left);
                next->offset = before - next->bounds.top;
                moved = true;
            }
        }
    }
    row->offset = desiredTop - row->bounds.top;
    StartAnimation();
    Invalidate();
}

void OrderList::EndDrag() {
    OrderRow *row = draggingRow;
    draggingRow = nullptr;
    if (row == nullptr) {
        return;
    }
    StartAnimation();
    std::vector<std::wstring> order;
    for (auto &child : children) {
        order.push_back(static_cast<OrderRow *>(child.get())->engineId);
    }
    auto &engines = Engines();
    std::stable_sort(engines.begin(), engines.end(),
                     [&](const Engine &a, const Engine &b) {
                         return std::find(order.begin(), order.end(), a.id) <
                                std::find(order.begin(), order.end(), b.id);
                     });
    RebuildPane();
    RaiseStructureChanged(OwnerWindow());
    Invalidate();
}

OrderRow::OrderRow(const Engine &engine)
    : engineId(engine.id), _title(DisplayName(engine)),
      _kind(engine.native ? L"內建" : L"JavaScript 引擎"), _name(engine.name),
      _native(engine.native), _dimmed(!engine.enabled) {
    name = _title;
    Add(std::make_unique<RowMenuButton>(
        L'\xE712', _name + L" 的更多選項", [this] { OpenMenu(); },
        L"更多選項"));
}

void OrderRow::OpenMenu() {
    int index = EngineIndex(engineId);
    int last = static_cast<int>(Engines().size()) - 1;
    std::vector<PopupItem> items = {{L"選項", L'\xE713'},
                                    {L"上移", L'\xE74A', index > 0},
                                    {L"下移", L'\xE74B', index < last},
                                    {L"移除", L'\xE74D', !_native}};
    // Copies, since a choice can rebuild the page and the row with it.
    MenuFlyout::Shared().Open(
        MenuButton(), std::move(items),
        [key = engineId, title = _name, index,
         anchorId = MenuButton()->id](int chosen) {
            switch (chosen) {
            case 0:
                ShowPage(key);
                break;
            case 1:
            case 2: {
                // The focus follows the engine to its new place.
                Window &window = *TheApp().window;
                bool keyboard = window.FocusVisible();
                MoveEngine(key, chosen == 1 ? index - 1 : index + 1);
                window.SetFocusWidget(EngineMenuButton(key), keyboard);
                break;
            }
            case 3:
                if (Widget *button = FindWidget(anchorId)) {
                    ConfirmFlyout::Shared().Open(
                        button, L"要移除「" + title + L"」嗎？",
                        L"引擎儲存的資料會一起移到資源回收筒。", L"是",
                        [key]() { RemoveEngine(key); });
                }
                break;
            }
        });
}

namespace {

// The engine whose row button Tab left last.
std::wstring g_lastTabbedEngine;

} // namespace

const Widget *RowMenuButton::TabGroup() const {
    return parent != nullptr ? parent->parent : nullptr;
}

bool RowMenuButton::PreferredTabStop() const {
    return static_cast<const OrderRow *>(parent)->engineId ==
           g_lastTabbedEngine;
}

void RowMenuButton::OnTabbedAway() {
    g_lastTabbedEngine = static_cast<const OrderRow *>(parent)->engineId;
}

bool RowMenuButton::OnKey(UINT key) {
    std::vector<Widget *> buttons;
    for (auto &row : parent->parent->children) {
        buttons.push_back(static_cast<OrderRow *>(row.get())->MenuButton());
    }
    return FocusNeighbor(buttons, this, key);
}

Widget *EngineMenuButton(const std::wstring &engineId) {
    Widget *page = TheApp().Page();
    OrderRow *row =
        page ? FindFirst<OrderRow>(page,
                                   [&](OrderRow *candidate) {
                                       return candidate->engineId == engineId;
                                   })
             : nullptr;
    return row ? row->MenuButton() : nullptr;
}

float OrderRow::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 68);
    MenuButton()->Layout(left + width - 16 - 40, top + 18, 40);
    return 68;
}

void OrderRow::Draw(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    Look::ReorderItemVisual visual{offset, _hint, List()->draggingRow == this};
    Look::DrawReorderItem(canvas, bounds, visual, [&] {
        float middle = Center(bounds);
        canvas.Text(_title, Look::Font().body.Get(),
                    D2D1::RectF(bounds.left + 58, middle - 18,
                                bounds.right - 64, middle + 2),
                    _dimmed ? colors.textDisabled : colors.textPrimary);
        canvas.Text(_kind, Look::Font().caption.Get(),
                    D2D1::RectF(bounds.left + 58, middle + 2, bounds.right - 64,
                                middle + 18),
                    colors.textSecondary);
        DrawChildren(canvas);
    });
}

void OrderRow::OnPress(D2D1_POINT_2F point) {
    _pressPoint = point;
    _dragStarted = false;
}

void OrderRow::OnDrag(D2D1_POINT_2F point) {
    if (!_dragStarted) {
        if (std::fabs(point.y - _pressPoint.y) < 4) {
            return;
        }
        _dragStarted = true;
        List()->BeginDrag(this, _pressPoint);
    }
    List()->Drag(point);
}

void OrderRow::OnRelease(bool) {
    if (_dragStarted) {
        _dragStarted = false;
        List()->EndDrag();
    }
}

bool OrderRow::Animate(float milliseconds) {
    OrderRow *dragged = List()->draggingRow;
    bool hinting = Approach(_hint, dragged && dragged != this ? 1.0f : 0.0f,
                            milliseconds / Look::c_ReorderHintMilliseconds);
    if (dragged == this) {
        return hinting;
    }
    return Approach(offset, 0, milliseconds * 0.6f) || hinting;
}

void DrawFocusWithin(Canvas &canvas, const Widget *scope) {
    Window *window = scope->OwnerWindow();
    if (Widget *focused =
            window != nullptr ? window->FocusRingTarget(scope) : nullptr) {
        Look::DrawFocusRing(canvas, focused->FocusBounds(),
                            focused->FocusRadius());
    }
}

} // namespace MacishType::Windows
