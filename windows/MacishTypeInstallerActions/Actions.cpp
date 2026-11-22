// The custom actions the installer package calls, by the names
// MacishTypeInstallerActions.def exports. Each reads what it needs from
// CustomActionData, in the order the package sets it.

#include <windows.h>

#include <msi.h>

#include <string>
#include <vector>

#include "HostTask.h"
#include "Images.h"
#include "InstallSession.h"
#include "KeyboardList.h"

namespace {

using namespace MacishType::Windows;

// Read back by the package as [MacishTypeTransaction].
constexpr wchar_t c_TransactionProperty[] = L"MacishTypeTransaction";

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
// installation is finished by a restart.
extern "C" UINT __stdcall RequestRestartIfHeld(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        const std::wstring directory = session.Property(L"INSTALLDIR");
        if (directory.empty() || directory.back() != L'\\') {
            session.Log(L"no installation directory to look in");
            return true;
        }
        if (TextServiceHeld(session, directory)) {
            session.Log(session.RequestRestart()
                            ? L"a restart finishes the installation"
                            : L"could not ask for a restart");
        }
        return true;
    });
}

// Runs as the user who started the installation.
extern "C" UINT __stdcall EnableListedKeyboard(MSIHANDLE install) {
    return Run(install, [](const InstallSession &session) {
        EnableListed(session);
        return true;
    });
}
