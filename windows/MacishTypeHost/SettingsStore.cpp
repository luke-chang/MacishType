#include "SettingsStore.h"

#include <set>
#include <utility>

#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"
#include "JavaScriptEngine/EngineId.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

namespace {

// An engine's key, below the root.
std::wstring EngineKeyPath(std::wstring_view id) {
    return std::wstring(Names::c_EnginesPath) + L'\\' + std::wstring(id);
}

std::wstring FullPath(const std::wstring &path) {
    return std::wstring(Names::c_RootPath) + L'\\' + path;
}

// How the log names a value: `where` is its key's path below the root,
// empty for the root itself.
std::string ValueLabel(const std::wstring &where, const wchar_t *name) {
    return Narrow(where.empty() ? name : where + L'\\' + name);
}

// The values the previous snapshot read ignored, and the read under way's:
// each is logged by the read that first finds it, so the rereads the host's
// own writes wake repeat nothing. One thread reads snapshots: the host's
// loop thread, the settings app's UI thread.
std::set<std::string> g_ignoredBefore;
std::set<std::string> g_ignored;

// `what` names the value and why it is ignored.
void ReportIgnored(std::string what) {
    if (!g_ignoredBefore.contains(what)) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << what;
    }
    g_ignored.insert(std::move(what));
}

// Reports what is ignored in the key at `where`.
IgnoredSetting Reporter(std::wstring where) {
    return [where = std::move(where)](const wchar_t *name,
                                      const std::string &problem) {
        ReportIgnored(ValueLabel(where, name) + problem);
    };
}

// A REG_DWORD in the font size range; the default for anything else.
int ReadFontSize(const RegistryKey &key, const IgnoredSetting &report) {
    return static_cast<int>(
        ReadDwordInRange(key, Names::c_CandidateWindowFontSize,
                         Names::c_CandidateWindowFontSizeMin,
                         Names::c_CandidateWindowFontSizeMax, report)
            .value_or(Names::c_CandidateWindowFontSizeDefault));
}

// A REG_SZ in UTF-8; empty for anything else.
std::string ReadString(const RegistryKey &key, const wchar_t *name,
                       const IgnoredSetting &report) {
    std::optional<std::wstring> value = ReadStringValue(key, name, report);
    return value ? Narrow(*value) : std::string();
}

std::optional<AssociatedSelectionKeys>
ReadAssociatedKeys(const RegistryKey &root, const IgnoredSetting &report) {
    const wchar_t *name = Names::c_AssociatedModeSelectionKeys;
    std::string stored = ReadString(root, name, report);
    if (stored.empty()) {
        return std::nullopt;
    }
    std::optional<AssociatedSelectionKeys> setting =
        parseAssociatedSelectionKeys(stored);
    if (!setting) {
        ReportIgnored(ValueLabel({}, name) + " = " + stored);
    }
    return setting;
}

// Why the text service key last failed to open, logged once until it
// changes: every snapshot reads it.
LSTATUS g_textServiceKeyError = ERROR_SUCCESS;

// Read the way the TIP reads it, every value it would ignore reported. A
// key that cannot be read leaves the defaults rather than failing the
// snapshot, as the TIP does.
TextServiceSettings ReadTextService(const RegistryKey &root) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Open(root.Get(), Names::c_TextServicePath,
                                        KEY_READ, &status);
    LSTATUS before = std::exchange(
        g_textServiceKeyError, key ? ERROR_SUCCESS : status);
    if (!key) {
        if (status != ERROR_FILE_NOT_FOUND && status != before) {
            MACISHTYPE_ERROR() << "cannot read the text service key, error "
                               << status;
        }
        return {};
    }
    return ReadTextServiceSettings(key, Reporter(Names::c_TextServicePath));
}

std::vector<std::wstring> ReadEngineOrder(const RegistryKey &root) {
    std::optional<std::vector<std::wstring>> ids =
        root.ReadMultiString(Names::c_EngineOrder);
    if (!ids && root.HasValue(Names::c_EngineOrder)) {
        ReportIgnored(ValueLabel({}, Names::c_EngineOrder) +
                      ", not a REG_MULTI_SZ");
    }
    return ids.value_or(std::vector<std::wstring>());
}

