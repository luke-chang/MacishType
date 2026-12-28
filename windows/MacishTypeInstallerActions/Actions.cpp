// The custom actions the installer package calls, by the names
// MacishTypeInstallerActions.def exports. Each reads what it needs from
// CustomActionData, in the order the package sets it.

#include <windows.h>

#include <msi.h>

#include <string>
#include <string_view>
#include <vector>

#include "../Common/NotificationApp.h"
#include "../Common/SettingsNames.h"
#include "../Common/ToggleHotkeys.h"
#include "BuiltInEngines.h"
#include "ComApartment.h"
#include "Holders.h"
#include "HostTask.h"
#include "Images.h"
#include "InstallSession.h"
#include "KeyboardList.h"
#include "Shell.h"
#include "UserRecord.h"

namespace {

using namespace MacishType::Windows;

// Read back by the package as [MacishTypeTransaction].
constexpr wchar_t c_TransactionProperty[] = L"MacishTypeTransaction";

// The settings app's switch for changing engines with Ctrl+Shift, in the
// text service key of the user whose hive `user` is.
void TurnOffCtrlShiftSwitch(const InstallSession &session, HKEY user) {
    const std::wstring path = std::wstring(SettingsNames::c_RootPath) + L"\\" +
                              SettingsNames::c_TextServicePath;
    const RegistryKey service =
        RegistryKey::Open(user, path.c_str(), KEY_SET_VALUE);
    if (service &&
        service.DeleteValue(SettingsNames::c_CtrlShiftCyclesEngines) ==
            ERROR_SUCCESS) {
        session.Log(L"turned off changing engines with Ctrl+Shift");
    }
}

// The app id the host registered for its notifications, for the user whose
// hive `user` is: with the host gone it would linger in their notification
// settings.
void ForgetNotificationApp(const InstallSession &session, HKEY user) {
    const RegistryKey ids =
        RegistryKey::Open(user, NotificationApp::c_RegistrationParentPath,
                          DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE);
    if (ids && ids.DeleteTree(NotificationApp::c_AppUserModelId) ==
                   ERROR_SUCCESS) {
        session.Log(L"removed the notifications' app id");
    }
}

// The entries a removal took off the keyboard list, for its rollback.
constexpr wchar_t c_RemovedRecord[] = L"removedFromKeyboardList";

// The keyboard list's functions expect COM, as on a user interface thread.
class KeyboardListApartment {
public:
    explicit KeyboardListApartment(const InstallSession &session)
        : _apartment(COINIT_APARTMENTTHREADED) {
        if (!_apartment.Usable()) {
            session.Log(L"could not start COM for the keyboard list");
        }
    }

private:
    ComApartment _apartment;
};

// The system account's settings are the sign-in screen's.
bool RunsAsSystem() {
    return CallerSid() == L"S-1-5-18";
}

bool HasDirectory(const std::wstring &directory) {
    return !directory.empty() && directory.back() == L'\\';
}

void AskForRestartIfHeld(const InstallSession &session,
                         const std::wstring &directory, bool shellRestarts) {
    if (TextServiceHeld(session, directory, shellRestarts)) {
        session.Log(session.RequestRestart()
                        ? L"a restart finishes the installation"
                        : L"could not ask for a restart");
    }
}

// What the actions on the images are handed: the installation directory,
// ending in a backslash, and for some the transaction's token.
struct ImageArguments {
    std::wstring directory;
    std::wstring token;
};

bool ReadImageArguments(const InstallSession &session, bool withToken,
                        ImageArguments &arguments) {
    const std::vector<std::wstring> fields = session.ActionData();
    arguments.directory = fields[0];
    if (fields.size() > 1) {
        arguments.token = fields[1];
    }
    if (arguments.directory.empty() || arguments.directory.back() != L'\\' ||
        (withToken && arguments.token.empty())) {
        session.Log(L"the action was handed no directory or no token");
        return false;
    }
    return true;
}

// Nothing may leave a custom action but its result.
template <typename Action> UINT Run(MSIHANDLE install, Action action) {
    try {
        return action(InstallSession(install)) ? ERROR_SUCCESS
                                               : ERROR_INSTALL_FAILURE;
    } catch (...) {
        return ERROR_INSTALL_FAILURE;
    }
}

} // namespace

