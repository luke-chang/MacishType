#pragma once

#include "../Core/Popup.h"
#include "../Look/FlyoutLook.h"

namespace MacishType::Windows {

// A popup in the Fluent flyout's look: the menu's material, or its flat
// tone, under a panel with its shadow and outline, and on the panel what the
// kind draws.
class FlyoutBase : public Popup {
protected:
    FlyoutBase(const wchar_t *className, float radius,
               const Look::ShadowLook &shadow);
    virtual void DrawContent(Canvas &canvas) = 0;

private:
    void Draw(Canvas &canvas) final;
    MaterialBacking Backing() const final { return Look::FlyoutBacking(); }

    Look::ShadowLook _shadow;
};

} // namespace MacishType::Windows