// Hands `visit` every engine key, by name; false when a key that exists
// cannot be read, which says nothing about the values in it. No engines key
// visits nothing.
bool ForEachEngineKey(
    const std::function<void(const std::wstring &id, const RegistryKey &key)>
        &visit) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey enginesKey = RegistryKey::Open(
        HKEY_CURRENT_USER, FullPath(Names::c_EnginesPath).c_str(), KEY_READ,
        &status);
    if (!enginesKey) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        MACISHTYPE_ERROR() << "cannot read the engines key, error " << status;
        return false;
    }
    for (const std::wstring &id : enginesKey.SubkeyNames()) {
        RegistryKey engine = RegistryKey::Open(enginesKey.Get(), id.c_str(),
                                               KEY_READ, &status);
        if (!engine) {
            // One deleted after the listing is simply gone.
            if (status == ERROR_FILE_NOT_FOUND) {
                continue;
            }
            MACISHTYPE_ERROR() << "cannot read engine key " << Narrow(id)
                               << ", error " << status;
            return false;
        }
        visit(id, engine);
    }
    return true;
}

// nullopt when a key that exists cannot be read: that says nothing about
// the engines' settings, and taking it as none would put every engine back
// to its default.
std::optional<std::vector<std::pair<std::wstring, EngineUserSettings>>>
ReadEngineSettings() {
    std::vector<std::pair<std::wstring, EngineUserSettings>> engines;
    bool read = ForEachEngineKey([&engines](const std::wstring &id,
                                            const RegistryKey &engine) {
        IgnoredSetting report = Reporter(EngineKeyPath(id));
        EngineUserSettings settings;
        settings.enabled = ReadBool(engine, Names::c_Enabled, report);
        settings.enableAssociatedMode =
            ReadBool(engine, Names::c_EnableAssociatedMode, report);
        settings.candidateWindowFontSize = ReadFontSize(engine, report);
        settings.manifestSettingsJson =
            ReadString(engine, Names::c_ManifestSettings, report);
        // A key that sets nothing but defaults, or holds only what the host
        // writes, adds no record.
        if (settings != EngineUserSettings()) {
            engines.emplace_back(id, std::move(settings));
        }
    });
    if (!read) {
        return std::nullopt;
    }
    return engines;
}

std::optional<SettingsSnapshot> ReadSnapshot() {
    SettingsSnapshot settings;
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey root = RegistryKey::Open(HKEY_CURRENT_USER, Names::c_RootPath,
                                         KEY_READ, &status);
    if (!root) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return settings;
        }
        MACISHTYPE_ERROR() << "cannot read the settings key, error "
                           << status;
        return std::nullopt;
    }
    IgnoredSetting report = Reporter({});
    settings.engineAlertSounds =
        ReadBool(root, Names::c_EngineAlertSounds, report)
            .value_or(settings.engineAlertSounds);
    settings.autoReloadOnEngineModified =
        ReadBool(root, Names::c_AutoReloadOnEngineModified, report)
            .value_or(settings.autoReloadOnEngineModified);
    settings.notifyOnEngineModified =
        ReadBool(root, Names::c_NotifyOnEngineModified, report)
            .value_or(settings.notifyOnEngineModified);
    settings.associatedModeSelectionKeys =
        ReadAssociatedKeys(root, report)
            .value_or(settings.associatedModeSelectionKeys);
    settings.engineOrder = ReadEngineOrder(root);
    settings.textService = ReadTextService(root);
    std::optional<std::vector<std::pair<std::wstring, EngineUserSettings>>>
        engines = ReadEngineSettings();
    if (!engines) {
        return std::nullopt;
    }
    settings.engines = std::move(*engines);
    return settings;
}

void ReportForgetFailure(const std::wstring &id, LSTATUS status) {
    MACISHTYPE_ERROR() << "cannot delete the settings of " << Narrow(id)
                       << ", error " << status;
}