// Immediate, ahead of the actions that are handed the token.
extern "C" UINT __stdcall PrepareTransaction(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        session.SetProperty(c_TransactionProperty, NewToken());
        return true;
    });
}

extern "C" UINT __stdcall StopHosts(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        if (!ReadImageArguments(session, false, arguments)) {
            return false;
        }
        EndHosts(session, arguments.directory);
        return true;
    });
}

extern "C" UINT __stdcall MoveImagesAside(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        if (!ReadImageArguments(session, true, arguments)) {
            return false;
        }
        MoveAside(session, arguments.directory, arguments.token);
        return true;
    });
}

// Handed Installed after the token, set when this repairs the product.
extern "C" UINT __stdcall DeployImages(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        if (!ReadImageArguments(session, true, arguments)) {
            return false;
        }
        const std::vector<std::wstring> fields = session.ActionData();
        return Deploy(session, arguments.directory, arguments.token,
                      fields.size() > 2 && !fields[2].empty());
    });
}

// The rollback of MoveImagesAside and of DeployImages alike.
extern "C" UINT __stdcall RestoreImages(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        if (!ReadImageArguments(session, true, arguments)) {
            return false;
        }
        Restore(session, arguments.directory, arguments.token);
        return true;
    });
}

// Handed REMOVE after the directory, "ALL" for a removal.
extern "C" UINT __stdcall SweepImages(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        if (!ReadImageArguments(session, false, arguments)) {
            return false;
        }
        const std::vector<std::wstring> fields = session.ActionData();
        Sweep(session, arguments.directory,
              fields.size() > 1 && fields[1] == L"ALL");
        return true;
    });
}

extern "C" UINT __stdcall RegisterHostTask(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        ImageArguments arguments;
        return ReadImageArguments(session, false, arguments) &&
               RegisterTask(session, arguments.directory);
    });
}

extern "C" UINT __stdcall UnregisterHostTask(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        return UnregisterTask(session);
    });
}

// Immediate, once the installation is over. Applications that still hold
// the text service it replaced keep running that until they restart, so the
// installation is finished by a restart. Like any immediate action it runs
// as the user who started the installation, in their session, where IsOurs
// finds their shell.
extern "C" UINT __stdcall RequestRestartIfHeld(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const std::wstring directory = session.Property(L"INSTALLDIR");
        if (!HasDirectory(directory)) {
            session.Log(L"no installation directory to look in");
            return true;
        }
        // RestartUserShell runs only where the installation has its full
        // user interface, and looks again once the shell restarted.
        const bool shellRestarts =
            session.Property(L"UILevel") == L"5" &&
            Chosen(session.Property(L"RESTARTEXPLORER"));
        AskForRestartIfHeld(session, directory, shellRestarts);
        return true;
    });
}

// Immediate, in the installation's user interface: what the options page
// offers. Properties it sets: CANSETDEFAULT, EXPLORERHOLDSTIP, whatever
// the command line gave them. A choice given as
// "0" is cleared, since a check box and a condition both read any value as
// chosen, and so is RESTARTEXPLORER where the page does not offer it: the
// shell holds nothing, or cannot be restarted and RequestRestartIfHeld is
// to count it as a holder. make.ps1's install asks the same on the console
// and applies the answers as ApplyUserChoices does, from its own copy of
// these rules; its uninstall puts them back as RevertUserChoices does.
extern "C" UINT __stdcall DetectOptions(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        for (const wchar_t *choice :
             {L"ADDKEYBOARD", L"SETDEFAULTIME", L"RESTARTEXPLORER"}) {
            if (session.Property(choice) == L"0") {
                session.SetProperty(choice, L"");
            }
        }
        for (const wchar_t *detected : {L"CANSETDEFAULT", L"EXPLORERHOLDSTIP"}) {
            session.SetProperty(detected, L"");
        }
        if (CanSetDefault()) {
            session.SetProperty(L"CANSETDEFAULT", L"1");
        }
        const std::wstring directory = session.Property(L"INSTALLDIR");
        if (CanRestartShell() && HasDirectory(directory) &&
            !ShellHolders(directory, true).empty()) {
            session.SetProperty(L"EXPLORERHOLDSTIP", L"1");
        } else {
            session.SetProperty(L"RESTARTEXPLORER", L"");
        }
        return true;
    });
}

