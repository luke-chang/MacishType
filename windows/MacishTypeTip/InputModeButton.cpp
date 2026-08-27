#include "InputModeButton.h"

#include <ctffunc.h>
#include <olectl.h>
#include <strsafe.h>

#include <algorithm>
#include <climits>
#include <cmath>

#include "Guids.h"
#include "InputModeStrings.h"
#include "TextService.h"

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

// Draws a short string through GDI's hinted grayscale rasterizer and
// converts coverage to alpha: GDI text never writes an alpha channel,
// so the glyphs go down in the displayed polarity (GDI's grayscale
// blending is gamma-biased toward its background — coverage lifted from
// a black-on-white pass reads soft once recolored white on a dark
// taskbar) and their luminance becomes the ink's opacity (straight
// alpha, matching what icon resources carry). inkScale picks the
// measured ink height as a fraction of the icon; 0 keeps the em height
// at the icon size (right for ideographs, whose ink nearly fills the
// em).
HICON RenderGlyphIcon(const std::wstring &glyphs, int size, COLORREF ink,
                      const wchar_t *faceName, int weight,
                      double inkScale) {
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
    logFont.lfWeight = weight;
    logFont.lfCharSet = DEFAULT_CHARSET;
    logFont.lfQuality = ANTIALIASED_QUALITY;
    StringCchCopyW(logFont.lfFaceName, ARRAYSIZE(logFont.lfFaceName),
                   faceName);
    HFONT font = CreateFontIndirectW(&logFont);
    HGDIOBJ previousFont = SelectObject(memory, font);
    InkExtent extent;
    bool measured = MeasureInk(memory, glyphs, &extent);
    if (measured) {
        // Both fits cap the width — a wide label shrinks instead of
        // clipping; only the ink fit reserves the aesthetic margin.
        double scale =
            inkScale > 0 ? size * inkScale / extent.height : 1.0;
        double maxWidth =
            inkScale > 0 ? size - 2.0 * std::max(size / 16, 1) : size;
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
        for (int index = 0; index < size * size; ++index) {
            DWORD luma = pixels[index] & 0xFF;
            DWORD coverage = lifted[lightInk ? luma : 255 - luma];
            pixels[index] = (coverage << 24) | inkChannels;
        }
    }
    SelectObject(memory, previousFont);
    DeleteObject(font);
    SelectObject(memory, previousBitmap);
    DeleteDC(memory);
    HICON icon = nullptr;
    if (measured) {
        HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
        ICONINFO iconInfo = {};
        iconInfo.fIcon = TRUE;
        iconInfo.hbmColor = color;
        iconInfo.hbmMask = mask;
        icon = CreateIconIndirect(&iconInfo);
        DeleteObject(mask);
    }
    DeleteObject(color);
    return icon;
}

} // namespace

InputModeButton::InputModeButton(TextService *owner, bool alphanumeric,
                                 bool lightTheme, std::wstring label)
    : _owner(owner), _alphanumeric(alphanumeric), _lightTheme(lightTheme),
      _label(std::move(label)) {}

InputModeButton::~InputModeButton() {
    if (_sink != nullptr) {
        _sink->Release();
    }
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
    return GetText(tooltip);
}

// ITfLangBarItemButton -------------------------------------------------------

STDMETHODIMP InputModeButton::OnClick(TfLBIClick click, POINT,
                                      const RECT *) {
    // The left click toggles the mode, matching Ctrl+Space.
    if (click == TF_LBI_CLK_LEFT && _owner != nullptr) {
        _owner->OnModeButtonClicked();
    }
    return S_OK;
}

STDMETHODIMP InputModeButton::InitMenu(ITfMenu *) { return E_NOTIMPL; }

STDMETHODIMP InputModeButton::OnMenuSelect(UINT) { return E_NOTIMPL; }

STDMETHODIMP InputModeButton::GetIcon(HICON *icon) {
    if (icon == nullptr) {
        return E_INVALIDARG;
    }
    if (_label.empty()) {
        // Chinese mode ahead of any backend contact in this process; the
        // first activate reply names the badge.
        return E_FAIL;
    }
    // Sized to the tray's own DPI: GetSystemMetrics answers with the host
    // process's startup DPI, which goes stale the moment the user
    // rescales the display under a live app. A fresh handle every call —
    // the caller frees it per the GetIcon contract, and a shared handle
    // would stay pinned to whatever size it was first loaded at.
    int size = 0;
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tray != nullptr) {
        UINT dpi = GetDpiForWindow(tray);
        if (dpi != 0) {
            size = MulDiv(16, dpi, 96);
        }
    }
    if (size == 0) {
        size = GetSystemMetrics(SM_CXSMICON);
    }
    COLORREF ink =
        _lightTheme ? RGB(0x1A, 0x1A, 0x1A) : RGB(0xFF, 0xFF, 0xFF);
    bool cjk = _label.front() >= 0x2E80;
    *icon = RenderGlyphIcon(
        _label, size, ink,
        cjk ? L"Microsoft JhengHei UI" : L"Segoe UI Semilight",
        cjk ? FW_LIGHT : FW_NORMAL, cjk ? 0.0 : 0.78);
    return *icon != nullptr ? S_OK : E_FAIL;
}

STDMETHODIMP InputModeButton::GetText(BSTR *text) {
    if (text == nullptr) {
        return E_INVALIDARG;
    }
    *text = SysAllocString(ModeText().c_str());
    return *text != nullptr ? S_OK : E_OUTOFMEMORY;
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
    return LoadModeString(_alphanumeric ? IDS_MODE_ALPHANUMERIC
                                        : IDS_MODE_CHINESE);
}

void InputModeButton::UpdateState(bool alphanumeric, bool lightTheme,
                                  const std::wstring &label) {
    if (alphanumeric == _alphanumeric && lightTheme == _lightTheme &&
        label == _label) {
        return;
    }
    _alphanumeric = alphanumeric;
    _lightTheme = lightTheme;
    _label = label;
    if (_sink != nullptr) {
        // BTNALL covers icon, text and tooltip; ICON|TEXT alone would
        // leave the tooltip on the previous mode's string.
        _sink->OnUpdate(TF_LBI_BTNALL | TF_LBI_STATUS);
    }
}

void InputModeButton::Refresh() {
    if (_sink != nullptr) {
        _sink->OnUpdate(TF_LBI_ICON);
    }
}

void InputModeButton::Detach() { _owner = nullptr; }

} // namespace MacishType::Windows
