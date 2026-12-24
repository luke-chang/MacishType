#include "EngineOrderRow.h"

#include "../MacishTypeUI/Controls/MenuFlyout.h"
#include "../MacishTypeUI/Look/CardLook.h"

namespace MacishType::Windows {

namespace {

constexpr float c_RowHeight = 68;

// Whether `engine` came with MacishType: the native one, or a JS one from
// the built-in engine directory.
bool BuiltIn(const Engine &engine) {
    return engine.native ||
           (engine.js && engine.js->layer == EngineLayer::BuiltIn);
}

} // namespace

EngineOrderRow::EngineOrderRow(const Engine &engine)
    : engineId(engine.id), _title(DisplayName(engine)),
      _kind(LoadResourceString(BuiltIn(engine) ? IDS_BUILT_IN
                                               : IDS_JAVASCRIPT_ENGINE)),
      _dimmed(!engine.enabled) {
    name = _title.text;
    Add(std::make_unique<RowMenuButton>(
        L'\xE712',
        FormatString(LoadResourceString(IDS_MORE_OPTIONS_FOR), engine.name),
        [this] { OpenMenu(); }, LoadResourceString(IDS_MORE_OPTIONS)));
}

void EngineOrderRow::OpenMenu() {
    int index = EngineIndex(engineId);
    int last = static_cast<int>(Engines().size()) - 1;
    std::vector<PopupItem> items = {
        {LoadResourceString(IDS_ENGINE_SETTINGS), L'\xE713'},
        {LoadResourceString(IDS_MOVE_UP), L'\xE74A', index > 0},
        {LoadResourceString(IDS_MOVE_DOWN), L'\xE74B', index < last}};
    // A copy, since a choice can rebuild the page and the row with it.
    MenuFlyout::Shared().Open(
        MenuButton(), std::move(items), [key = engineId](int chosen) {
            // The engines can change while the menu is open.
            const int index = EngineIndex(key);
            if (index < 0) {
                return;
            }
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
            }
        });
}

float EngineOrderRow::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + c_RowHeight);
    MenuButton()->Layout(left + width - 16 - 40, top + 18, 40);
    return c_RowHeight;
}

void EngineOrderRow::DrawContent(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    float middle = Center(bounds);
    canvas.Text(_title.text, Look::Font().body.Get(),
                D2D1::RectF(bounds.left + 58, middle - 18, bounds.right - 64,
                            middle + 2),
                _dimmed ? colors.textDisabled : colors.textPrimary,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                _title.nameRun);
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

EngineOrderPlaceholder::EngineOrderPlaceholder() {
    name = LoadResourceString(IDS_NO_ENGINES);
}

float EngineOrderPlaceholder::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + c_RowHeight);
    return c_RowHeight;
}

void EngineOrderPlaceholder::Draw(Canvas &canvas) {
    Look::DrawReorderPlaceholder(canvas, bounds, name);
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
