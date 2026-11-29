#pragma once

#include "../MacishTypeUI/Controls/GlyphButton.h"
#include "../MacishTypeUI/Controls/ReorderList.h"
#include "App.h"

namespace MacishType::Windows {

// An engine row's "..." button; the arrow keys move between the rows'.
class RowMenuButton : public GlyphButton {
public:
    using GlyphButton::GlyphButton;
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
    bool _dimmed;
};

// The order list's only child while there is no engine.
class EngineOrderPlaceholder : public Widget {
public:
    EngineOrderPlaceholder();
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }
};

// The "..." button of an engine's row on the page, if the page shows one.
Widget *EngineMenuButton(const std::wstring &engineId);

} // namespace MacishType::Windows
