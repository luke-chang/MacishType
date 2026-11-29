#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class Link : public Widget {
public:
    Link(std::wstring text, std::wstring url);
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    LPCWSTR Cursor(D2D1_POINT_2F) const override { return IDC_HAND; }
    CONTROLTYPEID ControlType() const override {
        return UIA_HyperlinkControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

private:
    std::wstring _text;
    std::wstring _url;
};

} // namespace MacishType::Windows
