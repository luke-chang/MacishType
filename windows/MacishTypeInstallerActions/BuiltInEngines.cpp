#include "BuiltInEngines.h"

#include <optional>
#include <string_view>
#include <utility>

#include "../Common/RegistryKey.h"
#include "../Common/SettingsNames.h"
#include "../Common/SettingsValues.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineId.h"
#include "UserRecord.h"

namespace MacishType::Windows {

namespace {

// <folder>=<value>; nullopt for a field that is not that.
std::optional<std::pair<std::wstring, std::wstring>>
SplitChoice(const std::wstring &field) {
    const size_t equals = field.find(L'=');
    if (equals == std::wstring::npos || equals == 0) {
        return std::nullopt;
    }
    return std::pair(field.substr(0, equals), field.substr(equals + 1));
}

std::wstring EngineId(const std::wstring &folder) {
    return Widen(JsEngineIdOf(EngineLayer::BuiltIn, Narrow(folder)));
}

std::wstring EngineKeyPath(const std::wstring &id) {
    return std::wstring(SettingsNames::c_RootPath) + L"\\" +
           SettingsNames::c_EnginesPath + L"\\" + id;
}

bool EngineOn(HKEY user, const std::wstring &folder) {
    const std::wstring id = EngineId(folder);
    const RegistryKey engine =
        RegistryKey::Open(user, EngineKeyPath(id).c_str(), KEY_READ);
    return ReadBool(engine, SettingsNames::c_Enabled, {})
        .value_or(EngineEnabledByDefault(id));
}

LSTATUS TurnEngine(HKEY user, const std::wstring &folder, bool on) {
    const std::wstring id = EngineId(folder);
    return WriteDwordUnlessDefault(user, EngineKeyPath(id),
                                   SettingsNames::c_Enabled, on,
                                   EngineEnabledByDefault(id));
}

} // namespace

void TickEnabledEngines(const InstallSession &session) {
    const RegistryKey user = CurrentUserHive(KEY_READ);
    for (const std::wstring &field :
         session.PropertyFields(L"BuiltInEngineProperties")) {
        const auto choice = SplitChoice(field);
        if (!choice) {
            continue;
        }
        const auto &[folder, property] = *choice;
        const std::wstring given = session.Property(property.c_str());
        if (given == L"0") {
            session.SetProperty(property.c_str(), L"");
        } else if (given.empty() && user && EngineOn(user.Get(), folder)) {
            session.SetProperty(property.c_str(), L"1");
        }
    }
}

void ApplyEngineChoices(const InstallSession &session,
                        const std::vector<std::wstring> &fields, size_t first) {
    if (first >= fields.size()) {
        return;
    }
    const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE);
    if (!user) {
        session.Log(L"could not open the user's registry");
        return;
    }
    const bool asked = Chosen(fields[first]);
    // On before off: a host that reads the settings in between, with every
    // engine off, would leave the thread typing in alphanumeric mode.
    for (const bool on : {true, false}) {
        for (size_t i = first + 1; i < fields.size(); i++) {
            const auto choice = SplitChoice(fields[i]);
            if (!choice || (choice->second.empty() && !asked) ||
                Chosen(choice->second) != on) {
                continue;
            }
            const LSTATUS status = TurnEngine(user.Get(), choice->first, on);
            if (status == ERROR_SUCCESS) {
                session.Log(choice->first + (on ? L" is on" : L" is off"));
            } else {
                session.Log(L"could not turn " + choice->first +
                            (on ? L" on: " : L" off: ") +
                            ErrorText(static_cast<DWORD>(status)));
            }
        }
    }
}

} // namespace MacishType::Windows
