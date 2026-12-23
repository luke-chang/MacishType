#include "InputModeButton.h"

#include <ctffunc.h>
#include <olectl.h>
#include <strsafe.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <utility>

#include "../Common/TextServiceSettings.h"
#include "Guids.h"
#include "InputModeStrings.h"
#include "SystemHotkeys.h"
#include "TextService.h"

extern LONG g_moduleRefCount; // DllMain.cpp

namespace MacishType::Windows {

bool TaskbarUsesLightTheme() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\"
                     L"Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr,
                     &light, &size) != ERROR_SUCCESS) {
        return true;
    }
    return light != 0;
}

namespace {

// Never localized, unlike everything else the button spells out.
constexpr wchar_t c_ProductName[] = L"MacishType";

HRESULT CopyToBstr(BSTR *out, const std::wstring &text) {
    if (out == nullptr) {
        return E_INVALIDARG;
    }
    *out = SysAllocString(text.c_str());
    return *out != nullptr ? S_OK : E_OUTOFMEMORY;
}

// The combined ink box of a short string, in baseline coordinates
// (positive y above the baseline).
struct InkExtent {
    int left = 0;
    int aboveBaseline = 0;
    int width = 0;
    int height = 0;
};

bool MeasureInk(HDC dc, const std::wstring &glyphs, InkExtent *extent) {
    const MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    int penX = 0;
    int left = INT_MAX;
    int right = INT_MIN;
    int top = INT_MIN;
    int bottom = INT_MAX;
    for (wchar_t glyph : glyphs) {
        GLYPHMETRICS metrics = {};
        if (GetGlyphOutlineW(dc, glyph, GGO_METRICS, &metrics, 0, nullptr,
                             &identity) == GDI_ERROR) {
            return false;
        }
        int glyphLeft = penX + metrics.gmptGlyphOrigin.x;
        int glyphTop = static_cast<int>(metrics.gmptGlyphOrigin.y);
        left = std::min(left, glyphLeft);
        right = std::max(right,
                         glyphLeft + static_cast<int>(metrics.gmBlackBoxX));
        top = std::max(top, glyphTop);
        bottom = std::min(bottom,
                          glyphTop - static_cast<int>(metrics.gmBlackBoxY));
        penX += metrics.gmCellIncX;
    }
    if (right <= left || top <= bottom) {
        return false;
    }
    extent->left = left;
    extent->aboveBaseline = top;
    extent->width = right - left;
    extent->height = top - bottom;
    return true;
}

// The badge's typographic voice follows the script: an ideograph fills
// its em, a pair of letters is set to a fraction of the icon.
struct GlyphStyle {
    const wchar_t *face;
    int weight;
    // The ink height as a fraction of the icon; 0 keeps the em at the
    // icon size.
    double inkScale;
};

GlyphStyle StyleFor(const std::wstring &glyphs) {
    bool cjk = !glyphs.empty() && glyphs.front() >= 0x2E80;
    return cjk ? GlyphStyle{L"Microsoft JhengHei UI", FW_LIGHT, 0.0}
               : GlyphStyle{L"Segoe UI Semilight", FW_NORMAL, 0.78};
}

// The full-width mark: a solid dot in the bottom-right corner, with a gap
// knocked out of the glyphs around it, which an ideograph's ink reaches.
struct CornerDot {
    explicit CornerDot(int size)
        : radius((size * 5 / 16) / 2.0), gap(std::max(1, size / 16)),
          center(size - radius) {}

    // How much of pixel (x, y) a disc of `extent` around the dot's center
    // covers, its edge antialiased over a pixel.
    double Covers(int x, int y, double extent) const {
        double dx = x + 0.5 - center;
        double dy = y + 0.5 - center;
        return std::clamp(extent + 0.5 - std::sqrt(dx * dx + dy * dy), 0.0,
                          1.0);
    }

