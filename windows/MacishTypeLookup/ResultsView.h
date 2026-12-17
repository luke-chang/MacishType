#pragma once

#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "../MacishTypeUI/Core/Widget.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"
#include "LookupReplies.h"

namespace MacishType::Windows {

// The table's header, which stays in place while the rows scroll under it.
class ResultsHeading : public Widget {
public:
    ResultsHeading();
    // Names the codes after the engine whose they are.
    void SetEngine(const std::wstring &engineName);
    // What heads the codes, for the list's name too.
    const std::wstring &Codes() const { return _codes; }

    float DesiredHeight() override { return 32; }
    void Draw(Canvas &canvas) override;

private:
    std::wstring _character;
    std::wstring _codes;
    LanguageRun _engineRun;
};

// One character and its codes, as many to a line as fit.
class ResultRow : public Widget {
public:
    ResultRow(LookupRow row, size_t index, size_t count);

    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ListItemControlTypeId;
    }

private:
    struct PlacedCode {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> code;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> annotation;
        // Within the row.
        D2D1_POINT_2F codeAt{};
        D2D1_POINT_2F annotationAt{};
    };

    LookupRow _row;
    size_t _index;
    size_t _count;
    std::vector<PlacedCode> _codes;
};

// The table's body, a row for each character.
class ResultList : public Widget {
public:
    explicit ResultList(std::vector<LookupRow> rows);

    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_ListControlTypeId; }
};

// What stands in for the table while there is none, as the content of the
// page's ScrollViewer: a glyph, if any, over a line of text, in the middle.
class StatusView : public Widget {
public:
    StatusView(wchar_t glyph, std::wstring text);

    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    wchar_t _glyph;
};

} // namespace MacishType::Windows
