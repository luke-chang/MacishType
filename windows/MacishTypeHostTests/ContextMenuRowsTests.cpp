#include "../MacishTypeHost/ContextMenuRows.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

using Rows = std::vector<std::string>;

EngineMenuItem Toggle(std::string key) {
    return {.key = std::move(key), .label = "Label"};
}

EngineMenuItem Divider() { return {.divider = true}; }

// Each row's id, a separator as "-".
Rows Shape(const std::vector<ContextMenuItem> &items) {
    Rows shape;
    for (const ContextMenuItem &item : items) {
        shape.push_back(item.kind == ContextMenuItemKind::Separator ? "-"
                                                                    : item.id);
    }
    return shape;
}

Rows Composed(const std::vector<EngineMenuItem> &engine) {
    std::vector<ContextMenuItem> items;
    AppendEngineMenuRows(items, engine);
    AppendMenuSeparator(items);
    items.push_back({ContextMenuItemKind::Action, "settings"});
    return Shape(items);
}

void TestRows(Checks &checks) {
    std::vector<ContextMenuItem> items;
    AppendEngineMenuRows(items, {{.key = "strict",
                                  .label = "嚴格",
                                  .on = true,
                                  .enabled = false}});
    checks.Expect(items.size() == 1 &&
                      items[0].kind == ContextMenuItemKind::Toggle &&
                      items[0].id == "menu:strict" &&
                      items[0].label == L"嚴格" && items[0].checked &&
                      !items[0].enabled,
                  "an item becomes a toggle row with its label, value and "
                  "state");
    checks.Expect(Composed({Toggle("settings"), Toggle("fullwidthInput")}) ==
                      Rows({"menu:settings", "menu:fullwidthInput", "-",
                            "settings"}),
                  "an item named like a host row keeps a row of its own");
    items.clear();
    AppendEngineMenuRows(items, {{.key = "lines",
                                  .label = "\r上\r\n中\n\n下\u2028"}});
    checks.Expect(items.size() == 1 && items[0].label == L" 上 中  下 ",
                  "a label's line breaks become spaces, a pair only one");
}

void TestSeparators(Checks &checks) {
    checks.Expect(Composed({Divider(), Toggle("a"), Divider(), Divider(),
                            Toggle("b"), Divider()}) ==
                      Rows({"menu:a", "-", "menu:b", "-", "settings"}),
                  "dividers never lead, stack or trail");
    checks.Expect(Composed({Divider(), Divider()}) == Rows({"settings"}),
                  "dividers alone add nothing");
    checks.Expect(Composed({}) == Rows({"settings"}),
                  "no items add nothing");
}

void TestKeys(Checks &checks) {
    checks.Expect(EngineMenuKey("menu:strict") == "strict",
                  "an engine row gives back its item's key");
    checks.Expect(!EngineMenuKey("settings"),
                  "the host's rows are no engine items");
}

} // namespace

void TestContextMenuRows(Checks &checks) {
    TestRows(checks);
    TestSeparators(checks);
    TestKeys(checks);
}

} // namespace MacishType::Windows
