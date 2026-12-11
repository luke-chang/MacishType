#include "EngineNotices.h"

#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <filesystem>
#include <fstream>
#include <utility>

#include "MacishType/TableFile.h"

#include "../Common/Log.h"
#include "../Common/NotificationApp.h"
#include "../Common/RegistryKey.h"
#include "../Common/SettingsValues.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "EngineNoticeStrings.h"
#include "JavaScriptEngine/EngineDiscovery.h"
#include "JavaScriptEngine/EngineId.h"
#include "Resource.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

namespace {

using winrt::Windows::Data::Xml::Dom::XmlDocument;
using winrt::Windows::Data::Xml::Dom::XmlElement;
using winrt::Windows::Foundation::IInspectable;
using winrt::Windows::UI::Notifications::ToastActivatedEventArgs;
using winrt::Windows::UI::Notifications::ToastFailedEventArgs;
using winrt::Windows::UI::Notifications::ToastNotification;
using winrt::Windows::UI::Notifications::ToastNotificationManager;

constexpr wchar_t c_Group[] = L"engines";
constexpr wchar_t c_DisplayName[] = L"MacishType";
constexpr wchar_t c_IconUri[] = L"IconUri";
// What a notification fails with while the user has them turned off.
constexpr HRESULT c_TurnedOff = static_cast<HRESULT>(0x803E0111);

// A press's activation arguments: the button's, or the launch attribute's.
// The engine is the notification's own, which the handler knows.
constexpr NamedChoice<EngineNoticeAction> c_ActionNames[] = {
    {EngineNoticeAction::Open, L"open"},
    {EngineNoticeAction::Enable, L"enable"},
    {EngineNoticeAction::Reload, L"reload"},
};

const char *KindName(EngineNoticeKind kind) {
    switch (kind) {
    case EngineNoticeKind::Added:
        return "added";
    case EngineNoticeKind::Updated:
        return "updated";
    case EngineNoticeKind::UpdateWaits:
        return "update-waits";
    case EngineNoticeKind::LoadFailed:
        return "load-failed";
    case EngineNoticeKind::Removed:
        return "removed";
    }
    return "?";
}

// Writes value `name` as `value` unless it holds that already.
LSTATUS KeepString(const RegistryKey &key, const wchar_t *name,
                   const std::wstring &value) {
    return key.ReadString(name) == value ? ERROR_SUCCESS
                                         : key.WriteString(name, value);
}

// The 64-pixel image of the host's own icon, which the resource holds as a
// PNG file; empty when it has none.
std::string_view IconImage() {
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC group =
        FindResourceW(module, MAKEINTRESOURCEW(IDI_APPICON), RT_GROUP_ICON);
    HGLOBAL directory = group ? LoadResource(module, group) : nullptr;
    int id = directory ? LookupIconIdFromDirectoryEx(
                             static_cast<BYTE *>(LockResource(directory)),
                             TRUE, 64, 64, LR_DEFAULTCOLOR)
                       : 0;
    HRSRC image = id != 0 ? FindResourceW(module, MAKEINTRESOURCEW(id), RT_ICON)
                          : nullptr;
    HGLOBAL data = image ? LoadResource(module, image) : nullptr;
    if (data == nullptr) {
        return {};
    }
    std::string_view bytes(static_cast<const char *>(LockResource(data)),
                           SizeofResource(module, image));
    constexpr std::string_view c_PngSignature = "\x89PNG\r\n\x1a\n";
    return bytes.starts_with(c_PngSignature) ? bytes : std::string_view();
}

// Puts `bytes` in file `path`, whole or not at all.
bool WriteWhole(const std::filesystem::path &path, std::string_view bytes) {
    std::filesystem::path partial = path;
    partial += L".partial";
    {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!file.flush()) {
            return false;
        }
    }
    return MoveFileExW(partial.c_str(), path.c_str(),
                       MOVEFILE_REPLACE_EXISTING) != FALSE;
}

