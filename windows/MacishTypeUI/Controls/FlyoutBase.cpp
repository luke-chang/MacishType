#include "FlyoutBase.h"

namespace MacishType::Windows {

FlyoutBase::FlyoutBase(const wchar_t *className, float radius,
                       const Look::ShadowLook &shadow)
    : Popup(className, shadow.margin, radius), _shadow(shadow) {}

void FlyoutBase::Draw(Canvas &canvas) {
    Look::DrawFlyoutFrame(canvas, Panel(), Radius(), Extent(), _shadow);
    DrawContent(canvas);
}

} // namespace MacishType::Windows
