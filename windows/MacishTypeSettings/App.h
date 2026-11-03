#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Common/HostLocale.h"
#include "../MacishTypeUI/Core/Uia.h"
#include "../MacishTypeUI/Core/Widget.h"
#include "../MacishTypeUI/Core/Window.h"
#include "../MacishTypeUI/Look/Theme.h"
#include "../MacishTypeUI/Platform/Canvas.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "Resource.h"

namespace MacishType::Windows {

class NavigationPane;
class NavigationView;

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------- model

enum class FieldType { System, Toggle, Picker, Number, Text, MultiSelect };

struct Field {
    FieldType type;
    std::wstring label;
    std::wstring description;
    std::vector<std::wstring> options;
    double value = 0;
    std::vector<int> selected;
    std::wstring placeholder;
    double minimum = 0;
    double maximum = 0;
    double step = 1;
    // What a disabledWhen that holds shows.
    bool disabled = false;
};

struct Section {
    std::wstring title;
    std::vector<Field> fields;
    std::wstring description;
};

enum class EngineState { Unloaded, Loaded, Failed };

struct Engine {
    std::wstring id;
    std::wstring name;
    std::wstring badge;
    bool native = false;
    bool enabled = true;
    EngineState state = EngineState::Loaded;
    std::wstring error;
    std::vector<Section> sections;
    // The locale the engine's text is drawn in: the host takes engines in
    // its own language only.
    std::wstring language = c_HostLocale;
};

std::vector<Engine> &Engines();
// Text with an engine's name in it, the name in the engine's language.
struct EngineText {
    std::wstring text;
    LanguageRun nameRun;
};
// The UI's string `format` with an engine's name for its "%1".
EngineText WithEngineName(unsigned int format, const std::wstring &name,
                          const std::wstring &language);
// The engine's name, marked when it is turned off.
EngineText DisplayName(const Engine &engine);
// The engine's place in Engines(), or -1.
int EngineIndex(const std::wstring &engineId);

// ---------------------------------------------------------------- the app

struct Options {
    // --page=ID: the page shown first.
    std::wstring page = L"general";
};

struct App {
    Options options;
    std::wstring pageId;
    // The settings window.
    Window *window = nullptr;

    // The window's root, the navigation pane and the page shown; null
    // before there are any.
    NavigationView *Navigation() const;
    NavigationPane *Pane() const;
    Widget *Page() const;
};

App &TheApp();

// Main.cpp
// Scrolls the page to its end at once.
void ScrollToEnd();
// The app icon on the thread's current device.
ID2D1Bitmap *AppIcon();
void ShowPage(const std::wstring &pageId);
void RebuildPane();

// Pages.cpp
void MoveEngine(const std::wstring &engineId, int to);
void RemoveEngine(const std::wstring &engineId);
void RefreshPage();
std::unique_ptr<Widget> BuildPane();
struct PageContent {
    std::unique_ptr<Widget> root;
    std::wstring title;
    // An engine's on its page; empty for the UI's.
    std::wstring titleLanguage;
};
PageContent BuildPage(const std::wstring &pageId);
// The version line the app shows, a debug build's marked "d".
std::wstring VersionText();

} // namespace MacishType::Windows
