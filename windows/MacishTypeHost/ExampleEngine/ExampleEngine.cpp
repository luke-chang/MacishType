#include "ExampleEngine.h"

#include <array>
#include <cctype>
#include <map>
#include <string>

#include "../SettingsStore.h"

namespace MacishType::Windows {

namespace {

// key -> candidates, looked up on the whole marked text first.
const std::map<std::string, std::vector<const char *>> &DemoTable() {
    static const std::map<std::string, std::vector<const char *>> table = {
        {"demo", {"你好", "世界", "範例"}},
        {"test", {"テスト", "測試", "test"}},
        {"abc", {"123", "456", "789"}},
        {"hi", {"哈囉", "嗨", "hi"}},
        // Long phrases keep the auto-width column formula honest.
        {"phrase", {"橫看成嶺側成峰", "電光石火", "舉一反三"}},
        // Enough pages to expand, page through, and pop the radical
        // tooltip on a real machine.
        {"zhang", {"張", "章", "彰", "璋", "樟", "漳", "蟑", "嫜", "仗",
                   "帳", "脹", "賬", "杖", "丈", "帳篷"}},
    };
    return table;
}

// A-Z -> common zh-Hant characters, the per-letter fallback.
const char *KeyMapLookup(char letter) {
    static const std::array<const char *, 26> map = {
        "的", "是", "一", "不", "有", "在", "我", "人", "這", "了",
        "個", "以", "會", "大", "為", "來", "要", "中", "國", "他",
        "到", "就", "們", "上", "可", "也",
    };
    if (letter < 'A' || letter > 'Z') {
        return nullptr;
    }
    return map[static_cast<size_t>(letter - 'A')];
}

bool IsCompositionCharacter(const WebKeyEvent &event) {
    return event.key.size() == 1 && event.key[0] >= 'a' &&
           event.key[0] <= 'z';
}

std::string Lowered(std::string text) {
    for (char &ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

} // namespace

void ExampleEngine::ApplyUserSettings(const EngineUserSettings &settings) {
    _associatedModeEnabled = settings.enableAssociatedMode.value_or(
        c_ExampleEngineAssociatedModeDefault);
}

std::vector<Candidate>
ExampleEngine::LookupCandidates(const std::string &marked) const {
    const auto &table = DemoTable();
    if (auto found = table.find(Lowered(marked)); found != table.end()) {
        std::vector<Candidate> candidates;
        for (const char *text : found->second) {
            candidates.push_back({text, "demo"});
        }
        return candidates;
    }
    std::vector<Candidate> candidates;
    for (char letter : marked) {
        if (const char *mapped = KeyMapLookup(letter)) {
            candidates.push_back({mapped, ""});
        }
    }
    return candidates;
}

std::vector<EngineAction>
ExampleEngine::ComposingActions(std::string marked) const {
    std::vector<EngineAction> actions;
    actions.push_back(EngineAction::UpdateMarkedText(marked));
    actions.push_back(
        EngineAction::UpdateCandidates(LookupCandidates(marked)));
    return actions;
}

EngineHandleResult
ExampleEngine::HandleKey(const EngineContext &context, EngineState &,
                         const WebKeyEvent &event,
                         const CandidateWindowState &window) {
    (void)window;
    // Keypad character keys never compose: swallow while composing, pass
    // through when idle. The keypad's named keys (NumpadEnter, and the
    // NumLock-off arrows and Clear) go on like the keys they name.
    if (event.code.starts_with("Numpad") && IsCharacterKey(event) &&
        !event.metaKey && !event.ctrlKey && !event.altKey) {
        return context.isComposing ? EngineHandleResult::HandledEmpty()
                                   : EngineHandleResult::NotHandled();
    }

    if (context.isComposing) {
        if (isEscapeLikeKey(event)) {
            return EngineHandleResult::Handled(
                {EngineAction::ResetContext()});
        }
        if (event.key == " ") {
            auto candidates = LookupCandidates(context.markedText);
            if (!candidates.empty()) {
                return EngineHandleResult::Handled(
                    {EngineAction::Commit(candidates.front().text)});
            }
            return EngineHandleResult::Handled(
                {EngineAction::ResetContext()});
        }
        if (event.key == "Backspace") {
            std::string shrunk =
                context.markedText.substr(0, context.markedText.size() - 1);
            if (shrunk.empty()) {
                return EngineHandleResult::Handled(
                    {EngineAction::ResetContext()});
            }
            return EngineHandleResult::Handled(
                ComposingActions(std::move(shrunk)));
        }
        if (!event.metaKey && !event.ctrlKey && !event.altKey &&
            IsCompositionCharacter(event)) {
            return EngineHandleResult::Handled(ComposingActions(
                context.markedText +
                static_cast<char>(std::toupper(event.key[0]))));
        }
        // Unhandled keys are eaten so composing stays intact.
        return EngineHandleResult::HandledEmpty();
    }

    if (event.metaKey || event.ctrlKey) {
        return EngineHandleResult::NotHandled();
    }
    // altKey excluded: a modified letter declines instead of composing.
    if (!event.altKey && IsCompositionCharacter(event)) {
        return EngineHandleResult::Handled(ComposingActions(
            std::string(1, static_cast<char>(std::toupper(event.key[0])))));
    }
    return EngineHandleResult::NotHandled();
}

} // namespace MacishType::Windows
