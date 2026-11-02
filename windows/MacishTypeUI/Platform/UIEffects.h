#pragma once

#include <windows.h>

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace MacishType::Windows {

// The signals a surface's material and shadows follow, watched for one
// window: the compositor's capabilities for it, the user's transparency
// setting and the system colors. A change posts `message` to the window from
// whatever thread the callback arrives on; the window does the work.
class EffectsWatch {
public:
    ~EffectsWatch();

    // Subscribes for `window`; harmless to repeat, and repeating retries
    // whatever could not be read the first time.
    void Watch(HWND window, UINT message);
    void Release();

    // Whether the effects are live: the stock draws its backdrop blur, and
    // the shadows that go with it, only when three signals agree -- the
    // compositor's capabilities (absent ones count as fast), the user's
    // transparency setting (AreEffectsFast stays true with it off) and high
    // contrast being off.
    bool Live() const;
    // Whether a window composed now gets a working host backdrop: the
    // effects are live and DWM's blur is back from high contrast. Like
    // HighContrastSettling, it records a switch it reads.
    bool BackdropReady() const;

private:
    winrt::Windows::UI::ViewManagement::UISettings _settings{nullptr};
    winrt::event_token _colorsToken{};
    winrt::event_token _effectsToken{};
    winrt::Windows::UI::Composition::CompositionCapabilities _capabilities{
        nullptr};
    winrt::event_token _capabilitiesToken{};
};

} // namespace MacishType::Windows
