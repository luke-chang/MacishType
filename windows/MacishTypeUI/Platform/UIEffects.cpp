#include "UIEffects.h"

#include <winrt/Windows.Foundation.h>

#include <windows.ui.composition.interop.h>

#include "SystemTheme.h"

#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace WUC = winrt::Windows::UI::Composition;

EffectsWatch::~EffectsWatch() { Release(); }

void EffectsWatch::Watch(HWND window, UINT message) {
    auto notify = [window, message](auto &&, auto &&) {
        PostMessageW(window, message, 0, 0);
    };
    if (_settings == nullptr) {
        try {
            _settings = winrt::Windows::UI::ViewManagement::UISettings();
            _colorsToken = _settings.ColorValuesChanged(notify);
            _effectsToken = _settings.AdvancedEffectsEnabledChanged(notify);
        } catch (winrt::hresult_error const &) {
            _settings = nullptr;
        }
    }
    if (_capabilities == nullptr) {
        try {
            namespace Abi = ABI::Windows::UI::Composition;
            auto factory =
                winrt::get_activation_factory<WUC::CompositionCapabilities>();
            auto interop =
                factory
                    .as<Abi::Desktop::ICompositionCapabilitiesInteropFactory>();
            winrt::com_ptr<Abi::ICompositionCapabilities> abi;
            if (SUCCEEDED(interop->GetForWindow(window, abi.put()))) {
                _capabilities = abi.as<WUC::CompositionCapabilities>();
                _capabilitiesToken = _capabilities.Changed(notify);
            }
        } catch (winrt::hresult_error const &) {
            _capabilities = nullptr;
        }
    }
}

void EffectsWatch::Release() {
    _bornReady = false;
    try {
        if (_settings != nullptr) {
            _settings.ColorValuesChanged(_colorsToken);
            _settings.AdvancedEffectsEnabledChanged(_effectsToken);
            _settings = nullptr;
        }
        if (_capabilities != nullptr) {
            _capabilities.Changed(_capabilitiesToken);
            _capabilities = nullptr;
        }
    } catch (winrt::hresult_error const &) {
    }
}

bool EffectsWatch::Live() const {
    if (HighContrastOn()) {
        return false;
    }
    try {
        if (_settings != nullptr && !_settings.AdvancedEffectsEnabled()) {
            return false;
        }
        return _capabilities == nullptr || _capabilities.AreEffectsFast();
    } catch (winrt::hresult_error const &) {
        return true;
    }
}

// The settle goes first so it reads the flag while high contrast is on.
bool EffectsWatch::BackdropReady() const {
    return !HighContrastSettling() && Live();
}

} // namespace MacishType::Windows
