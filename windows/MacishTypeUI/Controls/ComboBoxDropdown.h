#pragma once

#include "ListFlyout.h"

namespace MacishType::Windows {

// A combo box's list: over the box with the current row on it, splitting
// open from that row.
class ComboBoxDropdown : public ListFlyout {
public:
    static ComboBoxDropdown &Shared();

    void Open(Widget *anchor, std::vector<PopupItem> items, int selected,
              std::function<void(int)> onChoose);
    bool OnKey(UINT key, bool alt) override;

protected:
    RowMetrics Rows() const override;
    void DrawRow(Canvas &canvas, int index) override;
    void Reveal() override;

private:
    ComboBoxDropdown();

    // The combo box's, which its options are in.
    std::wstring _language;
};

} // namespace MacishType::Windows
