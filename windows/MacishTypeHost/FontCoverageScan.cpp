#include "FontCoverageScan.h"

#include <dwrite_3.h>
#include <wrl/client.h>

#include <algorithm>

#include "../Common/HostLocale.h"

#pragma comment(lib, "dwrite.lib")

using Microsoft::WRL::ComPtr;

namespace MacishType::Windows {

namespace {

constexpr size_t c_PlaneBytes = 8192;
// How many code points one fallback query takes.
constexpr uint32_t c_SweepRunLimit = 4096;

bool IsSurrogate(uint32_t codePoint) {
    return codePoint >= 0xD800 && codePoint <= 0xDFFF;
}

void AppendUtf16(std::wstring &text, uint32_t codePoint) {
    if (codePoint < 0x10000) {
        text.push_back(static_cast<wchar_t>(codePoint));
    } else {
        uint32_t offset = codePoint - 0x10000;
        text.push_back(static_cast<wchar_t>(0xD800 + (offset >> 10)));
        text.push_back(static_cast<wchar_t>(0xDC00 + (offset & 0x3FF)));
    }
}

std::wstring FamilyName(IDWriteFontFamily *family) {
    ComPtr<IDWriteLocalizedStrings> names;
    if (FAILED(family->GetFamilyNames(&names))) {
        return {};
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) {
        index = 0;
    }
    UINT32 length = 0;
    if (FAILED(names->GetStringLength(index, &length))) {
        return {};
    }
    std::wstring name(length + 1, L'\0');
    if (FAILED(names->GetString(index, name.data(), length + 1))) {
        return {};
    }
    name.resize(length);
    return name;
}

bool IsLocal(IDWriteFont *font) {
    ComPtr<IDWriteFont3> font3;
    return FAILED(font->QueryInterface(IID_PPV_ARGS(&font3))) ||
           font3->GetLocality() == DWRITE_LOCALITY_LOCAL;
}

bool ReadRanges(IDWriteFont1 *font,
                std::vector<DWRITE_UNICODE_RANGE> &ranges) {
    UINT32 count = 0;
    HRESULT result = font->GetUnicodeRanges(0, nullptr, &count);
    if (SUCCEEDED(result)) {
        ranges.clear();
        return true;
    }
    if (result != E_NOT_SUFFICIENT_BUFFER) {
        return false;
    }
    ranges.resize(count);
    if (FAILED(font->GetUnicodeRanges(count, ranges.data(), &count))) {
        return false;
    }
    ranges.resize(count);
    return true;
}

void MarkRanges(const std::vector<DWRITE_UNICODE_RANGE> &ranges,
                uint16_t owner, std::vector<uint16_t> &owners) {
    for (const DWRITE_UNICODE_RANGE &range : ranges) {
        uint32_t last = std::min(range.last, c_CodePointCount - 1);
        for (uint32_t codePoint = range.first; codePoint <= last; ++codePoint) {
            if (owners[codePoint] == c_NoFamily && !IsSurrogate(codePoint)) {
                owners[codePoint] = owner;
            }
        }
    }
}

// Records in `owners` the first family whose regular upright face covers
// each code point: the face the candidate window would draw it with.
void ReadCollection(IDWriteFontCollection *collection,
                    std::vector<uint16_t> &owners,
                    std::vector<std::wstring> &families) {
    std::vector<DWRITE_UNICODE_RANGE> ranges;
    UINT32 familyCount = collection->GetFontFamilyCount();
    for (UINT32 familyIndex = 0; familyIndex < familyCount; ++familyIndex) {
        ComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(familyIndex, &family))) {
            continue;
        }
        std::wstring name = FamilyName(family.Get());
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFont1> font1;
        if (name.empty() ||
            FAILED(family->GetFirstMatchingFont(
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, &font)) ||
            !IsLocal(font.Get()) || FAILED(font.As(&font1)) ||
            !ReadRanges(font1.Get(), ranges)) {
            continue;
        }
        auto owner = static_cast<uint16_t>(families.size());
        families.push_back(std::move(name));
        MarkRanges(ranges, owner, owners);
    }
}