    double radius;
    double gap;
    double center;
};

// Draws a short string through GDI's hinted grayscale rasterizer and
// converts coverage to alpha: GDI text never writes an alpha channel,
// so the glyphs go down in the displayed polarity (GDI's grayscale
// blending is gamma-biased toward its background — coverage lifted from
// a black-on-white pass reads soft once recolored white on a dark
// taskbar) and their luminance becomes the ink's opacity (straight
// alpha, matching what icon resources carry). With `dot`, the corner dot
// goes on in the same ink.
HICON RenderGlyphIcon(const std::wstring &glyphs, int size, COLORREF ink,
                      bool dot) {
    GlyphStyle style = StyleFor(glyphs);
    bool lightInk =
        GetRValue(ink) + GetGValue(ink) + GetBValue(ink) >= 3 * 128;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC memory = CreateCompatibleDC(nullptr);
    if (memory == nullptr) {
        return nullptr;
    }
    HBITMAP color =
        CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (color == nullptr || bits == nullptr) {
        DeleteDC(memory);
        return nullptr;
    }
    HGDIOBJ previousBitmap = SelectObject(memory, color);
    RECT bounds = {0, 0, size, size};
    FillRect(memory, &bounds,
             static_cast<HBRUSH>(
                 GetStockObject(lightInk ? BLACK_BRUSH : WHITE_BRUSH)));
    LOGFONTW logFont = {};
    logFont.lfHeight = -size;
    logFont.lfWeight = style.weight;
    logFont.lfCharSet = DEFAULT_CHARSET;
    logFont.lfQuality = ANTIALIASED_QUALITY;
    StringCchCopyW(logFont.lfFaceName, ARRAYSIZE(logFont.lfFaceName),
                   style.face);
    HFONT font = CreateFontIndirectW(&logFont);
    HGDIOBJ previousFont = SelectObject(memory, font);
    InkExtent extent;
    bool measured = MeasureInk(memory, glyphs, &extent);
    if (measured) {
        // Both fits cap the width — a wide label shrinks instead of
        // clipping; only the ink fit reserves the aesthetic margin.
        double scale = style.inkScale > 0
                           ? size * style.inkScale / extent.height
                           : 1.0;
        double maxWidth = style.inkScale > 0
                              ? size - 2.0 * std::max(size / 16, 1)
                              : size;
        if (extent.width * scale > maxWidth) {
            scale = maxWidth / extent.width;
        }
        if (scale != 1.0) {
            logFont.lfHeight = -static_cast<int>(size * scale + 0.5);
            SelectObject(memory, previousFont);
            DeleteObject(font);
            font = CreateFontIndirectW(&logFont);
            previousFont = SelectObject(memory, font);
            measured = MeasureInk(memory, glyphs, &extent);
        }
    }
    if (measured) {
        SetBkMode(memory, TRANSPARENT);
        SetTextColor(memory,
                     lightInk ? RGB(255, 255, 255) : RGB(0, 0, 0));
        SetTextAlign(memory, TA_LEFT | TA_BASELINE);
        int penX = (size - extent.width) / 2 - extent.left;
        int penY = (size - extent.height) / 2 + extent.aboveBaseline;
        ExtTextOutW(memory, penX, penY, 0, nullptr, glyphs.c_str(),
                    static_cast<UINT>(glyphs.size()), nullptr);
        GdiFlush();
        // Diagonal strokes land as rows of half-covered pixel pairs
        // (hinting only snaps rectilinear stems to the grid), which
        // reads thin; a gamma lift pulls those mid coverages toward
        // opaque without touching solid stems.
        constexpr double c_CoverageGamma = 1.5;
        BYTE lifted[256];
        for (int level = 0; level < 256; ++level) {
            lifted[level] = static_cast<BYTE>(
                std::pow(level / 255.0, 1.0 / c_CoverageGamma) * 255.0 +
                0.5);
        }
        auto *pixels = static_cast<DWORD *>(bits);
        DWORD inkChannels = (static_cast<DWORD>(GetRValue(ink)) << 16) |
                            (static_cast<DWORD>(GetGValue(ink)) << 8) |
                            GetBValue(ink);
        CornerDot corner(size);
        for (int index = 0; index < size * size; ++index) {
            DWORD luma = pixels[index] & 0xFF;
            DWORD coverage = lifted[lightInk ? luma : 255 - luma];
            if (dot) {
                int x = index % size;
                int y = index / size;
                double kept =
                    coverage *
                    (1.0 - corner.Covers(x, y, corner.radius + corner.gap));
                coverage = static_cast<DWORD>(
                    std::max(kept,
                             255.0 * corner.Covers(x, y, corner.radius)) +
                    0.5);
            }
            pixels[index] = (coverage << 24) | inkChannels;
        }
    }
    SelectObject(memory, previousFont);
    DeleteObject(font);
    SelectObject(memory, previousBitmap);
    DeleteDC(memory);
    if (!measured) {
        DeleteObject(color);
        return nullptr;
    }
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO iconInfo = {};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = color;
    iconInfo.hbmMask = mask;
    HICON icon = CreateIconIndirect(&iconInfo);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

// Sized to the tray's own DPI: GetSystemMetrics answers with the host
// process's startup DPI, which goes stale the moment the user rescales
// the display under a live app.
int BadgeSize() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tray != nullptr) {
        if (UINT dpi = GetDpiForWindow(tray); dpi != 0) {
            return MulDiv(16, dpi, 96);
        }
    }
    return GetSystemMetrics(SM_CXSMICON);
}

} // namespace

