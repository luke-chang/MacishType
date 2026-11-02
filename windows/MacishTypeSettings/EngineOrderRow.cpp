#include "EngineOrderRow.h"

#include "../MacishTypeUI/Controls/ConfirmFlyout.h"
#include "../MacishTypeUI/Controls/MenuFlyout.h"

namespace MacishType::Windows {

EngineOrderRow::EngineOrderRow(const Engine &engine)
    : engineId(engine.id), _title(DisplayName(engine)),
      _kind(engine.native ? L"內建" : L"JavaScript 引擎"), _name(engine.name),
      _native(engine.native), _dimmed(!engine.enabled) {
    name = _title;
    Add(std::make_unique<RowMenuButton>(
        L'\xE712', _name + L" 的更多選項", [this] { OpenMenu(); },
        L"更多選項"));
}

void EngineOrderRow::OpenMenu() {
    int index = EngineIndex(engineId);
    int last = static_cast<int>(Engines().size()) - 1;
    std::vector<PopupItem> items = {{L"選項", L'\xE713'},
                                    {L"上移", L'\xE74A', index > 0},
                                    {L"下移", L'\xE74B', index < last},
                                    {L"移除", L'\xE74D', !_native}};
    // Copies, since a choice can rebuild the page and the row with it.
    MenuFlyout::Shared().Open(
        MenuButton(), std::move(items),
        [key = engineId, title = _name, index,
         anchorId = MenuButton()->id](int chosen) {
            switch (chosen) {
            case 0:
                ShowPage(key);
                break;
            case 1:
            case 2: {
                // The focus follows the engine to its new place.
                Window &window = *TheApp().window;
                bool keyboard = window.FocusVisible();
                MoveEngine(key, chosen == 1 ? index - 1 : index + 1);
                window.SetFocusWidget(EngineMenuButton(key), keyboard);
                break;
            }
            case 3:
                if (Widget *button = FindWidget(anchorId)) {
                    ConfirmFlyout::Shared().Open(
                        button, L"要移除「" + title + L"」嗎？",
                        L"引擎儲存的資料會一起移到資源回收筒。", L"是",
                        [key]() { RemoveEngine(key); });
                }
                break;
            }
        });
}

float EngineOrderRow::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 68);
    MenuButton()->Layout(left + width - 16 - 40, top + 18, 40);
    return 68;
}

void EngineOrderRow::DrawContent(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    float middle = Center(bounds);
    canvas.Text(_title, Look::Font().body.Get(),
                D2D1::RectF(bounds.left + 58, middle - 18, bounds.right - 64,
                            middle + 2),
                _dimmed ? colors.textDisabled : colors.textPrimary);
    canvas.Text(_kind, Look::Font().caption.Get(),
                D2D1::RectF(bounds.left + 58, middle + 2, bounds.right - 64,
                            middle + 18),
                colors.textSecondary);
    DrawChildren(canvas);
}

namespace {

// The engine whose row button Tab left last.
std::wstring g_lastTabbedEngine;

} // namespace

const Widget *RowMenuButton::TabGroup() const {
    return parent != nullptr ? parent->parent : nullptr;
}

bool RowMenuButton::PreferredTabStop() const {
    return static_cast<const EngineOrderRow *>(parent)->engineId ==
           g_lastTabbedEngine;
}

void RowMenuButton::OnTabbedAway() {
    g_lastTabbedEngine = static_cast<const EngineOrderRow *>(parent)->engineId;
}

bool RowMenuButton::OnKey(UINT key) {
    std::vector<Widget *> buttons;
    for (auto &row : parent->parent->children) {
        buttons.push_back(
            static_cast<EngineOrderRow *>(row.get())->MenuButton());
    }
    return FocusNeighbor(buttons, this, key);
}

Widget *EngineMenuButton(const std::wstring &engineId) {
    Widget *page = TheApp().Page();
    EngineOrderRow *row = page ? FindFirst<EngineOrderRow>(
                                     page,
                                     [&](EngineOrderRow *candidate) {
                                         return candidate->engineId == engineId;
                                     })
                               : nullptr;
    return row ? row->MenuButton() : nullptr;
}

} // namespace MacishType::Windows
