#include "FlyoutMaterial.h"

#include <d2d1effects.h>
#include <windows.graphics.effects.interop.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.h>

#include <cmath>

#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace {

namespace Effects = winrt::Windows::Graphics::Effects;
namespace AbiEffects = ABI::Windows::Graphics::Effects;
namespace WUC = winrt::Windows::UI::Composition;

// Saturation node between the blurred backdrop and the blend: what makes the
// stock acrylic read as bright without washing out. Both the screen and the
// tint pull chroma toward gray, so restoring it takes more than the effect's
// 0..2 range; saturation leaves luminance untouched, which makes a chain of
// nodes exactly multiplicative, so larger factors are split across `depth`
// nodes feeding each other.
struct SaturationEffect
    : winrt::implements<SaturationEffect, Effects::IGraphicsEffect,
                        Effects::IGraphicsEffectSource,
                        AbiEffects::IGraphicsEffectD2D1Interop> {
    // Nodes in one graph need distinct names, so the depth goes in.
    SaturationEffect(float factor, int depth)
        : _name(L"Saturation" + winrt::to_hstring(depth)), _factor(factor),
          _depth(depth) {}

    winrt::hstring Name() const noexcept { return _name; }
    void Name(winrt::hstring const &name) { _name = name; }

    IFACEMETHODIMP GetEffectId(GUID *id) noexcept override {
        *id = CLSID_D2D1Saturation;
        return S_OK;
    }
    IFACEMETHODIMP GetNamedPropertyMapping(
        LPCWSTR, UINT *,
        AbiEffects::GRAPHICS_EFFECT_PROPERTY_MAPPING *) noexcept override {
        return E_INVALIDARG;
    }
    IFACEMETHODIMP GetPropertyCount(UINT *count) noexcept override {
        *count = 1;
        return S_OK;
    }
    IFACEMETHODIMP GetProperty(
        UINT index,
        ABI::Windows::Foundation::IPropertyValue **value) noexcept override {
        if (index != 0) {
            return E_INVALIDARG;
        }
        try {
            auto boxed =
                winrt::Windows::Foundation::PropertyValue::CreateSingle(_factor);
            *value = boxed.as<winrt::Windows::Foundation::IPropertyValue>()
                         .as<ABI::Windows::Foundation::IPropertyValue>()
                         .detach();
            return S_OK;
        } catch (winrt::hresult_error const &error) {
            return error.code();
        }
    }
    IFACEMETHODIMP GetSource(
        UINT index,
        AbiEffects::IGraphicsEffectSource **source) noexcept override {
        if (index != 0) {
            return E_INVALIDARG;
        }
        try {
            if (_depth > 1) {
                *source = winrt::make<SaturationEffect>(_factor, _depth - 1)
                              .as<AbiEffects::IGraphicsEffectSource>()
                              .detach();
                return S_OK;
            }
            *source = WUC::CompositionEffectSourceParameter(L"Backdrop")
                          .as<AbiEffects::IGraphicsEffectSource>()
                          .detach();
            return S_OK;
        } catch (winrt::hresult_error const &error) {
            return error.code();
        }
    }
    IFACEMETHODIMP GetSourceCount(UINT *count) noexcept override {
        *count = 1;
        return S_OK;
    }

private:
    winrt::hstring _name;
    float _factor;
    int _depth;
};

// Splits the requested factor across as few nodes as the 0..2 range allows.
winrt::com_ptr<SaturationEffect> MakeSaturation(float saturation) {
    int depth = 1;
    while (std::pow(2.0f, static_cast<float>(depth)) < saturation) {
        ++depth;
    }
    float factor = std::pow(saturation, 1.0f / static_cast<float>(depth));
    return winrt::make_self<SaturationEffect>(factor, depth);
}

