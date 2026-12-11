#include "CinEngine.h"

#include <optional>
#include <string_view>

#include <MacishType/HostSeams.h>
#include <MacishType/IndexLabels.h>
#include <MacishType/Utf8.h>

#include "EngineSettings.h"

namespace MacishType::Fcitx5 {

namespace {

constexpr char kPreviewCandidatesKey[] = "previewCandidates";
constexpr char kCharacterSetKey[] = "characterSetScope";

bool isBare(const WebKeyEvent &key) {
    return !key.shiftKey && !key.ctrlKey && !key.altKey && !key.metaKey;
}

// The character a key types, for code keys; nullopt for a keypad character
// key (a table coded in digits is not typed from the keypad), a key held
// with Control, Alt or Meta, and a key that types no single character.
std::optional<std::string_view> typedCharacter(const WebKeyEvent &key) {
    const bool keypadCharacter =
        key.code.starts_with("Numpad") && key.code != "NumpadEnter";
    if (keypadCharacter || key.ctrlKey || key.altKey || key.metaKey ||
        key.key.empty() ||
        utf8SequenceLength(static_cast<uint8_t>(key.key[0])) !=
            key.key.size()) {
        return std::nullopt;
    }
    return key.key;
}

std::vector<Candidate> toCandidates(const std::vector<std::string> &texts) {
    std::vector<Candidate> candidates;
    candidates.reserve(texts.size());
    for (const auto &text : texts) {
        candidates.push_back({text, {}, {}});
    }
    return candidates;
}

} // namespace

std::vector<SettingsSection> cinSettingsSections(bool previewable) {
    SettingsSection typing;
    SettingsField associated;
    associated.key = "enableAssociatedMode";
    associated.type = "system";
    associated.defaultJson = "false";
    typing.fields.push_back(std::move(associated));
    if (previewable) {
        SettingsField preview;
        preview.key = kPreviewCandidatesKey;
        preview.type = "toggle";
        preview.label = translated("Preview candidates while typing");
        preview.defaultJson = "true";
        typing.fields.push_back(std::move(preview));
    }
    SettingsField characterSet;
    characterSet.key = kCharacterSetKey;
    characterSet.type = "picker";
    characterSet.label = translated("Character set");
    characterSet.description =
        translated("Full keeps the entire table, which may include characters "
                   "that need an extra font installed to display.");
    characterSet.options = {
        {"standard", translated("Standard"), "\"standard\""},
        {"displayable", translated("All displayable"), "\"displayable\""},
        {"full", translated("Full"), "\"full\""},
    };
    characterSet.defaultOptions = {1};
    characterSet.defaultJson = "\"displayable\"";
    typing.fields.push_back(std::move(characterSet));
    return {std::move(typing)};
}

struct CinEngine::State final : EngineState {
    // The code typed so far, as the table spells it.
    std::string code;
    // Converted, with candidates to pick from (when not previewing).
    bool selecting = false;
    // Converted by an end key, which joined the code; Backspace takes it
    // off again.
    bool convertedByEndKey = false;