// Windows wants an image file: it shows nothing for an executable. It keeps
// showing the image it read while the app has notifications, so a new image
// shows only once Start takes them back; the value is written again along
// with it.
LSTATUS RegisterIcon(const RegistryKey &key) {
    std::string_view image = IconImage();
    std::filesystem::path folder = LocalDataFolder();
    if (image.empty() || folder.empty()) {
        MACISHTYPE_ERROR() << "notifications go out without an icon";
        return key.DeleteValue(c_IconUri);
    }
    std::filesystem::path path = folder / L"AppIcon.png";
    if (MacishType::readFileBytes(path) == image) {
        return KeepString(key, c_IconUri, path.wstring());
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (!WriteWhole(path, image)) {
        MACISHTYPE_ERROR() << "cannot write the notification icon, error "
                           << GetLastError();
        return key.DeleteValue(c_IconUri);
    }
    MACISHTYPE_INFO() << "notification icon written";
    return key.WriteString(c_IconUri, path.wstring());
}

void Register() {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key = RegistryKey::Create(
        HKEY_CURRENT_USER, NotificationApp::c_RegistrationPath,
        KEY_QUERY_VALUE | KEY_SET_VALUE, &status);
    if (key) {
        status = KeepString(key, L"DisplayName", c_DisplayName);
    }
    if (status == ERROR_SUCCESS) {
        status = RegisterIcon(key);
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot register for notifications, error "
                           << status;
    }
}

// What taking back every notification failed with; S_OK when it did not.
HRESULT ClearHistory() {
    try {
        ToastNotificationManager::History().Clear(
            NotificationApp::c_AppUserModelId);
    } catch (const winrt::hresult_error &error) {
        return error.code();
    }
    return S_OK;
}

// The last part of `path`, as a notification names a file.
std::wstring FileName(const std::string &path) {
    std::wstring name =
        std::filesystem::path(Widen(path)).filename().wstring();
    return name.empty() ? Widen(path) : name;
}

bool IsUserEngine(const std::string &id) {
    std::wstring wideId = Widen(id);
    std::optional<JsEngineRef> engine = ParseJsEngineId(wideId);
    return engine && engine->layer == EngineLayer::User;
}

std::wstring Title(unsigned int format, const std::string &name) {
    return FormatString(LoadResourceString(format), Widen(name));
}

} // namespace

EngineNotices::EngineNotices(EventLoop *loop, const SettingsSnapshot *settings,
                             Hooks hooks)
    : _loop(loop), _settings(settings), _hooks(std::move(hooks)) {}

void EngineNotices::Start() {
    if (!TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, void *context) {
                static_cast<EngineNotices *>(context)->Prepare();
            },
            this, nullptr)) {
        MACISHTYPE_ERROR() << "cannot prepare the notifications off the "
                              "loop, error "
                           << GetLastError();
        Prepare();
    }
}

// A thread-pool thread, then the loop.
void EngineNotices::Prepare() {
    Register();
    HRESULT cleared = ClearHistory();
    _loop->Post([this, cleared] {
        if (FAILED(cleared)) {
            Report("taking back the notifications", cleared);
        }
        _prepared = true;
        for (std::function<void()> &work : std::exchange(_waiting, {})) {
            work();
        }
    });
}

void EngineNotices::Added(const std::string &id, const std::string &name) {
    Later([this, id, name] {
        bool enabled = _settings->EngineEnabled(Widen(id));
        Post(id, EngineNoticeKind::Added, Title(IDS_NOTICE_ADDED_TITLE, name),
             LoadResourceString(enabled ? IDS_NOTICE_ADDED_ON
                                        : IDS_NOTICE_ADDED_OFF));
    });
}

void EngineNotices::Updated(const std::string &id, const std::string &name,
                            const std::string &file, bool waits) {
    Later([this, id, name, file, waits] {
        Post(id,
             waits ? EngineNoticeKind::UpdateWaits : EngineNoticeKind::Updated,
             Title(IDS_NOTICE_UPDATED_TITLE, name),
             FormatString(LoadResourceString(waits ? IDS_NOTICE_UPDATE_WAITS
                                                   : IDS_NOTICE_UPDATED),
                          FileName(file)));
    });
}

