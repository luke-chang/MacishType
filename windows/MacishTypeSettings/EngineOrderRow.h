#pragma once

#include "../MacishTypeUI/Controls/GlyphButton.h"
#include "../MacishTypeUI/Controls/ReorderList.h"
#include "App.h"

namespace MacishType::Windows {

// An engine row's "..." button. The rows share a single Tab stop, and the
// arrow keys move between their buttons.
class RowMenuButton : public GlyphButton {
public:
    using GlyphButton::GlyphButton;
    bool OnKey(UINT key) override;
    // The rows' buttons take a single Tab stop, as a ListView does,
    // preferring the one Tab left last.
    const Widget *TabGroup() const override;
    bool PreferredTabStop() const override;
    void OnTabbedAway() override;
};

// An engine's row in the order list: its name and kind, and its "..." menu.
class EngineOrderRow : public ReorderItem {
public:
    explicit EngineOrderRow(const Engine &engine);
    float Layout(float left, float top, float width) override;
    Widget *MenuButton() const { return children.front().get(); }

    std::wstring engineId;

protected:
    void DrawContent(Canvas &canvas) override;

private:
    void OpenMenu();
    EngineText _title;
    std::wstring _kind;
    std::wstring _name;
    std::wstring _language;
    bool _native;
    bool _dimmed;
};

// The "..." button of an engine's row on the page, if the page shows one.
Widget *EngineMenuButton(const std::wstring &engineId);

} // namespace MacishType::Windows