    void reset() override {
        code.clear();
        selecting = false;
        convertedByEndKey = false;
    }
};

std::unique_ptr<CinEngine>
CinEngine::load(std::string id, const std::filesystem::path &tablePath,
                std::string language, FontconfigCoverageProvider &coverage,
                IntlCache &intl, std::string *error) {
    auto table = CinTable::load(tablePath, error);
    if (!table) {
        return nullptr;
    }
    // The first lookup would otherwise wait on the scan of every font.
    coverage.coverageBitmapBase64();
    return std::unique_ptr<CinEngine>(
        new CinEngine(std::move(id), std::move(*table), std::move(language),
                      coverage, intl));
}

CinEngine::CinEngine(std::string id, CinTable table, std::string language,
                     FontconfigCoverageProvider &coverage, IntlCache &intl)
    : InputEngine(std::move(id)), table_(std::move(table)),
      language_(std::move(language)), coverage_(coverage), intl_(intl) {}

std::unique_ptr<EngineState> CinEngine::createState() {
    return std::make_unique<State>();
}

bool CinEngine::previews() const {
    return table_.isPreviewable() && previewCandidates_;
}

std::vector<std::string>
CinEngine::candidatesFor(const std::string &code) const {
    auto candidates = table_.lookup(code);
    if (characterSet_ == CharacterSet::Full) {
        return candidates;
    }
    std::erase_if(candidates, [this](const std::string &candidate) {
        CoverageClass coverage = coverage_.classify(candidate);
        return characterSet_ == CharacterSet::Standard
                   ? coverage != CoverageClass::Basic
                   : coverage == CoverageClass::None;
    });
    return candidates;
}

EngineHandleResult CinEngine::handleKey(const EngineContext &context,
                                        EngineState &state,
                                        const WebKeyEvent &key,
                                        const fcitx::Key &rawKey,
                                        const CandidateWindowState &window) {
    FCITX_UNUSED(context);
    FCITX_UNUSED(rawKey);
    auto &cin = static_cast<State &>(state);
    if (cin.code.empty()) {
        return handleIdle(cin, key);
    }
    if (isBare(key) && isEscapeLikeKey(key)) {
        return EngineHandleResult::handled({EngineAction::resetContext()});
    }
    if (isBare(key) && keyName(key) == "Backspace") {
        // While picking, only an end key that converted the code comes off.
        if (!cin.selecting || cin.convertedByEndKey) {
            cin.code.pop_back();
        }
        cin.selecting = false;
        cin.convertedByEndKey = false;
        return EngineHandleResult::handled(
            cin.code.empty() ? std::vector{EngineAction::resetContext()}
                             : render(cin));
    }
    if (previews()) {
        return handlePreview(cin, key, window);
    }
    return cin.selecting ? handleSelecting(cin, key, window)
                         : handleComposing(cin, key);
}

// While picking, a key that begins a code commits the highlighted candidate
// and starts the next code. A label key never does: with a candidate behind
// it the window takes it, and past the last candidate it is swallowed.
bool CinEngine::shouldFlushStagedBeforeHandling(
    const EngineContext &context, const EngineState &state,
    const WebKeyEvent &key, const CandidateWindowState &window) const {
    FCITX_UNUSED(context);
    if (previews() || !static_cast<const State &>(state).selecting) {
        return false;
    }
    auto character = typedCharacter(key);
    const auto &configuration = window.configuration;
    return character &&
           !indexLabelPositionForKey(
               key, configuration.indexLabels, configuration.pageSize,
               configuration.indexLabelDigitsRequireShift) &&
           table_.isCodeKey(*character);
}

EngineHandleResult CinEngine::candidateConfirmed(
    const EngineContext &context, EngineState &state,
    const Candidate &candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    FCITX_UNUSED(state);
    FCITX_UNUSED(absoluteIndex);
    FCITX_UNUSED(window);
    // The candidate replaces the code as the staged text, so the host's
    // commit carries it alone.
    if (context.isAssociating || candidate.text.empty()) {
        return EngineHandleResult::notHandled();
    }
    return EngineHandleResult::notHandled(
        {EngineAction::updateMarkedText(candidate.text, std::nullopt, 0)});
}

EngineHandleResult CinEngine::candidateSelectionChanged(
    const EngineContext &context, EngineState &state,
    const Candidate &candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    FCITX_UNUSED(context);
    FCITX_UNUSED(absoluteIndex);
    FCITX_UNUSED(window);
    if (previews() || !static_cast<State &>(state).selecting) {
        return EngineHandleResult::handled();
    }
    return EngineHandleResult::handled(
        {EngineAction::updateMarkedText(candidate.text, std::nullopt, -1)});
}

EngineHandleResult CinEngine::handleIdle(State &state,
                                         const WebKeyEvent &key) const {
    return appendCodeKey(state, key)
               ? EngineHandleResult::handled(render(state))
               : EngineHandleResult::notHandled();
}

EngineHandleResult
CinEngine::handlePreview(State &state, const WebKeyEvent &key,
                         const CandidateWindowState &window) const {
    if (isBare(key)) {
        std::string_view name = keyName(key);
        if (name == " " || name == "Enter") {
            // Enter with candidates up is the window's.
            return EngineHandleResult::handled(
                {window.isVisible ? EngineAction::commitSelectedCandidate()
                                  : EngineAction::resetContext()});
        }
    }
    if (auto character = appendCodeKey(state, key)) {
        // An end key converts as Space does: the first candidate goes.
        if (table_.isEndKey(*character)) {
            if (auto candidates = candidatesFor(state.code);
                !candidates.empty()) {
                return EngineHandleResult::handled(
                    {EngineAction::commit(candidates.front())});
            }
        }
        return EngineHandleResult::handled(render(state));
    }
    // A label key with a candidate behind it went to the window: the table
    // being previewable, it cannot also extend the code.
    return EngineHandleResult::handled();
}

EngineHandleResult CinEngine::handleComposing(State &state,
                                              const WebKeyEvent &key) const {
    if (isBare(key) && keyName(key) == " ") {
        return EngineHandleResult::handled(convert(state, false));
    }
    if (auto character = appendCodeKey(state, key)) {
        // An end key joins the code, then converts it as Space would.
        return EngineHandleResult::handled(table_.isEndKey(*character)
                                               ? convert(state, true)
                                               : render(state));
    }
    return EngineHandleResult::handled();
}

EngineHandleResult
CinEngine::handleSelecting(State &state, const WebKeyEvent &key,
                           const CandidateWindowState &window) const {
    if (isBare(key) && keyName(key) == " ") {
        // One page: Space takes the highlight; more: it turns the page.
        const bool onePage =
            candidatesFor(state.code).size() <=
            static_cast<size_t>(window.configuration.pageSize);
        return EngineHandleResult::handled(
            {onePage ? EngineAction::commitSelectedCandidate()
                     : EngineAction::navigateCandidates("pageForward", true)});
    }
    // A label key with a candidate behind it went to the window, and a key
    // that begins a code had the host commit first; the rest are swallowed.
    return EngineHandleResult::handled();
}

// Without a preview, an empty list also takes a "No match" down.
std::vector<EngineAction> CinEngine::render(const State &state) const {
    auto candidates =
        previews() ? candidatesFor(state.code) : std::vector<std::string>();
    return {
        EngineAction::updateMarkedText(table_.rootDisplay(state.code)),
        EngineAction::updateCandidates(toCandidates(candidates)),
    };
}

std::optional<std::string_view>
CinEngine::appendCodeKey(State &state, const WebKeyEvent &key) const {
    auto character = typedCharacter(key);
    if (!character || state.code.size() >= table_.maxCodeLength() ||
        !table_.isCodeKey(*character)) {
        return std::nullopt;
    }
    state.code += table_.normalize(*character);
    return character;
}

// A code with one candidate commits it, with several shows them to pick
// from, and with none says so.
std::vector<EngineAction> CinEngine::convert(State &state,
                                             bool byEndKey) const {
    auto candidates = candidatesFor(state.code);
    if (candidates.empty()) {
        state.selecting = false;
        return {
            EngineAction::updateMarkedText(table_.rootDisplay(state.code)),
            EngineAction::updateMessage(translated("No match")),
        };
    }
    if (candidates.size() == 1) {
        return {EngineAction::commit(candidates.front())};
    }
    state.selecting = true;
    state.convertedByEndKey = byEndKey;
    return {
        EngineAction::updateMarkedText(candidates.front(), std::nullopt, -1),
        EngineAction::updateCandidates(toCandidates(candidates), 0),
    };
}

CandidateWindowConfig CinEngine::windowConfiguration() const {
    CandidateWindowConfig configuration;
    configuration.indexLabels = table_.indexLabels();
    configuration.pageSize = table_.pageSize();
    configuration.vertical = vertical_;
    return configuration;
}

std::string CinEngine::associatedSelectionKeyConflicts() const {
    return table_.leadingCodeKeys();
}

bool CinEngine::associatedModeEnabled() const {
    return static_cast<bool>(associatedDictionary_);
}

std::vector<std::string>
CinEngine::associatedFollowups(const std::string &heldText) {
    return associatedDictionary_.followups(intl_, heldText);
}

void CinEngine::applySettings(const EngineSettings &settings) {
    previewCandidates_ = settings.toggleValue(kPreviewCandidatesKey, true);
    std::string characterSet = settings.pickerToken(kCharacterSetKey);
    characterSet_ = characterSet == "standard" ? CharacterSet::Standard
                    : characterSet == "full"   ? CharacterSet::Full
                                               : CharacterSet::Displayable;
    vertical_ = settings.layoutVertical();
    if (!settings.associatedModeEnabled()) {
        associatedDictionary_.reset();
    } else if (!associatedDictionary_) {
        associatedDictionary_ =
            AssociatedDictionary::acquire(associatedDictionaryPath(language_));
    }
}

void CinEngine::incrementActive() { ++activeCount_; }

void CinEngine::decrementActive() {
    if (--activeCount_ == 0) {
        table_.releaseValueIndex();
    }
}

uint64_t
CinEngine::prepareReverseLookup(std::function<void(bool ready)> onReady) {
    table_.buildValueIndex();
    onReady(true);
    return 0;
}

std::vector<ReverseCode>
CinEngine::reverseLookup(const std::string &character) {
    std::vector<ReverseCode> codes;
    for (const auto &code : table_.codesFor(character)) {
        codes.push_back({table_.rootDisplay(code), {}});
    }
    return codes;
}

void CinEngine::releaseReverseLookup() { table_.releaseValueIndex(); }

} // namespace MacishType::Fcitx5