InputModeButton::InputModeButton(TextService *owner, bool alphanumeric,
                                 bool keyboardOff, bool lightTheme,
                                 bool fullwidth, std::wstring label,
                                 std::wstring name)
    : _owner(owner), _alphanumeric(alphanumeric), _keyboardOff(keyboardOff),
      _lightTheme(lightTheme), _fullwidth(fullwidth), _label(std::move(label)),
      _name(std::move(name)) {
    InterlockedIncrement(&g_moduleRefCount);
}

InputModeButton::~InputModeButton() {
    if (_sink != nullptr) {
        _sink->Release();
    }
    InterlockedDecrement(&g_moduleRefCount);
}

// IUnknown -------------------------------------------------------------------

STDMETHODIMP InputModeButton::QueryInterface(REFIID riid, void **object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfLangBarItem) ||
        IsEqualIID(riid, IID_ITfLangBarItemButton)) {
        *object = static_cast<ITfLangBarItemButton *>(this);
    } else if (IsEqualIID(riid, IID_ITfSource)) {
        *object = static_cast<ITfSource *>(this);
    } else {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) InputModeButton::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) InputModeButton::Release() {
    LONG count = InterlockedDecrement(&_refCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

// ITfLangBarItem -------------------------------------------------------------

STDMETHODIMP InputModeButton::GetInfo(TF_LANGBARITEMINFO *info) {
    if (info == nullptr) {
        return E_INVALIDARG;
    }
    *info = {};
    info->clsidService = c_TipClsid;
    info->guidItem = GUID_LBI_INPUTMODE;
    // Not BTN_MENU: the Windows 11 tray takes that style and then never
    // calls InitMenu, so the menu is ours to open from the click.
    info->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    info->ulSort = 0;
    StringCchCopyW(info->szDescription, ARRAYSIZE(info->szDescription),
                   LoadModeString(IDS_BUTTON_DESCRIPTION).c_str());
    return S_OK;
}

STDMETHODIMP InputModeButton::GetStatus(DWORD *status) {
    if (status == nullptr) {
        return E_INVALIDARG;
    }
    *status = 0;
    return S_OK;
}

STDMETHODIMP InputModeButton::Show(BOOL) { return S_OK; }

STDMETHODIMP InputModeButton::GetTooltipString(BSTR *tooltip) {
    return CopyToBstr(tooltip, TooltipText());
}

// ITfLangBarItemButton -------------------------------------------------------

STDMETHODIMP InputModeButton::OnClick(TfLBIClick click, POINT point,
                                      const RECT *area) {
    if (_owner == nullptr) {
        return S_OK;
    }
    // The left click opens the switcher, as it does on the stock input
    // indicator; the right one opens the input method's menu.
    if (click == TF_LBI_CLK_LEFT) {
        _owner->ShowSwitcher(point);
    } else if (click == TF_LBI_CLK_RIGHT) {
        _owner->ShowContextMenu(point, area);
    }
    return S_OK;
}

// The tray never calls these, whatever the style says.
STDMETHODIMP InputModeButton::InitMenu(ITfMenu *) { return E_NOTIMPL; }

STDMETHODIMP InputModeButton::OnMenuSelect(UINT) { return E_NOTIMPL; }

STDMETHODIMP InputModeButton::GetIcon(HICON *icon) {
    if (icon == nullptr) {
        return E_INVALIDARG;
    }
    if (_label.empty()) {
        // An engine with nothing to badge yet: no lastUsedEngineState to
        // read (none stored, or the key closed to this process) and no
        // activate reply so far.
        return E_FAIL;
    }
    // A fresh handle every call: the caller frees it, per the GetIcon
    // contract.
    COLORREF ink =
        _lightTheme ? RGB(0x1A, 0x1A, 0x1A) : RGB(0xFF, 0xFF, 0xFF);
    *icon = RenderGlyphIcon(_label, BadgeSize(), ink, _fullwidth);
    return *icon != nullptr ? S_OK : E_FAIL;
}

STDMETHODIMP InputModeButton::GetText(BSTR *text) {
    return CopyToBstr(text, ModeText());
}

// ITfSource ------------------------------------------------------------------

STDMETHODIMP InputModeButton::AdviseSink(REFIID riid, IUnknown *unknown,
                                         DWORD *cookie) {
    if (unknown == nullptr || cookie == nullptr) {
        return E_INVALIDARG;
    }
    if (!IsEqualIID(riid, IID_ITfLangBarItemSink)) {
        return CONNECT_E_CANNOTCONNECT;
    }
    if (_sink != nullptr) {
        return CONNECT_E_ADVISELIMIT;
    }
    if (FAILED(unknown->QueryInterface(
            IID_ITfLangBarItemSink, reinterpret_cast<void **>(&_sink)))) {
        return E_NOINTERFACE;
    }
    *cookie = 1;
    return S_OK;
}

STDMETHODIMP InputModeButton::UnadviseSink(DWORD cookie) {
    if (cookie != 1 || _sink == nullptr) {
        return CONNECT_E_NOCONNECTION;
    }
    _sink->Release();
    _sink = nullptr;
    return S_OK;
}

// State ----------------------------------------------------------------------

std::wstring InputModeButton::ModeText() const {
    return _alphanumeric ? LoadModeString(IDS_MODE_ALPHANUMERIC) : _name;
}

namespace {

// The last tooltip line for each alphanumeric mode key.
constexpr std::pair<AlphanumericModeKey, unsigned int> c_ToggleLines[] = {
    {AlphanumericModeKey::None, IDS_TOOLTIP_TOGGLE_MODE},
    {AlphanumericModeKey::Shift, IDS_TOOLTIP_TOGGLE_MODE_SHIFT},
    {AlphanumericModeKey::LeftShift, IDS_TOOLTIP_TOGGLE_MODE_LEFT_SHIFT},
    {AlphanumericModeKey::RightShift, IDS_TOOLTIP_TOGGLE_MODE_RIGHT_SHIFT},
    {AlphanumericModeKey::CapsLock, IDS_TOOLTIP_TOGGLE_MODE_CAPS_LOCK},
};

} // namespace

// Four lines in the shape the system's own input indicator uses. The name
// line is left out until a reply has named the engine, and the Ctrl+Shift
// line unless that chord switches engines (CtrlShiftCyclesEngines). The last
// line names the alphanumeric mode key too. Where the keyboard is off no
// key switches anything, and the two key lines go.
std::wstring InputModeButton::TooltipText() const {
    std::wstring tooltip = c_ProductName;
    if (std::wstring mode = ModeText(); !mode.empty()) {
        tooltip += L"\r\n";
        tooltip += mode;
    }
    if (_keyboardOff) {
        return tooltip;
    }
    tooltip += L"\r\n\r\n";
    if (CtrlShiftCyclesEngines()) {
        tooltip += LoadModeString(IDS_TOOLTIP_CYCLE_ENGINE);
        tooltip += L"\r\n";
    }
    AlphanumericModeKey key = ReadTextServiceSettings().alphanumericModeKey;
    unsigned int toggleLine = IDS_TOOLTIP_TOGGLE_MODE;
    for (const auto &[choice, line] : c_ToggleLines) {
        if (choice == key) {
            toggleLine = line;
            break;
        }
    }
    tooltip += LoadModeString(toggleLine);
    return tooltip;
}

void InputModeButton::UpdateState(bool alphanumeric, bool keyboardOff,
                                  bool lightTheme, bool fullwidth,
                                  const std::wstring &label,
                                  const std::wstring &name) {
    bool shown = alphanumeric != _alphanumeric || lightTheme != _lightTheme ||
                 fullwidth != _fullwidth || label != _label || name != _name;
    if (!shown && keyboardOff == _keyboardOff) {
        return;
    }
    _alphanumeric = alphanumeric;
    _keyboardOff = keyboardOff;
    _lightTheme = lightTheme;
    _fullwidth = fullwidth;
    _label = label;
    _name = name;
    if (_sink != nullptr) {
        // BTNALL covers icon, text and tooltip; ICON|TEXT alone would
        // leave the tooltip stale. The keyboard alone changes only the
        // tooltip, and the icon is not worth redrawing for it.
        _sink->OnUpdate(shown ? TF_LBI_BTNALL | TF_LBI_STATUS : TF_LBI_TOOLTIP);
    }
}

void InputModeButton::Refresh(DWORD parts) {
    if (_sink != nullptr) {
        _sink->OnUpdate(parts);
    }
}

void InputModeButton::Detach() { _owner = nullptr; }

} // namespace MacishType::Windows
