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

#include "../MacishTypeUI/Core/Uia.h"
#include "../MacishTypeUI/Core/Widget.h"
#include "../MacishTypeUI/Core/Window.h"
#include "../MacishTypeUI/Look/Theme.h"
#include "../MacishTypeUI/Platform/Canvas.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "EngineModel.h"
#include "Resource.h"

namespace MacishType::Windows {

class NavigationPane;
class NavigationView;

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------- model

// Text with an engine's name in it, the name in the engine's language.
struct EngineText {
    std::wstring text;
    LanguageRun nameRun;
};
// The engine's name, marked when it is turned off.
EngineText DisplayName(const Engine &engine);
// The engine's place in Engines(), or -1.
int EngineIndex(const std::wstring &engineId);

// ---------------------------------------------------------------- the app

struct Options {
    // --page=ID: the page shown first.
    std::wstring page = L"general";
    // Debug builds only, for automated checks: --multi skips the
    // single-instance check, so a check does not land in a window someone
    // is using; --host-states=PATH shows an engineStates reply instead of
    // asking the host.
    bool multi = false;
    std::wstring hostStates;
};

struct App {
    Options options;
    std::wstring pageId;
    // The settings window.
    Window *window = nullptr;
    // Whether Windows lets the host's notifications through, as last asked:
    // the user can turn them off for MacishType or for every app, and a
    // policy too, all in the Windows settings.
    bool notificationsAllowed = true;

    // The window's root, the navigation pane and the page shown; null
    // before there are any.
    NavigationView *Navigation() const;
    NavigationPane *Pane() const;
    Widget *Page() const;
};

App &TheApp();

// Main.cpp
// The app icon on the thread's current device.
ID2D1Bitmap *AppIcon();
void ShowPage(const std::wstring &pageId);
void RebuildPane();
// After the app wrote a setting: the settings are read again, and a failed
// write has the pane and page built again from what the registry holds,
// once the control that wrote has returned.
void SettingsWritten(bool written);

// Pages.cpp
void MoveEngine(const std::wstring &engineId, int to);
void RefreshPage();
std::unique_ptr<NavigationPane> BuildPane();
struct PageContent {
    std::unique_ptr<Widget> root;
    std::wstring title;
    // An engine's on its page; empty for the UI's.
    std::wstring titleLanguage;
};
PageContent BuildPage(const std::wstring &pageId);
// The version line the app shows, a debug build's marked "d".
std::wstring VersionText();

// EnginePage.cpp
// The engine's settings, writing what the user changes.
std::unique_ptr<Widget> BuildEnginePage(const Engine &engine);

} // namespace MacishType::Windows
