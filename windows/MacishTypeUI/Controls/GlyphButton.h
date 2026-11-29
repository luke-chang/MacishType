#pragma once

#include <functional>
#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class GlyphButton : public Widget {
public:
    GlyphButton(wchar_t glyph, std::wstring accessibleName,
                std::function<void()> onClick, std::wstring tooltip = {});
    float DesiredWidth() override { return 40; }
    std::wstring TooltipText() const override { return _tooltip; }
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

protected:
    wchar_t Glyph() const { return _glyph; }

private:
    wchar_t _glyph;
    std::function<void()> _onClick;
    std::wstring _tooltip;
};

} // namespace MacishType::Windows
