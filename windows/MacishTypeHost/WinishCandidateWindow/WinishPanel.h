#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace MacishType::Windows {

// UI-thread half: a TOPMOST, never-activated popup rendering the latest
// snapshot. Stateless beyond that snapshot — hit-tests report the
// page-relative index and the snapshot's generation back to the loop
// thread, which owns the interpretation.
class WinishPanel {
public:
    struct Snapshot {
        // Pre-formatted display lines: measured and painted verbatim.
        std::vector<std::wstring> rows;
        int highlight = -1; // page-relative
        RECT anchor = {};
        uint64_t generation = 0;
        int fontSize = 16;
    };
    using ClickSink = std::function<void(int pageIndex, uint64_t generation)>;

    explicit WinishPanel(ClickSink onClick);
    ~WinishPanel();
    WinishPanel(const WinishPanel &) = delete;
    WinishPanel &operator=(const WinishPanel &) = delete;

    // Shows (or updates) the panel anchored below the snapshot's anchor;
    // clamps to the work area and flips above when there is no room.
    void Show(Snapshot snapshot);
    void Hide();

private:
    HFONT RowFont(UINT dpi);
    void EnsureWindow();
    SIZE Measure(HDC dc);
    int ItemAtPoint(POINT client) const;
    void Paint(HDC dc);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    ClickSink _onClick;
    HWND _window = nullptr;
    Snapshot _snapshot;
    HFONT _font = nullptr;
    UINT _fontDpi = 0;
    int _fontSize = 0;
    int _rowHeight = 0; // computed at paint DPI
};

} // namespace MacishType::Windows
