#pragma once

#include <windows.h>

#include <optional>
#include <string>

namespace MacishType::Windows {

// The switches that measure the app, against WinUI and pixel for pixel.
struct Harness {
    // --size=W,H: the window's size in epx.
    std::optional<SIZE> size;
    // --theme=light or --theme=dark instead of the user's app mode.
    std::wstring theme;
    // --no-mica: a flat backdrop, so captures do not follow the desktop.
    bool noMica = false;
    bool topmost = false;
    // --multi skips the single-instance check, so a measurement run does not
    // land in a window someone is using.
    bool multi = false;
    // --blank: the page left empty.
    bool blank = false;
    // --timing=PATH: where the first painted frame's time goes.
    std::wstring timingPath;
    // --demo=NAME: an action run on the page shortly after the start.
    std::wstring demo;
    // --uilang=LOCALE: the string tables' language instead of the user's.
    std::wstring uiLanguage;
    // --host-states=PATH: an engineStates reply to show instead of asking
    // the host.
    std::wstring hostStates;
};

Harness &TheHarness();
// Reads the switches from the command line, before any string is loaded.
void ReadHarness();
// Writes the first painted frame's time to --timing's file, once.
void NoteFramePainted(double milliseconds);
// Runs --demo's action.
void RunDemo();

} // namespace MacishType::Windows
