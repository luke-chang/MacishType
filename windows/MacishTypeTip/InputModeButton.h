#pragma once

#include <ctfutb.h>
#include <msctf.h>
#include <windows.h>

#include <string>

namespace MacishType::Windows {

class TextService;

// The GUID_LBI_INPUTMODE langbar button: the taskbar's input indicator
// draws it beside the language abbreviation, where the stock IMEs show
// their mode letter. It carries its own copy of the displayed state
// because the tray proxy can keep querying the item after RemoveItem;
// only a click reaches back into the service, and Detach cuts that path.
class InputModeButton : public ITfLangBarItemButton, public ITfSource {
public:
    InputModeButton(TextService *owner, bool alphanumeric, bool keyboardOff,
                    bool lightTheme, bool fullwidth, std::wstring label,
                    std::wstring name);

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void **object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfLangBarItem
    STDMETHODIMP GetInfo(TF_LANGBARITEMINFO *info) override;
    STDMETHODIMP GetStatus(DWORD *status) override;
    STDMETHODIMP Show(BOOL show) override;
    STDMETHODIMP GetTooltipString(BSTR *tooltip) override;

    // ITfLangBarItemButton
    STDMETHODIMP OnClick(TfLBIClick click, POINT point,
                         const RECT *area) override;
    STDMETHODIMP InitMenu(ITfMenu *menu) override;
    STDMETHODIMP OnMenuSelect(UINT id) override;
    STDMETHODIMP GetIcon(HICON *icon) override;
    STDMETHODIMP GetText(BSTR *text) override;

    // ITfSource -- the langbar advises its update sink through the item.
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown *unknown,
                            DWORD *cookie) override;
    STDMETHODIMP UnadviseSink(DWORD cookie) override;

    // Adopts the displayed state and pings the langbar when it changed.
    void UpdateState(bool alphanumeric, bool keyboardOff, bool lightTheme,
                     bool fullwidth, const std::wstring &label,
                     const std::wstring &name);
    // Has the langbar re-pull the given parts (TF_LBI_*), for when what they
    // show changed under an unchanged state: the display metrics, a setting.
    void Refresh(DWORD parts);
    void Detach();

private:
    ~InputModeButton();

    // The name of what the button stands for: the engine's, or ABC.
    std::wstring ModeText() const;
    std::wstring TooltipText() const;

    LONG _refCount = 1;
    TextService *_owner = nullptr;
    ITfLangBarItemSink *_sink = nullptr;
    bool _alphanumeric = false;
    // No document has the focus, or the application turned the keyboard
    // off in it: no key switches anything.
    bool _keyboardOff = false;
    bool _lightTheme = true;
    // Full-width characters are on: the icon carries a dot.
    bool _fullwidth = false;
    // The badge text the icon draws: one CJK glyph or up to two Latin
    // letters (the engines contract's label vocabulary).
    std::wstring _label;
    // The engine's spelled-out name; empty until a backend reply names it.
    std::wstring _name;
};

// The taskbar follows SystemUsesLightTheme, not the apps value.
bool TaskbarUsesLightTheme();

} // namespace MacishType::Windows