// Deletes engine `id`'s key; whether there was one to delete.
bool DeleteEngineKey(const std::wstring &id) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey engines = RegistryKey::Open(
        HKEY_CURRENT_USER, FullPath(Names::c_EnginesPath).c_str(),
        DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE, &status);
    if (engines) {
        status = engines.DeleteTree(id.c_str());
    }
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        ReportForgetFailure(id, status);
    }
    return status == ERROR_SUCCESS;
}

// Takes engine `id` out of the list of engine ids `name` in the key at
// `path`; whether it was there. A list that cannot be read has nothing to
// take out.
bool DropFromIdList(const std::wstring &path, const wchar_t *name,
                    const std::wstring &id) {
    bool dropped = false;
    LSTATUS status = EditEngineIdList(
        path, name, UnreadableList::Keep, [&](std::vector<std::wstring> &ids) {
            dropped = EraseEngineId(ids, id) > 0;
            return dropped;
        });
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND &&
        status != ERROR_INVALID_DATA) {
        ReportForgetFailure(id, status);
    }
    return dropped && status == ERROR_SUCCESS;
}

} // namespace

size_t EraseEngineId(std::vector<std::wstring> &ids, std::wstring_view id) {
    return std::erase_if(ids, [id](const std::wstring &entry) {
        return SameIgnoringCase(entry, id);
    });
}

LSTATUS EditEngineIdList(
    const std::wstring &path, const wchar_t *name, UnreadableList unreadable,
    const std::function<bool(std::vector<std::wstring> &)> &edit) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Open(HKEY_CURRENT_USER, path.c_str(),
                                        KEY_QUERY_VALUE | KEY_SET_VALUE,
                                        &status);
    if (!key) {
        return status;
    }
    std::vector<std::wstring> ids;
    if (std::optional<std::vector<std::wstring>> stored =
            key.ReadMultiString(name)) {
        ids = std::move(*stored);
    } else {
        DWORD type = REG_NONE;
        LSTATUS query = RegGetValueW(key.Get(), nullptr, name, RRF_RT_ANY,
                                     &type, nullptr, nullptr);
        if (query != ERROR_FILE_NOT_FOUND) {
            if (unreadable == UnreadableList::Keep || query != ERROR_SUCCESS ||
                type == REG_MULTI_SZ) {
                return ERROR_INVALID_DATA;
            }
            // Only MacishType writes these lists.
            MACISHTYPE_FAULT() << "replacing " << Narrow(name)
                               << ", a value of type " << type;
        }
    }
    if (!edit(ids)) {
        return ERROR_SUCCESS;
    }
    return ids.empty() ? key.DeleteValue(name) : key.WriteMultiString(name, ids);
}

const EngineUserSettings &
SettingsSnapshot::Engine(std::wstring_view id) const {
    static const EngineUserSettings c_Defaults;
    for (const auto &[name, settings] : engines) {
        if (SameIgnoringCase(name, id)) {
            return settings;
        }
    }
    return c_Defaults;
}

bool SettingsSnapshot::EngineEnabled(std::wstring_view id) const {
    return Engine(id).enabled.value_or(EngineEnabledByDefault(id));
}

std::wstring EngineKeyFullPath(std::wstring_view id) {
    return FullPath(EngineKeyPath(id));
}

std::optional<SettingsSnapshot> ReadSettingsSnapshot() {
    std::optional<SettingsSnapshot> settings = ReadSnapshot();
    // A read that stopped partway never reached some values, which says
    // nothing about whether they are still wrong.
    if (!settings) {
        g_ignored.merge(g_ignoredBefore);
    }
    g_ignoredBefore = std::exchange(g_ignored, {});
    return settings;
}

