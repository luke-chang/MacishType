#include "Harness.h"

#include <shellapi.h>

#include <cstdio>
#include <string_view>

#include "../MacishTypeUI/Controls/ComboBox.h"
#include "../MacishTypeUI/Controls/GlyphButton.h"
#include "../MacishTypeUI/Controls/ReorderList.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Controls/ToggleSwitch.h"
#include "App.h"

namespace MacishType::Windows {

Harness &TheHarness() {
    static Harness harness;
    return harness;
}

void ReadHarness() {
    Harness &harness = TheHarness();
    int count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; i++) {
        std::wstring_view argument = arguments[i];
        auto take = [&](std::wstring_view name, std::wstring &target) {
            if (!argument.starts_with(name)) {
                return false;
            }
            target = argument.substr(name.size());
            return true;
        };
        std::wstring size;
        if (take(L"--timing=", harness.timingPath) ||
            take(L"--theme=", harness.theme) ||
            take(L"--demo=", harness.demo) ||
            take(L"--uilang=", harness.uiLanguage) ||
            take(L"--host-states=", harness.hostStates)) {
            continue;
        }
        if (take(L"--size=", size)) {
            SIZE parsed{};
            if (swscanf_s(size.c_str(), L"%ld,%ld", &parsed.cx, &parsed.cy) ==
                2) {
                harness.size = parsed;
            }
        } else if (argument == L"--blank") {
            harness.blank = true;
        } else if (argument == L"--no-mica") {
            harness.noMica = true;
        } else if (argument == L"--topmost") {
            harness.topmost = true;
        } else if (argument == L"--multi") {
            harness.multi = true;
        }
    }
    LocalFree(arguments);
    if (!harness.uiLanguage.empty()) {
        // A list of one, ending in an empty name.
        std::wstring languages = harness.uiLanguage + L'\0';
        ULONG set = 0;
        SetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, languages.c_str(),
                                      &set);
    }
}

void NoteFramePainted(double milliseconds) {
    static bool written = false;
    const std::wstring &path = TheHarness().timingPath;
    if (written || path.empty()) {
        return;
    }
    written = true;
    FILE *file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"w") == 0 && file != nullptr) {
        fprintf(file, "outcome=painted painted=%.1f\n", milliseconds);
        fclose(file);
    }
}

void RunDemo() {
    const std::wstring &demo = TheHarness().demo;
    Widget *page = TheApp().Page();
    if (demo == L"combo") {
        if (auto *combo = FindFirst<ComboBox>(page)) {
            combo->Activate();
        }
    } else if (demo == L"menu") {
        if (auto *button = FindFirst<GlyphButton>(page)) {
            button->Activate();
        }
    } else if (demo == L"focus") {
        TheApp().window->SetFocusWidget(FindFirst<ToggleSwitch>(page), true);
    } else if (demo == L"scroll") {
        ScrollToEnd();
    } else if (demo == L"text") {
        TheApp().window->SetFocusWidget(FindFirst<TextBox>(page), true);
    } else if (demo == L"drag-first" || demo == L"drag-last") {
        auto *list = FindFirst<ReorderList>(page);
        if (list != nullptr && list->children.size() > 2) {
            bool toTop = demo == L"drag-first";
            auto *row =
                static_cast<ReorderItem *>(list->children[toTop ? 1 : 0].get());
            D2D1_POINT_2F grab =
                D2D1::Point2F(row->bounds.left + 100,
                              (row->bounds.top + row->bounds.bottom) / 2);
            list->BeginDrag(row, grab);
            list->Drag(
                D2D1::Point2F(grab.x, toTop ? grab.y - 1000 : grab.y + 1000));
            list->EndDrag();
        }
    } else if (demo == L"drag") {
        auto *list = FindFirst<ReorderList>(page);
        if (list != nullptr && list->children.size() > 2) {
            auto *row = static_cast<ReorderItem *>(list->children[2].get());
            D2D1_POINT_2F grab =
                D2D1::Point2F(row->bounds.left + 100,
                              (row->bounds.top + row->bounds.bottom) / 2);
            list->BeginDrag(row, grab);
            list->Drag(D2D1::Point2F(grab.x, grab.y - 50));
        }
    }
}

} // namespace MacishType::Windows