// The text MapCharacters reads, stack-owned for the length of the sweep.
class TextSource final : public IDWriteTextAnalysisSource {
public:
    std::wstring text;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,
                                             void **object) override {
        if (iid == __uuidof(IUnknown) ||
            iid == __uuidof(IDWriteTextAnalysisSource)) {
            *object = this;
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE
    GetTextAtPosition(UINT32 position, const WCHAR **textString,
                      UINT32 *textLength) override {
        if (position >= text.size()) {
            *textString = nullptr;
            *textLength = 0;
        } else {
            *textString = text.data() + position;
            *textLength = static_cast<UINT32>(text.size() - position);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE
    GetTextBeforePosition(UINT32 position, const WCHAR **textString,
                          UINT32 *textLength) override {
        if (position == 0 || position > text.size()) {
            *textString = nullptr;
            *textLength = 0;
        } else {
            *textString = text.data();
            *textLength = position;
        }
        return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE
    GetParagraphReadingDirection() override {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }
    HRESULT STDMETHODCALLTYPE
    GetLocaleName(UINT32 position, UINT32 *textLength,
                  const WCHAR **localeName) override {
        *localeName = c_HostLocale;
        *textLength = Remaining(position);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(
        UINT32 position, UINT32 *textLength,
        IDWriteNumberSubstitution **numberSubstitution) override {
        *numberSubstitution = nullptr;
        *textLength = Remaining(position);
        return S_OK;
    }

private:
    UINT32 Remaining(UINT32 position) const {
        return position < text.size()
                   ? static_cast<UINT32>(text.size() - position)
                   : 0;
    }
};

// Asks the fallback about runs of consecutive code points, which answers as
// a query per code point does at a fraction of the calls.
// Empty when the fallback fails to answer.
std::vector<bool> DrawnByFallback(IDWriteFontFallback *fallback,
                                  IDWriteFontCollection *collection,
                                  const std::vector<uint16_t> &owners) {
    std::vector<bool> drawn(c_CodePointCount);
    bool answered = true;
    TextSource source;
    // By UTF-16 unit; a low surrogate's slot holds c_CodePointCount.
    std::vector<uint32_t> codePointAt;
    auto flush = [&] {
        auto length = static_cast<UINT32>(source.text.size());
        UINT32 position = 0;
        while (position < length) {
            UINT32 mappedLength = 0;
            ComPtr<IDWriteFont> font;
            FLOAT scale = 0;
            if (FAILED(fallback->MapCharacters(
                    &source, position, length - position, collection,
                    c_CandidateBaseFamily, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    &mappedLength, &font, &scale)) ||
                mappedLength == 0) {
                answered = false;
                break;
            }
            if (font != nullptr) {
                for (UINT32 unit = position; unit < position + mappedLength;
                     ++unit) {
                    if (codePointAt[unit] != c_CodePointCount) {
                        drawn[codePointAt[unit]] = true;
                    }
                }
            }
            position += mappedLength;
        }
        source.text.clear();
        codePointAt.clear();
    };
    uint32_t previous = c_CodePointCount;
    uint32_t inRun = 0;
    for (uint32_t codePoint = 0; codePoint < c_CodePointCount; ++codePoint) {
        if (owners[codePoint] == c_NoFamily) {
            continue;
        }
        if (codePoint != previous + 1 || inRun == c_SweepRunLimit) {
            flush();
            inRun = 0;
        }
        AppendUtf16(source.text, codePoint);
        codePointAt.push_back(codePoint);
        if (codePoint >= 0x10000) {
            codePointAt.push_back(c_CodePointCount);
        }
        previous = codePoint;
        ++inRun;
    }
    flush();
    return answered ? drawn : std::vector<bool>();
}

} // namespace

bool FontCoverageSnapshot::Covers(uint32_t codePoint) const {
    if (Failed()) {
        return true;
    }
    auto plane = planes.find(codePoint >> 16);
    return plane != planes.end() &&
           (plane->second[(codePoint & 0xFFFF) >> 3] &
            (1 << (codePoint & 7))) != 0;
}

FontCoverageSnapshot
MakeFontCoverageSnapshot(const std::vector<uint16_t> &owners,
                         const std::vector<bool> &drawn,
                         const std::vector<std::wstring> &families) {
    FontCoverageSnapshot snapshot;
    std::map<uint16_t, std::vector<DWRITE_UNICODE_RANGE>> byOwner;
    for (uint32_t codePoint = 0; codePoint < c_CodePointCount; ++codePoint) {
        uint16_t owner = owners[codePoint];
        if (owner == c_NoFamily) {
            continue;
        }
        std::vector<uint8_t> &plane = snapshot.planes[codePoint >> 16];
        if (plane.empty()) {
            plane.resize(c_PlaneBytes);
        }
        plane[(codePoint & 0xFFFF) >> 3] |=
            static_cast<uint8_t>(1 << (codePoint & 7));
        ++snapshot.codePoints;
        if (drawn[codePoint]) {
            continue;
        }
        std::vector<DWRITE_UNICODE_RANGE> &ranges = byOwner[owner];
        if (!ranges.empty() && ranges.back().last + 1 == codePoint) {
            ranges.back().last = codePoint;
        } else {
            ranges.push_back({codePoint, codePoint});
        }
    }
    auto supplement = std::make_shared<FontSupplement>();
    for (auto &[owner, ranges] : byOwner) {
        supplement->push_back({families[owner], std::move(ranges)});
    }
    snapshot.supplement = std::move(supplement);
    return snapshot;
}

bool SameFontSupplement(const FontSupplement &first,
                        const FontSupplement &second) {
    auto sameRange = [](const DWRITE_UNICODE_RANGE &left,
                        const DWRITE_UNICODE_RANGE &right) {
        return left.first == right.first && left.last == right.last;
    };
    return std::ranges::equal(
        first, second,
        [&](const FontSupplementFamily &left,
            const FontSupplementFamily &right) {
            return left.family == right.family &&
                   std::ranges::equal(left.ranges, right.ranges, sameRange);
        });
}

FontCoverageSnapshot ScanFontCoverage() {
    ComPtr<IDWriteFactory2> factory;
    ComPtr<IDWriteFontCollection> collection;
    ComPtr<IDWriteFontFallback> fallback;
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
            reinterpret_cast<IUnknown **>(factory.GetAddressOf()))) ||
        FAILED(factory->GetSystemFontCollection(&collection, TRUE)) ||
        FAILED(factory->GetSystemFontFallback(&fallback))) {
        return {};
    }
    std::vector<uint16_t> owners(c_CodePointCount, c_NoFamily);
    std::vector<std::wstring> families;
    ReadCollection(collection.Get(), owners, families);
    std::vector<bool> drawn =
        DrawnByFallback(fallback.Get(), collection.Get(), owners);
    if (drawn.empty()) {
        return {};
    }
    FontCoverageSnapshot snapshot =
        MakeFontCoverageSnapshot(owners, drawn, families);
    if (snapshot.planes.empty()) {
        return {};
    }
    return snapshot;
}

} // namespace MacishType::Windows
