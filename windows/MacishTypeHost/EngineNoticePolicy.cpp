#include "EngineNoticePolicy.h"

#include <cstdint>

namespace MacishType::Windows {

namespace {

constexpr auto c_QuietWindow = std::chrono::seconds(2);

} // namespace

bool EngineNoticeWanted(EngineNoticeKind kind, bool enabled) {
    return enabled || kind == EngineNoticeKind::Added ||
           kind == EngineNoticeKind::Removed;
}

std::optional<EngineNoticeAction> EngineNoticeButton(EngineNoticeKind kind,
                                                     bool enabled) {
    if (kind == EngineNoticeKind::Added && !enabled) {
        return EngineNoticeAction::Enable;
    }
    if (kind == EngineNoticeKind::UpdateWaits) {
        return EngineNoticeAction::Reload;
    }
    return std::nullopt;
}

bool EngineNoticeOpensSettings(EngineNoticeKind kind) {
    return kind == EngineNoticeKind::Added ||
           kind == EngineNoticeKind::UpdateWaits ||
           kind == EngineNoticeKind::LoadFailed;
}

bool EngineNoticeQuiet(EngineNoticeKind kind, EngineNoticeKind previous,
                       std::chrono::steady_clock::duration elapsed) {
    return previous == kind && elapsed < c_QuietWindow;
}

// FNV-1a, 64 bits, as 16 hex digits.
std::wstring EngineNoticeTag(std::string_view engineId) {
    uint64_t hash = 0xcbf29ce484222325;
    for (char byte : engineId) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 0x100000001b3;
    }
    constexpr wchar_t c_Digits[] = L"0123456789abcdef";
    std::wstring tag(16, L'0');
    for (size_t i = tag.size(); i-- > 0;) {
        tag[i] = c_Digits[hash & 0xf];
        hash >>= 4;
    }
    return tag;
}

} // namespace MacishType::Windows
