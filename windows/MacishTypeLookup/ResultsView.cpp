#include "ResultsView.h"

#include <algorithm>
#include <utility>

#include "../Common/HostLocale.h"
#include "../MacishTypeUI/Controls/ScrollViewer.h"
#include "../MacishTypeUI/Look/TableLook.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/UIStrings.h"
#include "Resource.h"

namespace MacishType::Windows {

namespace {

// The characters' column, and what the codes keep clear of the card's right
// edge.
constexpr float c_CharacterWidth = 76;
constexpr float c_CodesRight = 16;
constexpr float c_RowPadding = 8;
constexpr float c_MinRowHeight = 48;
constexpr float c_CodeLineHeight = 20;
// Between codes, between their lines, and before an annotation.
constexpr float c_CodeGap = 22;
constexpr float c_LineGap = 6;
constexpr float c_AnnotationGap = 5;
// Keeps the status above the middle of the page, where the eye takes it as
// centered.
constexpr float c_StatusLift = 24;

constexpr wchar_t c_NoCodes[] = L"\x2014";

// Where a one-line layout's text stands, from its top.
float Baseline(IDWriteTextLayout *layout) {
    DWRITE_LINE_METRICS line{};
    UINT32 count = 0;
    if (layout != nullptr) {
        layout->GetLineMetrics(&line, 1, &count);
    }
    return line.baseline;
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> OneLine(std::wstring_view text,
                                                  IDWriteTextFormat *format) {
    return MakeLayout(UIDevices().dwrite.Get(), text, format, 1e5f);
}

// As a screen reader says it: the character, then every code with its
// annotation.
std::wstring SpokenRow(const LookupRow &row) {
    std::wstring codes;
    for (const LookupCode &code : row.codes) {
        if (!codes.empty()) {
            codes += LoadResourceString(IDS_LIST_SEPARATOR);
        }
        codes += code.code;
        if (!code.annotation.empty()) {
            codes += FormatString(LoadResourceString(IDS_ANNOTATION),
                                  code.annotation);
        }
    }
    if (codes.empty()) {
        codes = LoadResourceString(IDS_NO_CODES);
    }
    return row.text + LoadResourceString(IDS_UI_NAME_SEPARATOR) + codes;
}

} // namespace

ResultsHeading::ResultsHeading()
    : _character(LoadResourceString(IDS_CHARACTER)) {}

void ResultsHeading::SetEngine(const std::wstring &engineName) {
    size_t at = 0;
    _codes = FormatString(LoadResourceString(IDS_CODES), engineName, &at);
    _engineRun = {};
    if (at != std::wstring::npos) {
        _engineRun = {{static_cast<UINT32>(at),
                       static_cast<UINT32>(engineName.size())},
                      c_HostLocale};
    }
    Invalidate();
}

void ResultsHeading::Draw(Canvas &canvas) {
    Look::DrawTableHeader(canvas, bounds);
    D2D1_COLOR_F ink = Look::Colors().textSecondary;
    IDWriteTextFormat *format = Look::Font().caption.Get();
    float codesLeft = bounds.left + c_CharacterWidth;
    canvas.Text(_character, format,
                D2D1::RectF(bounds.left, bounds.top, codesLeft, bounds.bottom),
                ink, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    canvas.Text(_codes, format,
                D2D1::RectF(codesLeft, bounds.top, bounds.right - c_CodesRight,
                            bounds.bottom),
                ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, _engineRun);
}

ResultRow::ResultRow(LookupRow row, size_t index, size_t count)
    : _row(std::move(row)), _index(index), _count(count) {
    name = SpokenRow(_row);
}

float ResultRow::Layout(float left, float top, float width) {
    const Look::Fonts &fonts = Look::Font(Language());
    if (_codes.empty()) {
        for (const LookupCode &code : _row.codes) {
            PlacedCode placed;
            placed.code = OneLine(code.code, fonts.code.Get());
            if (!code.annotation.empty()) {
                placed.annotation =
                    OneLine(code.annotation, fonts.caption.Get());
            }
            _codes.push_back(std::move(placed));
        }
    }
    float available = width - c_CharacterWidth - c_CodesRight;
    float x = 0;
    float y = 0;
    for (PlacedCode &placed : _codes) {
        float codeWidth = LayoutWidth(placed.code.Get());
        float taken = codeWidth;
        if (placed.annotation != nullptr) {
            taken += c_AnnotationGap + LayoutWidth(placed.annotation.Get());
        }
        if (x > 0 && x + taken > available) {
            x = 0;
            y += c_CodeLineHeight + c_LineGap;
        }
        placed.codeAt = {x, y};
        // On the code's baseline.
        placed.annotationAt = {x + codeWidth + c_AnnotationGap,
                               y + Baseline(placed.code.Get()) -
                                   Baseline(placed.annotation.Get())};
        x += taken + c_CodeGap;
    }
    float codesHeight = y + c_CodeLineHeight;
    float height = std::max(c_MinRowHeight, codesHeight + 2 * c_RowPadding);
    for (PlacedCode &placed : _codes) {
        for (D2D1_POINT_2F *at : {&placed.codeAt, &placed.annotationAt}) {
            at->x += c_CharacterWidth;
            at->y += (height - codesHeight) / 2;
        }
    }
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void ResultRow::Draw(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    const Look::Fonts &fonts = Look::Font(Language());
    Look::DrawTableRow(canvas, bounds, _index, _count);
    canvas.PushClip(bounds);
    float codesLeft = bounds.left + c_CharacterWidth;
    canvas.Text(_row.text, fonts.subtitle.Get(),
                D2D1::RectF(bounds.left, bounds.top, codesLeft, bounds.bottom),
                colors.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (_codes.empty()) {
        canvas.Text(c_NoCodes, fonts.body.Get(),
                    D2D1::RectF(codesLeft, bounds.top, bounds.right,
                                bounds.bottom),
                    colors.textTertiary, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    for (const PlacedCode &placed : _codes) {
        canvas.Layout(placed.code.Get(),
                      {bounds.left + placed.codeAt.x,
                       bounds.top + placed.codeAt.y},
                      colors.textPrimary);
        if (placed.annotation != nullptr) {
            canvas.Layout(placed.annotation.Get(),
                          {bounds.left + placed.annotationAt.x,
                           bounds.top + placed.annotationAt.y},
                          colors.textSecondary);
        }
    }
    canvas.PopClip();
}

ResultList::ResultList(std::vector<LookupRow> rows) {
    // What the engine gives is in its language.
    language = c_HostLocale;
    const size_t count = rows.size();
    for (size_t i = 0; i < count; ++i) {
        Add(std::make_unique<ResultRow>(std::move(rows[i]), i, count));
    }
}

float ResultList::Layout(float left, float top, float width) {
    return StackChildren(*this, left, top, width, 0);
}

void ResultList::Draw(Canvas &canvas) {
    Look::DrawTableBody(canvas, bounds);
    // Only what the page shows: a long text has many rows, a row many codes.
    const D2D1_RECT_F &page = parent->bounds;
    float shift = parent->ChildOffset(this).y;
    for (const auto &row : children) {
        if (row->bounds.bottom + shift > page.top &&
            row->bounds.top + shift < page.bottom) {
            DrawChild(canvas, row.get());
        }
    }
}

StatusView::StatusView(wchar_t glyph, std::wstring text) : _glyph(glyph) {
    name = std::move(text);
}

float StatusView::Layout(float left, float top, float width) {
    float height = static_cast<const ScrollViewer *>(parent)->Room();
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void StatusView::Draw(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    float middle = Center(bounds) - c_StatusLift;
    float textTop = middle - 10;
    if (_glyph != 0) {
        // The glyph 32 high, 12 over the text.
        canvas.Glyph(_glyph, Look::Font().glyph32.Get(),
                     D2D1::RectF(bounds.left, middle - 32, bounds.right,
                                 middle),
                     colors.textSecondary);
        textTop = middle + 12;
    }
    canvas.Text(name, Look::Font().body.Get(),
                D2D1::RectF(bounds.left, textTop, bounds.right, textTop + 20),
                colors.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
}

} // namespace MacishType::Windows