std::optional<std::map<std::string, bool>>
ReadManifestMenu(std::wstring_view engineId) {
    std::map<std::string, bool> values;
    std::wstring where = EngineKeyPath(engineId);
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Open(
        HKEY_CURRENT_USER, FullPath(where).c_str(), KEY_READ, &status);
    if (!key) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return values;
        }
        MACISHTYPE_ERROR() << "cannot read engine key " << Narrow(where)
                           << ", error " << status;
        return std::nullopt;
    }
    // Only the host writes it, so anything wrong in it is a fault.
    std::optional<std::wstring> stored = key.ReadString(Names::c_ManifestMenu);
    if (!stored) {
        if (key.HasValue(Names::c_ManifestMenu)) {
            MACISHTYPE_FAULT() << "settings: ignoring "
                               << ValueLabel(where, Names::c_ManifestMenu)
                               << ", not a REG_SZ";
        }
        return values;
    }
    JsonValue parsed;
    if (!ParseJson(Narrow(*stored), &parsed) || !parsed.IsObject()) {
        MACISHTYPE_FAULT() << "settings: ignoring "
                           << ValueLabel(where, Names::c_ManifestMenu)
                           << ", not a JSON object";
        return values;
    }
    for (const auto &[name, value] : parsed.fields) {
        if (value.type == JsonValue::Type::Boolean) {
            values.insert_or_assign(name, value.boolean);
        } else {
            MACISHTYPE_FAULT() << "settings: ignoring "
                               << ValueLabel(where, Names::c_ManifestMenu)
                               << " entry " << name << ", not a boolean";
        }
    }
    return values;
}

void WriteManifestMenu(
    std::wstring_view engineId,
    const std::vector<std::pair<std::string, bool>> &values) {
    std::string json = "{";
    for (const auto &[name, value] : values) {
        if (json.size() > 1) {
            json += ',';
        }
        json += '"';
        AppendJsonEscaped(json, name);
        json += "\":";
        json += value ? "true" : "false";
    }
    json += '}';
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Create(
        HKEY_CURRENT_USER, FullPath(EngineKeyPath(engineId)).c_str(),
        KEY_SET_VALUE, &status);
    if (key) {
        status = key.WriteString(Names::c_ManifestMenu, Widen(json));
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot store the menu values of "
                           << Narrow(engineId) << ", error " << status;
    }
}

std::optional<std::vector<std::wstring>> ReadSimplifiedOutputEngines() {
    std::vector<std::wstring> ids;
    // Only the host writes it: a damaged value reads as off, unreported, as
    // fullwidthEngines does.
    bool read = ForEachEngineKey(
        [&ids](const std::wstring &id, const RegistryKey &engine) {
            if (ReadBool(engine, Names::c_OutputToSimplified, {})
                    .value_or(false)) {
                ids.push_back(id);
            }
        });
    if (!read) {
        return std::nullopt;
    }
    return ids;
}

namespace {

// Writes value `name` under engine `id`'s key, deleting it when it is the
// default, which makes no key just to hold nothing. False when that failed,
// which is logged.
bool WriteEngineDword(std::wstring_view id, const wchar_t *name, DWORD value,
                      DWORD defaultValue) {
    std::wstring path = EngineKeyFullPath(id);
    LSTATUS status = ERROR_SUCCESS;
    if (value != defaultValue) {
        RegistryKey key = RegistryKey::Create(HKEY_CURRENT_USER, path.c_str(),
                                              KEY_SET_VALUE, &status);
        if (key) {
            status = key.WriteDword(name, value);
        }
    } else {
        RegistryKey key = RegistryKey::Open(HKEY_CURRENT_USER, path.c_str(),
                                            KEY_SET_VALUE, &status);
        if (key) {
            status = key.DeleteValue(name);
        } else if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot write " << Narrow(id) << '\\'
                           << Narrow(name) << ", error " << status;
        return false;
    }
    return true;
}

} // namespace

bool WriteSimplifiedOutput(std::wstring_view id, bool on) {
    return WriteEngineDword(id, Names::c_OutputToSimplified, on, false);
}

bool WriteEngineEnabled(std::wstring_view id, bool enabled) {
    return WriteEngineDword(id, Names::c_Enabled, enabled,
                            EngineEnabledByDefault(id));
}

