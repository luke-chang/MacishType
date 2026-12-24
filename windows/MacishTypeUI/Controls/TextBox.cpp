#include "TextBox.h"

#include <commctrl.h>
#include <oleacc.h>
#include <richedit.h>
#include <windowsx.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "../../Common/Log.h"
#include "../Look/InputLook.h"
#include "../UIStrings.h"
#include "MenuFlyout.h"
#include "SpinFlyout.h"
#include "TextBoxProvider.h"

#pragma comment(lib, "comctl32")

namespace MacishType::Windows {

namespace {

// The most decimals a number box shows, and room for any double in fixed
// notation with that many.
constexpr int c_MaxDecimals = 15;
constexpr size_t c_FixedDigits = 330;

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
    if (message == WM_KEYDOWN && wParam == 'A' && GetKeyState(VK_CONTROL) < 0 &&
        GetKeyState(VK_MENU) >= 0) {
        box->SelectAll();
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

TextBox::TextBox(std::wstring text, std::wstring placeholder, float width,
                 bool number, double minimum, double maximum, double step)
    : _placeholder(std::move(placeholder)), _width(width), _number(number),
      _minimum(minimum), _maximum(std::max(minimum, maximum)),
      _step(std::isfinite(step) && step > 0 ? step : 1) {
    // A whole step shows whole numbers; a fractional one as many decimals as
    // it has itself.
    char digits[c_FixedDigits];
    char *end = std::to_chars(std::begin(digits), std::end(digits), _step,
                              std::chars_format::fixed)
                    .ptr;
    char *point = std::find(digits, end, '.');
    _decimals = point == end ? 0
                             : std::min(static_cast<int>(end - point - 1),
                                        c_MaxDecimals);
    if (_number) {
        _value = Parse(text).value_or(std::clamp(0.0, _minimum, _maximum));
        text = Format(_value);
    }
    _committedText = text;
    _pendingText = std::move(text);
}

bool TextBox::MakeEdit() {
    Window *window = OwnerWindow();
    if (window == nullptr || _editFailed) {
        return false;
    }
    // The library registers the rich edit class.
    [[maybe_unused]] static HMODULE richEdit = LoadLibraryW(L"msftedit.dll");
    _edit =
        CreateWindowExW(WS_EX_LAYERED, MSFTEDIT_CLASS, L"",
                        WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, window->Hwnd(),
                        nullptr, GetModuleHandleW(nullptr), nullptr);
    if (_edit == nullptr) {
        _editFailed = true;
        MACISHTYPE_ERROR() << "text box edit unavailable error="
                           << GetLastError();
        return false;
    }
    // Keeps the formatting of pasted text out. Only an empty edit takes it.
    SendMessageW(_edit, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
    SetWindowTextW(_edit, _pendingText.c_str());
    _empty = _pendingText.empty();
    _pendingText.clear();
    // What the edit kept of the text, which a single line can cut short.
    _committedText = Text();
    _reportedText = _committedText;
    SetLayeredWindowAttributes(_edit, 0, 255, LWA_ALPHA);
    SendMessageW(_edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(0, 0));
    SendMessageW(_edit, EM_SETEDITSTYLE, SES_USECTF, SES_USECTF);
    SendMessageW(_edit, EM_SETEDITSTYLEEX, SES_EX_NOACETATESELECTION,
                 SES_EX_NOACETATESELECTION);
    SendMessageW(_edit, EM_SETEVENTMASK, 0, ENM_CHANGE);
    SetWindowSubclass(_edit, RichEditSubclass, 1,
                      reinterpret_cast<DWORD_PTR>(this));
    CoCreateInstance(c_AccPropServices, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&_accessibility));
    if (_accessibility && !name.empty()) {
        _accessibility->SetHwndPropStr(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                       CHILDID_SELF, c_AccNameProperty,
                                       name.c_str());
    }
    ApplyFont();
    return true;
}

TextBox::~TextBox() {
    if (_edit == nullptr) {
        return;
    }
    if (_accessibility) {
        MSAAPROPID properties[] = {c_AccNameProperty, c_AccStateProperty};
        _accessibility->ClearHwndProps(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                       CHILDID_SELF, properties,
                                       ARRAYSIZE(properties));
    }
    RemoveWindowSubclass(_edit, RichEditSubclass, 1);
    SpinFlyout::Shared().CloseFor(this);
    DestroyWindow(_edit);
}

std::wstring TextBox::Format(double value) const {
    char text[c_FixedDigits];
    char *end = std::to_chars(std::begin(text), std::end(text), value,
                              std::chars_format::fixed, _decimals)
                    .ptr;
    return std::wstring(text, end);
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

void TextBox::ApplyFont() {
    if (_edit == nullptr) {
        return;
    }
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
    if (_edit == nullptr) {
        return;
    }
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

void TextBox::OnPlaced() {
    // A box no one sees yet needs no edit yet.
    const bool made = _edit == nullptr;
    if (made && (!IsShown(this) || !MakeEdit())) {
        return;
    }
    // A disabled edit window would paint the system's gray, so a disabled box
    // keeps it enabled but read-only, and the subclass turns input away.
    bool active = IsEnabled();
    if (active != _appliedEnabled) {
        _appliedEnabled = active;
        SendMessageW(_edit, EM_SETREADONLY, !active, 0);
        if (_accessibility) {
            VARIANT state{};
            state.vt = VT_I4;
            state.lVal = active ? 0 : STATE_SYSTEM_UNAVAILABLE;
            _accessibility->SetHwndProp(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                        CHILDID_SELF, c_AccStateProperty,
                                        state);
        }
        ApplyColors();
    }
    PlaceWindow();
    if (made) {
        // At its size: a smaller edit scrolls to the caret and stays there.
        Select(_pendingSelection);
        // The box took the focus before it had the edit. A hidden edit would
        // scroll the page back to it.
        if (Focused() && GetFocus() == GetParent(_edit) &&
            !IsRectEmpty(&_visible)) {
            SetFocus(_edit);
        }
    }
    if (_number) {
        SpinFlyout::Shared().FollowFor(this);
    }
}

void TextBox::PlaceWindow() {
    Window *window = OwnerWindow();
    if (window == nullptr) {
        return;
    }
    float scale = window->Scale();
    D2D1_RECT_F rect = window->ToWindow(this, bounds);
    // The text stops 6 short of the buttons drawn at the right end.
    float textRight = DeleteVisible() ? bounds.right - DeleteRect().left + 6
                      : _number       ? IndicatorWidth() + 6
                      : search        ? IndicatorWidth() + 10
                                      : 8;
    int left = static_cast<int>(std::lround((rect.left + 11) * scale));
    int right = static_cast<int>(std::lround((rect.right - textRight) * scale));
    const int contentTop = window->ContentTop();
    int top = contentTop +
              static_cast<int>(std::lround(
                  rect.top * scale + (32 * scale - _editHeight) / 2));
    // A plain container child would paint opaque over the composition
    // content, so the edit clips itself to what its ancestors show with a
    // region.
    D2D1_RECT_F viewport =
        ClipOf(this).value_or(D2D1::RectF(-1e6f, -1e6f, 1e6f, 1e6f));
    RECT placed{left, top, right, top + _editHeight};
    RECT visible{
        std::max(left, static_cast<int>(std::lround(viewport.left * scale))),
        std::max(top, contentTop + static_cast<int>(
                                       std::lround(viewport.top * scale))),
        right,
        std::min(top + _editHeight,
                 contentTop + static_cast<int>(
                                  std::lround(viewport.bottom * scale)))};
    // A box its parent does not show keeps its edit hidden too.
    if (IsRectEmpty(&visible) || !IsShown(this)) {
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
}

void TextBox::Draw(Canvas &canvas) {
    Look::TextBoxVisual visual;
    visual.focused = Focused();
    visual.hovered = Hovered();
    visual.enabled = IsEnabled();
    visual.number = _number;
    visual.search = search;
    visual.clearShown = DeleteVisible();
    visual.clearHovered = _deleteHovered;
    visual.clearPressed = _deletePressed;
    visual.clear = DeleteRect();
    Look::DrawTextBox(canvas, bounds, visual);
}

// The clear button shows while the box has the focus and some text.
bool TextBox::DeleteVisible() const {
    return IsEnabled() && _edit != nullptr && GetFocus() == _edit &&
           GetWindowTextLengthW(_edit) > 0;
}

D2D1_RECT_F TextBox::DeleteRect() const {
    float right = bounds.right - IndicatorWidth() - 4;
    // AutoSuggestBox's is narrower than TextBox's.
    return D2D1::RectF(right - (search ? 32.0f : 36.0f), bounds.top + 4, right,
                       bounds.bottom - 4);
}

void TextBox::Activate() {
    if (_edit != nullptr) {
        SetFocus(_edit);
    }
}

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

void TextBox::TextChanged() {
    // The placeholder and the clear button turn on whether the box is empty.
    bool empty = GetWindowTextLengthW(_edit) == 0;
    if (empty != _empty) {
        _empty = empty;
        InvalidateRect(_edit, nullptr, TRUE);
        Invalidate();
    }
    if (!onChange) {
        return;
    }
    // The edit also notifies of a change of its colors.
    std::wstring text = Text();
    if (text != _reportedText) {
        _reportedText = std::move(text);
        onChange(_reportedText);
    }
}

bool TextBox::OnChildKey(UINT key) {
    if (!_number) {
        if (key == VK_RETURN) {
            Commit();
            return true;
        }
        if (search && (key == VK_PRIOR || key == VK_NEXT)) {
            for (Widget *widget = parent; widget != nullptr;
                 widget = widget->parent) {
                if (widget->OnDescendantKey(key)) {
                    return true;
                }
            }
        }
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
    const auto [start, end] = Selection();
    std::vector<PopupItem> items;
    std::vector<UINT> commands;
    if (start != end) {
        items.push_back({LoadResourceString(IDS_UI_CUT), L'\xE8C6', true,
                         LoadResourceString(IDS_UI_CUT_KEYS)});
        commands.push_back(WM_CUT);
        items.push_back({LoadResourceString(IDS_UI_COPY), L'\xE8C8', true,
                         LoadResourceString(IDS_UI_COPY_KEYS)});
        commands.push_back(WM_COPY);
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        items.push_back({LoadResourceString(IDS_UI_PASTE), L'\xE77F', true,
                         LoadResourceString(IDS_UI_PASTE_KEYS)});
        commands.push_back(WM_PASTE);
    }
    if (GetWindowTextLengthW(_edit) > 0) {
        items.push_back({LoadResourceString(IDS_UI_SELECT_ALL), 0, true,
                         LoadResourceString(IDS_UI_SELECT_ALL_KEYS)});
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
    if (!_number || _edit == nullptr || GetFocus() != _edit) {
        return false;
    }
    Wheel(delta);
    return true;
}

void TextBox::Wheel(int delta) {
    _wheel += delta;
    int steps = _wheel / WHEEL_DELTA;
    _wheel %= WHEEL_DELTA;
    if (steps != 0) {
        Step(steps);
    }
}

std::wstring TextBox::Text() const {
    if (_edit == nullptr) {
        return _pendingText;
    }
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(_edit)) + 1,
                      L'\0');
    text.resize(static_cast<size_t>(
        GetWindowTextW(_edit, text.data(), static_cast<int>(text.size()))));
    return text;
}

double TextBox::Number() const { return Parse(Text()).value_or(_value); }

void TextBox::SetText(const std::wstring &text) {
    SetEditText(text);
    Commit();
}

void TextBox::SelectAll() {
    if (_edit != nullptr) {
        // Selecting through the end would include the final paragraph mark,
        // which the selection highlight draws as an extra cell.
        SendMessageW(_edit, EM_SETSEL, 0, GetWindowTextLengthW(_edit));
    }
}

std::pair<LONG, LONG> TextBox::Selection() const {
    if (_edit == nullptr) {
        return _pendingSelection;
    }
    CHARRANGE range{};
    SendMessageW(_edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    return {range.cpMin, range.cpMax};
}

void TextBox::Select(std::pair<LONG, LONG> selection) {
    if (_edit == nullptr) {
        _pendingSelection = selection;
        return;
    }
    CHARRANGE range{selection.first, selection.second};
    SendMessageW(_edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
}

void TextBox::SetEditText(const std::wstring &text) {
    if (_edit == nullptr) {
        _pendingText = text;
    } else {
        SetWindowTextW(_edit, text.c_str());
    }
}

void TextBox::Step(int steps) {
    SetNumber(Number() + steps * _step);
    ReportCommit();
}

void TextBox::SetNumber(double value) {
    double before = _value;
    double scale = std::pow(10.0, _decimals);
    double clamped = std::clamp(value, _minimum, _maximum);
    // Too large to scale is already whole.
    double scaled = clamped * scale;
    _value = std::isfinite(scaled) ? std::round(scaled) / scale : clamped;
    std::wstring text = Format(_value);
    if (text != Text()) {
        SetEditText(text);
    }
    if (_edit != nullptr) {
        SendMessageW(_edit, EM_SETSEL, text.size(), text.size());
        if (GetFocus() == _edit) {
            SpinFlyout::Shared().Update(_value < _maximum, _minimum < _value);
        }
        if (_value != before) {
            RaiseNumberChanged(this, before, _value);
        }
    }
    Invalidate();
}

// Takes what the box shows when it is a number, clamped; anything else puts
// back the last value.
void TextBox::Commit() {
    if (_number) {
        SetNumber(Number());
    }
    ReportCommit();
}

void TextBox::ReportCommit() {
    std::wstring text = Text();
    if (text == _committedText) {
        return;
    }
    _committedText = std::move(text);
    if (onCommit) {
        onCommit();
    }
}

} // namespace MacishType::Windows