// The blend at the top of the graph: the tone's brightness with the
// saturated backdrop's hue and chroma. The tone's alpha leaves that much of
// the backdrop's own brightness in place.
struct ToneEffect
    : winrt::implements<ToneEffect, Effects::IGraphicsEffect,
                        Effects::IGraphicsEffectSource,
                        AbiEffects::IGraphicsEffectD2D1Interop> {
    explicit ToneEffect(float saturation) : _saturation(saturation) {}

    winrt::hstring Name() const noexcept { return _name; }
    void Name(winrt::hstring const &name) { _name = name; }

    IFACEMETHODIMP GetEffectId(GUID *id) noexcept override {
        *id = CLSID_D2D1Blend;
        return S_OK;
    }
    IFACEMETHODIMP GetNamedPropertyMapping(
        LPCWSTR, UINT *,
        AbiEffects::GRAPHICS_EFFECT_PROPERTY_MAPPING *) noexcept override {
        return E_INVALIDARG;
    }
    IFACEMETHODIMP GetPropertyCount(UINT *count) noexcept override {
        *count = 1;
        return S_OK;
    }
    IFACEMETHODIMP GetProperty(
        UINT index,
        ABI::Windows::Foundation::IPropertyValue **value) noexcept override {
        if (index != 0) {
            return E_INVALIDARG;
        }
        try {
            auto boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(
                D2D1_BLEND_MODE_LUMINOSITY);
            *value = boxed.as<winrt::Windows::Foundation::IPropertyValue>()
                         .as<ABI::Windows::Foundation::IPropertyValue>()
                         .detach();
            return S_OK;
        } catch (winrt::hresult_error const &error) {
            return error.code();
        }
    }
    // Measured, not read off the docs: with the tone on input 1 the
    // luminosity mode kept the backdrop's brightness and the tone's (absent)
    // hue, the opposite of the stock material. The tone goes on input 0 and
    // the backdrop on input 1, and the result takes the tone's brightness
    // with the backdrop's hue and chroma.
    IFACEMETHODIMP GetSource(
        UINT index,
        AbiEffects::IGraphicsEffectSource **source) noexcept override {
        if (index > 1) {
            return E_INVALIDARG;
        }
        try {
            if (index == 0) {
                *source = WUC::CompositionEffectSourceParameter(L"Tint")
                              .as<AbiEffects::IGraphicsEffectSource>()
                              .detach();
                return S_OK;
            }
            *source = MakeSaturation(_saturation)
                          .as<AbiEffects::IGraphicsEffectSource>()
                          .detach();
            return S_OK;
        } catch (winrt::hresult_error const &error) {
            return error.code();
        }
    }
    IFACEMETHODIMP GetSourceCount(UINT *count) noexcept override {
        *count = 2;
        return S_OK;
    }

private:
    winrt::hstring _name{L"Tone"};
    float _saturation;
};

} // namespace

bool FlyoutEffectsFast(const WUC::CompositionCapabilities &capabilities) {
    try {
        winrt::Windows::UI::ViewManagement::UISettings settings;
        if (!settings.AdvancedEffectsEnabled()) {
            return false;
        }
        return capabilities == nullptr || capabilities.AreEffectsFast();
    } catch (winrt::hresult_error const &) {
        return true;
    }
}

WUC::CompositionBrush MakeFlyoutMaterial(const WUC::Compositor &compositor,
                                         const FlyoutTheme &theme) {
    auto effect = winrt::make_self<ToneEffect>(theme.saturation);
    auto factory = compositor.CreateEffectFactory(*effect);
    auto brush = factory.CreateBrush();
    brush.SetSourceParameter(L"Backdrop", compositor.CreateHostBackdropBrush());
    // The tone is gray, so it carries brightness only; its alpha is how much
    // of the backdrop's own brightness the blend leaves in place.
    auto level = static_cast<uint8_t>(theme.toneLevel * 255.0f + 0.5f);
    auto alpha = static_cast<uint8_t>(theme.toneAlpha * 255.0f + 0.5f);
    brush.SetSourceParameter(
        L"Tint", compositor.CreateColorBrush(
                     winrt::Windows::UI::Color{alpha, level, level, level}));
    return brush;
}

} // namespace MacishType::Windows
