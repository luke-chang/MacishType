#include "LookupWindow.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include "../Common/HostLocale.h"
#include "../Common/HostRequest.h"
#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/NavigationView.h"
#include "../MacishTypeUI/Controls/StackPanel.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "Resource.h"
#include "ResultsView.h"

namespace MacishType::Windows {

namespace {

// In epx.
constexpr SIZE c_WindowSize{900, 640};
constexpr float c_PaneWidth = 220;

// How long the host may take to answer: while it loads an engine it answers
// nobody.
constexpr DWORD c_HostTimeoutMs = 20000;

constexpr UINT c_HostAnswered = WM_APP + 0x11;
constexpr UINT c_HostGone = WM_APP + 0x12;

constexpr UINT_PTR c_QueryTimer = 1;
constexpr UINT c_QueryDelayMs = 250;
// An answer that comes sooner never flashes the loading state.
constexpr UINT_PTR c_LoadingTimer = 2;
constexpr UINT c_LoadingDelayMs = 150;
// While no host answers, how often to look for one.
constexpr UINT_PTR c_RetryTimer = 3;
constexpr UINT c_RetryMs = 2000;
// And how often to have one started, which takes a second or two.
constexpr ULONGLONG c_HostRequestMs = 30000;

constexpr wchar_t c_SearchGlyph = L'\xE721';
constexpr wchar_t c_WarningGlyph = L'\xE7BA';

// Room over the pane's first item, which puts it level with the search box.
class PaneTop : public Widget {
public:
    float DesiredHeight() override { return 16; }
};

} // namespace

LookupWindow::LookupWindow() : _host(c_HostTimeoutMs) {}

bool LookupWindow::Open() {
    if (!Create(c_ClassName, LoadResourceString(IDS_TITLE).c_str(),
                IDI_APPICON)) {
        return false;
    }
    SetSize(c_WindowSize);

    auto search = std::make_unique<TextBox>(
        std::wstring(), LoadResourceString(IDS_PROMPT), 0.0f, false);
    _search = search.get();
    _search->search = true;
    _search->name = LoadResourceString(IDS_PROMPT);
    _search->onChange = [this](const std::wstring &text) {
        _query = text;
        ScheduleQuery();
    };
    auto heading = std::make_unique<ResultsHeading>();
    _heading = heading.get();
    auto header = std::make_unique<StackPanel>(16.0f);
    _header = header.get();
    header->Add(std::move(search));
    header->Add(std::move(heading));

    auto navigation =
        std::make_unique<NavigationView>(std::make_unique<NavigationPane>(),
                                         c_PaneWidth);
    _navigation = navigation.get();
    _navigation->SetHeader(std::move(header));
    SetRoot(std::move(navigation));
    RebuildPane();
    ShowStatus(Status::Empty);

    if (_host.Start(Hwnd(), LookupChangedMessage(), c_HostAnswered,
                    c_HostGone)) {
        AskEngines();
    } else {
        ShowStatus(Status::Unreachable);
    }
    return true;
}

void LookupWindow::Present(int showCommand) {
    Show(IsIconic(Hwnd()) ? SW_RESTORE : showCommand);
    SetForegroundWindow(Hwnd());
    _navigation->ClosePane();
    SetFocusWidget(_search, false);
}

bool LookupWindow::OnMessage(UINT message, WPARAM wParam, LPARAM,
                             LRESULT &result) {
    if (message == LookupChangedMessage() || message == c_HostGone) {
        AskEngines();
        result = 0;
        return true;
    }
    if (message == c_HostAnswered) {
        OnAnswer();
        result = 0;
        return true;
    }
    if (message == c_Present) {
        Present(SW_SHOW);
        // What the menu wants shown comes with the engines.
        AskEngines();
        result = 0;
        return true;
    }
    if (message == WM_TIMER) {
        switch (wParam) {
        case c_QueryTimer:
            RunQuery();
            result = 0;
            return true;
        case c_LoadingTimer:
            ShowStatus(Status::Loading);
            result = 0;
            return true;
        case c_RetryTimer:
            KillTimer(Hwnd(), c_RetryTimer);
            AskEngines();
            result = 0;
            return true;
        }
    }
    return false;
}

void LookupWindow::OnDestroyed() { PostQuitMessage(0); }

void LookupWindow::AskEngines() {
    _host.Ask(Engines, LookupEnginesRequest(Hwnd()));
}

void LookupWindow::OnAnswer() {
    HostConnection::Reply reply = _host.TakeReply();
    if (!reply.json) {
        // A host that is there but busy leaves the page as it is.
        if (!reply.reached) {
            RequestHost("MacishTypeLookup", c_HostRequestMs);
            ShowStatus(Status::Unreachable);
        }
        AskAgainLater();
        return;
    }
    KillTimer(Hwnd(), c_RetryTimer);
    if (reply.kind == Engines) {
        OnEngines(*reply.json, reply.superseded);
    } else if (!reply.superseded) {
        OnLookup(*reply.json);
    }
}

void LookupWindow::OnBadReply(const char *method) {
    MACISHTYPE_ERROR() << "unexpected " << method << " reply";
    ShowStatus(Status::Unreachable);
    AskAgainLater();
}

void LookupWindow::AskAgainLater() {
    SetTimer(Hwnd(), c_RetryTimer, c_RetryMs, nullptr);
}

void LookupWindow::OnEngines(const std::string &json, bool superseded) {
    std::optional<LookupEngines> list = ParseLookupEngines(json);
    if (!list) {
        OnBadReply("lookupEngines");
        return;
    }
    bool changed = list->engines != _engines;
    _engines = std::move(list->engines);
    const std::wstring shown = _engineId;
    if (list->open && Find(list->open->engineId) != nullptr) {
        _engineId = list->open->engineId;
    } else if (Selected() == nullptr) {
        _engineId = Find(list->lastUsed) != nullptr ? list->lastUsed
                    : !_engines.empty()             ? _engines.front().id
                                                    : std::wstring();
    }
    if (changed) {
        RebuildPane();
    } else if (_engineId != shown) {
        _navigation->Pane()->Select(_engineId);
    }
    // Opened without a selection, the window keeps what it last looked up.
    if (list->open && !list->open->text.empty()) {
        _search->SetText(list->open->text);
        _search->SelectAll();
        _query = _search->Text();
    }
    if (_engines.empty()) {
        ShowStatus(Status::NoEngines);
    } else if (!superseded) {
        RunQuery();
    }
}

void LookupWindow::OnLookup(const std::string &json) {
    if (_asked.engineId != _engineId || _asked.text != _query) {
        // Another lookup follows once the change settles.
        return;
    }
    std::optional<LookupAnswer> answer = ParseLookupAnswer(json);
    if (!answer) {
        OnBadReply("lookup");
        return;
    }
    switch (answer->state) {
    case LookupAnswer::State::Preparing:
        // The host says when to ask again.
        return;
    case LookupAnswer::State::Unavailable:
        AskEngines();
        return;
    case LookupAnswer::State::Failed:
        ShowStatus(Status::Failed);
        return;
    case LookupAnswer::State::Ready:
        break;
    }
    std::ranges::move(answer->rows, std::back_inserter(_asked.results.rows));
    if (answer->next && *answer->next > _asked.from) {
        AskRows(*answer->next);
    } else if (_asked.results.rows.empty()) {
        ShowStatus(Status::Empty);
    } else {
        ShowResults();
    }
}

const LookupEngine *LookupWindow::Find(const std::wstring &engineId) const {
    auto found = std::ranges::find(_engines, engineId, &LookupEngine::id);
    return found != _engines.end() ? &*found : nullptr;
}

void LookupWindow::Select(const std::wstring &engineId) {
    _navigation->ClosePane();
    if (engineId == _engineId) {
        return;
    }
    _engineId = engineId;
    _navigation->Pane()->Select(engineId);
    ScheduleQuery();
}

void LookupWindow::RebuildPane() {
    auto pane = std::make_unique<NavigationPane>();
    pane->name = LoadResourceString(IDS_ENGINES);
    pane->Add(std::make_unique<PaneTop>());
    // One turned off looks characters up all the same, so nothing marks it.
    for (const LookupEngine &engine : _engines) {
        NavItem *item = pane->Add(std::make_unique<NavItem>(
            engine.id, L'\0', engine.badge, engine.name, false, false));
        item->labelRun = {{0, static_cast<UINT32>(engine.name.size())},
                          c_HostLocale};
    }
    pane->Select(_engineId);
    pane->onInvoke = [this](const std::wstring &engineId) {
        Select(engineId);
    };
    _navigation->SetPane(std::move(pane));
}

void LookupWindow::ScheduleQuery() {
    // The answer to the last one no longer comes to stop it.
    KillTimer(Hwnd(), c_LoadingTimer);
    SetTimer(Hwnd(), c_QueryTimer, c_QueryDelayMs, nullptr);
}

void LookupWindow::RunQuery() {
    KillTimer(Hwnd(), c_QueryTimer);
    const LookupEngine *engine = Selected();
    if (engine == nullptr) {
        // The host has named none, or not answered yet.
        return;
    }
    // Without text too: the engine is then ready by the first character, and
    // one that fails shows at once.
    SetTimer(Hwnd(), c_LoadingTimer, c_LoadingDelayMs, nullptr);
    _asked = {engine->id, _query, {engine->name, {}}};
    AskRows(0);
}

void LookupWindow::AskRows(uint32_t from) {
    _asked.from = from;
    _host.Ask(Lookup,
              LookupRequest(Hwnd(), _asked.engineId, _asked.text, from));
}

void LookupWindow::ShowStatus(Status status) {
    KillTimer(Hwnd(), c_LoadingTimer);
    if (_status == status) {
        return;
    }
    _status = status;
    _shown = {};
    wchar_t glyph = 0;
    UINT text = IDS_LOADING;
    switch (status) {
    case Status::Empty:
        glyph = c_SearchGlyph;
        text = IDS_EMPTY;
        break;
    case Status::Loading:
        break;
    case Status::Failed:
        glyph = c_WarningGlyph;
        text = IDS_LOAD_FAILED;
        break;
    case Status::Unreachable:
        glyph = c_WarningGlyph;
        text = IDS_UNREACHABLE;
        break;
    case Status::NoEngines:
        glyph = c_WarningGlyph;
        text = IDS_NO_ENGINES;
        break;
    }
    _header->SetShown(_heading, false);
    SetPage(std::make_unique<StatusView>(glyph, LoadResourceString(text)));
}

void LookupWindow::ShowResults() {
    KillTimer(Hwnd(), c_LoadingTimer);
    if (_asked.results == _shown) {
        return;
    }
    _status.reset();
    _shown = std::move(_asked.results);
    _heading->SetEngine(_shown.engine);
    _header->SetShown(_heading, true);
    auto list = std::make_unique<ResultList>(_shown.rows);
    list->name = _heading->Codes();
    SetPage(std::move(list));
}

void LookupWindow::SetPage(std::unique_ptr<Widget> page) {
    _navigation->SetPage(std::move(page), std::wstring(), std::wstring(),
                         false);
}

} // namespace MacishType::Windows