// Immediate, only where the engines' page is about to show: anywhere else a
// "0" from the command line has to reach ApplyUserChoices.
extern "C" UINT __stdcall DetectEngineChoices(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        TickEnabledEngines(session);
        return true;
    });
}

// As the user who started the installation. CustomActionData is
// ADDKEYBOARD|SETDEFAULTIME, each empty or "0" when not chosen, and then
// what ApplyEngineChoices reads, if the package has engines; the default
// takes the keyboard list. Installing as the system account, the choices are
// left alone: they are made for a user. A removal as the system account
// still cleans up after the text service there, on the sign-in screen a user
// may have copied their settings to.
extern "C" UINT __stdcall ApplyUserChoices(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const KeyboardListApartment apartment(session);
        const std::vector<std::wstring> fields = session.ActionData();
        auto chosen = [&fields](size_t index) {
            return index < fields.size() && Chosen(fields[index]);
        };
        if (RunsAsSystem()) {
            session.Log(L"choices left alone for the system account");
        } else {
            // Ahead of what puts the input method within reach: activated
            // with no engine on, it goes to alphanumeric mode and stays
            // there.
            ApplyEngineChoices(session, fields, 2);
            if (chosen(0) && AddToList(session) && chosen(1)) {
                SetDefault(session);
            }
        }
        EnableListed(session);
        return true;
    });
}

// As the user who started a removal, ahead of unregistering the text
// service: once it is unregistered, its entries no longer leave the list.
// The record is written first and replaces any earlier one, so the rollback
// puts back exactly what this takes; the default input method override is
// recorded too, since taking the entries off may clear it.
extern "C" UINT __stdcall RemoveFromKeyboardList(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const KeyboardListApartment apartment(session);
        if (!RecordDefaultForRemoval()) {
            session.Log(L"left the keyboard list alone: could not record "
                        L"the default input method");
            DeleteRecord(c_RemovedRecord);
            return true;
        }
        const std::vector<std::wstring> listed = ListedEntries();
        if (listed.empty()) {
            DeleteRecord(c_RemovedRecord);
            return true;
        }
        if (!WriteRecord(c_RemovedRecord, listed)) {
            session.Log(L"left the keyboard list alone: could not record "
                        L"what would leave it");
            DeleteRecord(c_RemovedRecord);
            return true;
        }
        RemoveEntries(session, listed);
        return true;
    });
}

// Its rollback. The entries come back at the end of their language's list.
// The record goes even when one does not come back: nothing later reads it.
extern "C" UINT __stdcall RestoreKeyboardList(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const KeyboardListApartment apartment(session);
        const std::vector<std::wstring> removed = ReadRecord(c_RemovedRecord);
        if (!removed.empty()) {
            AddBack(session, removed);
            DeleteRecord(c_RemovedRecord);
        }
        PutBackDefaultAfterRemoval(session);
        return true;
    });
}

// As the user who started a removal that went through: the default input
// method, and the hotkeys the settings app turned off to let Ctrl+Shift
// switch engines. With the chord the system's again, the settings app's
// switch for it goes off too, as the app itself turns it off then.
extern "C" UINT __stdcall RevertUserChoices(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const KeyboardListApartment apartment(session);
        DeleteRecord(c_RemovedRecord);
        RestoreDefault(session);
        if (const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE)) {
            ForgetNotificationApp(session, user.Get());
            bool restored = RestoreSystemCtrlShift(
                user.Get(), [&session](bool, std::wstring_view line) {
                    session.Log(line);
                });
            if (restored) {
                TurnOffCtrlShiftSwitch(session, user.Get());
            }
        } else {
            session.Log(L"could not open the user's registry");
        }
        return true;
    });
}

// Immediate, in the installation's user interface once the installation
// went through. RequestRestartIfHeld counted on the shell letting go of the
// text service it replaced; whatever still holds it now asks for a restart.
// The shell restarts even when something else asks for one already: the
// user chose it, and may put off the restart.
extern "C" UINT __stdcall RestartUserShell(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const std::wstring directory = session.Property(L"INSTALLDIR");
        if (!HasDirectory(directory)) {
            session.Log(L"no installation directory to look in");
            return true;
        }
        const std::vector<Holder> holders = ShellHolders(directory, false);
        if (holders.empty()) {
            session.Log(L"left the shell alone: it holds nothing to let go");
        } else {
            RestartShell(session, holders);
        }
        AskForRestartIfHeld(session, directory, false);
        return true;
    });
}