std::string ReadLastUsedEngine() {
    RegistryKey root =
        RegistryKey::Open(HKEY_CURRENT_USER, Names::c_RootPath, KEY_READ);
    return root ? ReadString(root, Names::c_LastUsedEngine, {}) : std::string();
}

namespace {

// Why storing the last used engine, or its state, last failed, logged once
// until it changes: a failed write is tried again with every key.
LSTATUS g_lastUsedEngineError = ERROR_SUCCESS;
LSTATUS g_lastUsedEngineStateError = ERROR_SUCCESS;

} // namespace

bool WriteLastUsedEngine(std::string_view id) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey root = RegistryKey::Create(
        HKEY_CURRENT_USER, Names::c_RootPath, KEY_SET_VALUE, &status);
    if (root) {
        status = root.WriteString(Names::c_LastUsedEngine, Widen(id));
    }
    LSTATUS before = std::exchange(g_lastUsedEngineError, status);
    if (status != ERROR_SUCCESS && status != before) {
        MACISHTYPE_ERROR() << "cannot store the last used engine, error "
                           << status;
    }
    return status == ERROR_SUCCESS;
}

// Written as engines change while the user types: the key is made, with its
// grant to sandboxes, only when it is missing.
bool WriteLastUsedEngineState(std::string_view state) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key =
        RegistryKey::Open(HKEY_CURRENT_USER, TextServiceKeyPath().c_str(),
                          KEY_SET_VALUE, &status);
    if (!key && status == ERROR_FILE_NOT_FOUND) {
        EnsureTextServiceKey();
        key = RegistryKey::Open(HKEY_CURRENT_USER,
                                TextServiceKeyPath().c_str(), KEY_SET_VALUE,
                                &status);
    }
    if (key) {
        status = key.WriteString(Names::c_LastUsedEngineState, Widen(state));
    }
    LSTATUS before = std::exchange(g_lastUsedEngineStateError, status);
    if (status != ERROR_SUCCESS && status != before) {
        MACISHTYPE_ERROR() << "cannot store the last used engine's state, "
                           << "error " << status;
    }
    return status == ERROR_SUCCESS;
}

void ForgetEngineSettings(std::wstring_view id) {
    std::wstring name(id);
    bool deleted = DeleteEngineKey(name);
    bool dropped =
        DropFromIdList(Names::c_RootPath, Names::c_EngineOrder, name);
    bool droppedFullwidth = DropFromIdList(
        TextServiceKeyPath(), Names::c_FullwidthEngines, name);
    if (deleted || dropped || droppedFullwidth) {
        MACISHTYPE_NOTICE() << Narrow(id)
                            << ": settings deleted with its folder";
    }
}

std::vector<std::wstring> EngineIdsInSettings() {
    RegistryKey root = RegistryKey::Open(HKEY_CURRENT_USER, Names::c_RootPath,
                                         KEY_READ);
    if (!root) {
        return {};
    }
    std::vector<std::wstring> ids;
    if (RegistryKey engines =
            RegistryKey::Open(root.Get(), Names::c_EnginesPath, KEY_READ)) {
        ids = engines.SubkeyNames();
    }
    if (std::optional<std::vector<std::wstring>> order =
            root.ReadMultiString(Names::c_EngineOrder)) {
        ids.insert(ids.end(), order->begin(), order->end());
    }
    std::vector<std::wstring> fullwidth = ReadFullwidthState().engines;
    ids.insert(ids.end(), fullwidth.begin(), fullwidth.end());
    return ids;
}

std::optional<ReloadRequests> ReadReloadRequests() {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Open(
        HKEY_CURRENT_USER, FullPath(Names::c_RequestsPath).c_str(),
        KEY_QUERY_VALUE, &status);
    if (!key) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return ReloadRequests();
        }
        MACISHTYPE_ERROR() << "cannot read the reload requests, error "
                           << status;
        return std::nullopt;
    }
    std::optional<ReloadRequests> counters = key.QwordValues(&status);
    if (!counters) {
        MACISHTYPE_ERROR() << "cannot list the reload requests, error "
                           << status;
    }
    return counters;
}

} // namespace MacishType::Windows
