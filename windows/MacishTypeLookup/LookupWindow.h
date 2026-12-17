#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Common/HostConnection.h"
#include "../MacishTypeUI/Controls/FluentWindow.h"
#include "LookupReplies.h"

namespace MacishType::Windows {

class NavigationView;
class ResultsHeading;
class StackPanel;
class TextBox;

// The Find Input Code window: the engines that can look characters up at the
// left, and for the selected one the codes of each character typed into the
// search box. The host does the looking up, and keeps every engine the window
// looked up ready until this process exits.
class LookupWindow : public FluentWindow {
public:
    static constexpr wchar_t c_ClassName[] = L"MacishTypeLookup";
    // What a second start sends this window.
    static constexpr UINT c_Present = WM_APP + 0x10;

    LookupWindow();
    // Creates the window, hidden; false when it cannot.
    bool Open();
    // Brings the window to the front, its search box taking the keys.
    void Present(int showCommand);

protected:
    bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                   LRESULT &result) override;
    // Engines come, go and reload while the user is elsewhere.
    void OnReturn() override { AskEngines(); }
    void OnDestroyed() override;

private:
    // The questions to the host, by HostConnection's kind.
    enum Kind { Engines, Lookup };
    enum class Status {
        Empty,
        Loading,
        Failed,
        Unreachable,
        NoEngines,
    };

    void AskEngines();
    void OnAnswer();
    // `superseded` says a newer list is on its way.
    void OnEngines(const std::string &json, bool superseded);
    void OnLookup(const std::string &json);
    // The host's answer to `method` makes no sense.
    void OnBadReply(const char *method);
    void AskAgainLater();

    // Null when the host lists no such engine.
    const LookupEngine *Find(const std::wstring &engineId) const;
    const LookupEngine *Selected() const { return Find(_engineId); }
    void Select(const std::wstring &engineId);
    void RebuildPane();
    // Looks the text up once typing, or moving through the engines, pauses.
    void ScheduleQuery();
    void RunQuery();
    void AskRows(uint32_t from);
    void ShowStatus(Status status);
    void ShowResults();
    void SetPage(std::unique_ptr<Widget> page);

    NavigationView *_navigation = nullptr;
    StackPanel *_header = nullptr;
    TextBox *_search = nullptr;
    ResultsHeading *_heading = nullptr;

    HostConnection _host;
    std::vector<LookupEngine> _engines;
    std::wstring _engineId;
    // The text the search box last settled on.
    std::wstring _query;
    // Rows, and the name of the engine they came from.
    struct Results {
        std::wstring engine;
        std::vector<LookupRow> rows;

        bool operator==(const Results &) const = default;
    };
    // The lookup under way: what it asks, what it has brought so far, and
    // where its latest page starts.
    struct Question {
        std::wstring engineId;
        std::wstring text;
        Results results;
        uint32_t from = 0;
    };
    Question _asked;
    // What the page shows, so that the same answer leaves it alone: a status,
    // or else results.
    std::optional<Status> _status;
    Results _shown;
};

} // namespace MacishType::Windows