void EngineNotices::LoadFailed(const std::string &id,
                               const std::string &name) {
    Later([this, id, name] {
        Post(id, EngineNoticeKind::LoadFailed,
             Title(IDS_NOTICE_FAILED_TITLE, name),
             LoadResourceString(IDS_NOTICE_FAILED));
    });
}

void EngineNotices::Removed(const std::string &id, const std::string &name,
                            bool otherLanguage) {
    Later([this, id, name, otherLanguage] {
        Post(id, EngineNoticeKind::Removed,
             Title(IDS_NOTICE_REMOVED_TITLE, name),
             LoadResourceString(otherLanguage ? IDS_NOTICE_REMOVED_LANGUAGE
                                              : IDS_NOTICE_REMOVED_FOLDER));
    });
}

void EngineNotices::Loaded(const std::string &id) {
    Later([this, id] { WithdrawIf(id, EngineNoticeKind::LoadFailed); });
}

void EngineNotices::StaleCleared(const std::string &id) {
    Later([this, id] { WithdrawIf(id, EngineNoticeKind::UpdateWaits); });
}

void EngineNotices::SettingsApplied() {
    Later([this] {
        // Nothing goes out while they are off, so only turning them off
        // leaves any to take back.
        if (!_settings->notifyOnEngineModified) {
            if (!_shown.empty()) {
                Clear();
            }
            return;
        }
        for (auto it = _shown.begin(); it != _shown.end();) {
            if (it->second.button == EngineNoticeAction::Enable &&
                _settings->EngineEnabled(Widen(it->first))) {
                it = Withdraw(it);
            } else {
                ++it;
            }
        }
    });
}

void EngineNotices::Later(std::function<void()> work) {
    _loop->Post([this, work = std::move(work)]() mutable {
        if (_prepared) {
            work();
        } else {
            _waiting.push_back(std::move(work));
        }
    });
}

void EngineNotices::Post(const std::string &id, EngineNoticeKind kind,
                         const std::wstring &title, const std::wstring &body) {
    if (!_settings->notifyOnEngineModified || !IsUserEngine(id)) {
        return;
    }
    if (!_notifier) {
        try {
            _notifier = ToastNotificationManager::CreateToastNotifier(
                NotificationApp::c_AppUserModelId);
        } catch (const winrt::hresult_error &error) {
            Report("reaching the notification service", error.code());
            return;
        }
    }
    bool enabled = _settings->EngineEnabled(Widen(id));
    if (!EngineNoticeWanted(kind, enabled)) {
        return;
    }
    auto now = std::chrono::steady_clock::now();
    auto found = _shown.find(id);
    bool quiet = found != _shown.end() &&
                 EngineNoticeQuiet(kind, found->second.kind,
                                   now - found->second.at);
    std::wstring text = title + L'\n' + body;
    // A save that comes as two batches, or one after another while a
    // session holds the engine back, would show the same thing again.
    if (quiet && found->second.text == text) {
        found->second.at = now;
        return;
    }
    Shown shown{.kind = kind,
                .text = std::move(text),
                .button = EngineNoticeButton(kind, enabled),
                .at = now,
                .serial = _nextSerial++};
    try {
        XmlDocument document;
        document.LoadXml(L"<toast><visual><binding template=\"ToastGeneric\">"
                         L"<text/><text/></binding></visual></toast>");
        auto texts = document.GetElementsByTagName(L"text");
        texts.Item(0).InnerText(title);
        texts.Item(1).InnerText(body);
        XmlElement root = document.DocumentElement();
        if (EngineNoticeOpensSettings(kind)) {
            root.SetAttribute(
                L"launch", ChoiceName(c_ActionNames, EngineNoticeAction::Open));
        }
        if (shown.button) {
            XmlElement actions = document.CreateElement(L"actions");
            XmlElement action = document.CreateElement(L"action");
            action.SetAttribute(
                L"content",
                LoadResourceString(*shown.button == EngineNoticeAction::Enable
                                       ? IDS_NOTICE_ENABLE
                                       : IDS_NOTICE_RELOAD));
            action.SetAttribute(L"arguments",
                                ChoiceName(c_ActionNames, *shown.button));
            // The press comes to this process's Activated handler: there is
            // no COM activator to start one.
            action.SetAttribute(L"activationType", L"foreground");
            actions.AppendChild(action);
            root.AppendChild(actions);
        }
        shown.toast = ToastNotification(document);
        shown.toast.Tag(EngineNoticeTag(id));
        shown.toast.Group(c_Group);
        shown.toast.SuppressPopup(quiet);
        // Both come on a thread-pool thread, and only plain values cross to
        // the loop.
        shown.activated = shown.toast.Activated(
            winrt::auto_revoke,
            [this, serial = shown.serial, id](const ToastNotification &,
                                              const IInspectable &args) {
                auto activated = args.try_as<ToastActivatedEventArgs>();
                std::wstring arguments =
                    activated ? std::wstring(activated.Arguments())
                              : std::wstring();
                _loop->Post([this, serial, id, arguments] {
                    Pressed(serial, id, arguments);
                });
            });
        shown.failed = shown.toast.Failed(
            winrt::auto_revoke, [this](const ToastNotification &,
                                       const ToastFailedEventArgs &args) {
                HRESULT code = args.ErrorCode();
                _loop->Post([this, code] { Report("a notification", code); });
            });
        _notifier.Show(shown.toast);
    } catch (const winrt::hresult_error &error) {
        // Made again for the next one, in case the service went away.
        _notifier = nullptr;
        Report("posting a notification", error.code());
        return;
    }
    MACISHTYPE_INFO() << id << ": " << KindName(kind) << " notification"
                      << (quiet ? ", without a banner" : "");
    // Erased rather than assigned over, so the old handlers are revoked
    // while their toast is still held.
    _shown.erase(id);
    _shown.emplace(id, std::move(shown));
}

