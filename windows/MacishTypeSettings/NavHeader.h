#pragma once

#include "App.h"

namespace MacishType::Windows {

// The pane's header: the app's icon, name and version.
class NavHeader : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;

private:
    std::wstring _version = VersionText();
};

} // namespace MacishType::Windows
