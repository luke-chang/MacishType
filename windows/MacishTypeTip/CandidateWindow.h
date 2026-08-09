#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace MacishType::Windows {

// The vertical candidate panel: a TOPMOST, never-activated popup on the
// host process's UI thread. The paint layer is deliberately plain; the
// geometry, lifetime, and hit-testing are the lasting parts.
class CandidateWindow {
public:
    struct Item {
        std::wstring text;
        std::wstring label;
        std::wstring annotation;
    };

    // Page-relative index of the clicked candidate.
    using ClickHandler = std::function<void(int index)>;

    explicit CandidateWindow(ClickHandler onClick);
    ~CandidateWindow();
    CandidateWindow(const CandidateWindow &) = delete;
    CandidateWindow &operator=(const CandidateWindow &) = delete;

    // Shows (or updates) the panel anchored below `anchor` (screen
    // coordinates); clamps to the work area and flips above when there is
    // no room below.
    void Show(const std::vector<Item> &items, int highlight, bool hasPrev,
              bool hasNext, const RECT &anchor);
    void Hide();
    bool Visible() const;

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);
    void Paint(HDC dc);
    SIZE Measure(HDC dc) const;
    int ItemAtPoint(POINT client) const;
    void EnsureWindow();

    ClickHandler _onClick;
    HWND _window = nullptr;
    std::vector<Item> _items;
    int _highlight = -1;
    bool _hasPrev = false;
    bool _hasNext = false;
    int _rowHeight = 0; // computed at paint DPI
};

} // namespace MacishType::Windows