void EngineNotices::WithdrawIf(const std::string &id, EngineNoticeKind kind) {
    auto found = _shown.find(id);
    if (found != _shown.end() && found->second.kind == kind) {
        Withdraw(found);
    }
}

std::map<std::string, EngineNotices::Shown>::iterator
EngineNotices::Withdraw(std::map<std::string, Shown>::iterator found) {
    try {
        ToastNotificationManager::History().Remove(
            EngineNoticeTag(found->first), c_Group,
            NotificationApp::c_AppUserModelId);
        MACISHTYPE_INFO() << found->first << ": "
                          << KindName(found->second.kind)
                          << " notification taken back";
    } catch (const winrt::hresult_error &error) {
        Report("taking back a notification", error.code());
    }
    return _shown.erase(found);
}

void EngineNotices::Clear() {
    _shown.clear();
    if (HRESULT cleared = ClearHistory(); FAILED(cleared)) {
        Report("taking back the notifications", cleared);
    }
}

void EngineNotices::Pressed(uint64_t serial, const std::string &id,
                            std::wstring_view arguments) {
    // A press takes the notification away.
    auto found = _shown.find(id);
    if (found != _shown.end() && found->second.serial == serial) {
        _shown.erase(found);
    }
    // Empty for a press on the body of one that opens nothing.
    std::optional<EngineNoticeAction> action =
        ParseChoice(c_ActionNames, arguments);
    if (!action) {
        return;
    }
    switch (*action) {
    case EngineNoticeAction::Open:
        _hooks.open(id);
        break;
    case EngineNoticeAction::Enable:
        _hooks.enable(id);
        break;
    case EngineNoticeAction::Reload:
        _hooks.reload(id);
        break;
    }
}

void EngineNotices::Report(const char *what, HRESULT code) {
    if (code == _reported) {
        return;
    }
    _reported = code;
    if (code == c_TurnedOff) {
        MACISHTYPE_INFO() << "notifications from MacishType are turned off in "
                             "the Windows settings";
        return;
    }
    MACISHTYPE_ERROR() << what << " failed, error " << LogHex(code);
}

} // namespace MacishType::Windows
