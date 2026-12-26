#include "TextService.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <utility>

#include "MacishType/Fullwidth.h"

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "../Common/TextServiceSettings.h"
#include "../Common/VersionStamp.h"
#include "DisplayAttribute.h"
#include "Guids.h"
#include "InputModeButton.h"
#include "InputModeStrings.h"
#include "SystemHotkeys.h"
#include "WebKeymap.h"

extern LONG g_moduleRefCount; // DllMain.cpp
extern HMODULE g_module;      // DllMain.cpp

namespace MacishType::Windows {

namespace {

const char *ModeName(bool alphanumeric) {
    return alphanumeric ? "alphanumeric" : "chinese";
}

std::string ProcessTag() {
    return "pid=" + std::to_string(GetCurrentProcessId()) +
           " tid=" + std::to_string(GetCurrentThreadId());
}

// Wraps a lambda as an ITfEditSession. The body holds everything it
// touches by value: even a TF_ES_SYNC request can be queued, so nothing
// may point back at the caller's frame. The session itself keeps the
// service and the context alive, as TSF lets a queued one go without
// running it when its document closes first.
class EditSession : public ITfEditSession {
public:
    EditSession(TextService *service, ITfContext *context,
                std::function<void(TfEditCookie)> body)
        : _service(service), _context(context), _body(std::move(body)) {
        _service->AddRef();
        _context->AddRef();
    }

    bool Ran() const { return _ran; }

    STDMETHODIMP QueryInterface(REFIID riid, void **object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_ITfEditSession)) {
            *object = static_cast<ITfEditSession *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&_refCount);
    }
    STDMETHODIMP_(ULONG) Release() override {
        LONG count = InterlockedDecrement(&_refCount);
        if (count == 0) {
            delete this;
        }
        return count;
    }
    STDMETHODIMP DoEditSession(TfEditCookie cookie) override {
        _ran = true;
        _body(cookie);
        return S_OK;
    }

private:
    ~EditSession() {
        _context->Release();
        _service->Release();
    }
    LONG _refCount = 1;
    TextService *_service;
    ITfContext *_context;
    std::function<void(TfEditCookie)> _body;
    bool _ran = false;
};

// A store kept for composing: CUAS's for an IMM32 window holds only the
// composition, Edge's has the field's text too.
bool IsTransitoryContext(ITfContext *context) {
    TF_STATUS status = {};
    if (context == nullptr || FAILED(context->GetStatus(&status))) {
        return false;
    }
    return (status.dwStaticFlags & TF_SS_TRANSITORY) != 0;
}

// A compartment's VT_I4 value, if it holds one.
std::optional<long> CompartmentValue(ITfCompartment *compartment) {
    VARIANT value;
    VariantInit(&value);
    std::optional<long> result;
    if (SUCCEEDED(compartment->GetValue(&value)) && value.vt == VT_I4) {
        result = value.lVal;
    }
    VariantClear(&value);
    return result;
}

// The VT_I4 value of `owner`'s compartment `guid`, if it holds one.
std::optional<long> CompartmentValueOn(IUnknown *owner, REFGUID guid) {
    ITfCompartmentMgr *compartments = nullptr;
    if (FAILED(owner->QueryInterface(
            IID_ITfCompartmentMgr,
            reinterpret_cast<void **>(&compartments)))) {
        return std::nullopt;
    }
    std::optional<long> value;
    ITfCompartment *compartment = nullptr;
    if (SUCCEEDED(compartments->GetCompartment(guid, &compartment)) &&
        compartment != nullptr) {
        value = CompartmentValue(compartment);
        compartment->Release();
    }
    compartments->Release();
    return value;
}

HRESULT SetCompartmentValue(ITfCompartment *compartment, TfClientId clientId,
                            long value) {
    VARIANT variant;
    VariantInit(&variant);
    variant.vt = VT_I4;
    variant.lVal = value;
    return compartment->SetValue(clientId, &variant);
}

// How the open/close compartment, and the shared mode alike, hold a mode.
long ModeValue(bool alphanumeric) { return alphanumeric ? 0 : 1; }

// The application turned the keyboard off here: a password field, or a
// context it keeps only to hold the focus.
bool KeyboardOff(ITfContext *context) {
    if (context == nullptr) {
        return false;
    }
    return CompartmentValueOn(context, GUID_COMPARTMENT_KEYBOARD_DISABLED)
                   .value_or(0) != 0 ||
           CompartmentValueOn(context, GUID_COMPARTMENT_EMPTYCONTEXT)
                   .value_or(0) != 0;
}

// No document to type into, or its top context has the keyboard off.
// `leaving` is a context on its way off the stack: a pop may be reported
// while it is still on top, so the one beneath it is judged instead.
bool DocumentKeyboardOff(ITfDocumentMgr *document,
                         ITfContext *leaving = nullptr) {
    ITfContext *context = nullptr;
    if (document == nullptr || FAILED(document->GetTop(&context)) ||
        context == nullptr) {
        return true;
    }
    if (leaving != nullptr && context == leaving) {
        context->Release();
        context = nullptr;
        if (FAILED(document->GetBase(&context)) || context == nullptr ||
            context == leaving) {
            if (context != nullptr) {
                context->Release();
            }
            return true;
        }
    }
    bool off = KeyboardOff(context);
    context->Release();
    return off;
}

// A control that is no text store of its own, such as an Edit, is given a
// context that holds only the composition; its text is in another one, behind
// the document's transitory extension. For the caller to release; null where
// there is none, as in Edge, whose transitory context has the text itself.
ITfContext *ContextBehind(ITfContext *context) {
    ITfDocumentMgr *document = nullptr;
    if (!IsTransitoryContext(context) ||
        FAILED(context->GetDocumentMgr(&document)) || document == nullptr) {
        return nullptr;
    }
    ITfContext *behind = nullptr;
    ITfCompartmentMgr *compartments = nullptr;
    ITfCompartment *compartment = nullptr;
    if (SUCCEEDED(document->QueryInterface(
            IID_ITfCompartmentMgr,
            reinterpret_cast<void **>(&compartments)))) {
        compartments->GetCompartment(
            GUID_COMPARTMENT_TRANSITORYEXTENSION_PARENT, &compartment);
        compartments->Release();
    }
    document->Release();
    if (compartment == nullptr) {
        return nullptr;
    }
    VARIANT value;
    VariantInit(&value);
    ITfDocumentMgr *parent = nullptr;
    if (SUCCEEDED(compartment->GetValue(&value)) && value.vt == VT_UNKNOWN &&
        value.punkVal != nullptr &&
        SUCCEEDED(value.punkVal->QueryInterface(
            IID_ITfDocumentMgr, reinterpret_cast<void **>(&parent)))) {
        parent->GetTop(&behind);
        parent->Release();
    }
    VariantClear(&value);
    compartment->Release();
    return behind;
}

// {a94c5fd2-c471-4031-9546-709c17300cb9}, undocumented: the compartment
// (VT_I4, bit 0x01) CUAS sets on the document manager it makes for an
// IMM32 window. mozc reads it the same way.
constexpr GUID c_CuasDocumentCompartment = {
    0xa94c5fd2, 0xc471, 0x4031,
    {0x95, 0x46, 0x70, 0x9c, 0x17, 0x30, 0x0c, 0xb9}};

// A context CUAS made for an application that speaks IMM32: CUAS marks the
// document manager, and puts an Edit's text behind a transitory extension.
bool ImmBridgedContext(ITfContext *context) {
    ITfDocumentMgr *document = nullptr;
    if (context == nullptr || FAILED(context->GetDocumentMgr(&document)) ||
        document == nullptr) {
        return false;
    }
    bool marked =
        (CompartmentValueOn(document, c_CuasDocumentCompartment).value_or(0) &
         0x01) != 0;
    document->Release();
    if (marked) {
        return true;
    }
    ITfContext *behind = ContextBehind(context);
    if (behind == nullptr) {
        return false;
    }
    behind->Release();
    return true;
}

// What a key types: a character key's character, unless it is a control
// character.
std::string PassthroughText(const WebKeyEvent &event) {
    if (!IsCharacterKey(event)) {
        return {};
    }
    unsigned char lead = static_cast<unsigned char>(event.key.front());
    return lead < 0x20 || lead == 0x7F ? std::string() : event.key;
}

// Code point rather than grapheme: the text service carries no segmenter.
void EraseLastCodePoint(std::string *text) {
    size_t end = text->size();
    while (end > 0) {
        unsigned char byte = static_cast<unsigned char>((*text)[end - 1]);
        --end;
        if ((byte & 0xC0) != 0x80) {
            break;
        }
    }
    text->resize(end);
}

bool ReplyCommits(const JsonValue &reply) {
    const JsonValue *render = reply.Field("render");
    if (render == nullptr || !render->IsArray()) {
        return false;
    }
    for (const JsonValue &op : render->items) {
        if (op.StringField("do") == "commit") {
            return true;
        }
    }
    return false;
}

DWORD AdviseSinkOn(IUnknown *owner, REFIID sinkIid, IUnknown *sink) {
    ITfSource *source = nullptr;
    if (FAILED(owner->QueryInterface(IID_ITfSource,
                                     reinterpret_cast<void **>(&source)))) {
        return TF_INVALID_COOKIE;
    }
    DWORD cookie = TF_INVALID_COOKIE;
    if (FAILED(source->AdviseSink(sinkIid, sink, &cookie))) {
        cookie = TF_INVALID_COOKIE;
    }
    source->Release();
    return cookie;
}

void UnadviseSinkOn(IUnknown *owner, DWORD *cookie) {
    if (owner == nullptr || *cookie == TF_INVALID_COOKIE) {
        return;
    }
    ITfSource *source = nullptr;
    if (SUCCEEDED(owner->QueryInterface(
            IID_ITfSource, reinterpret_cast<void **>(&source)))) {
        source->UnadviseSink(*cookie);
        source->Release();
    }
    *cookie = TF_INVALID_COOKIE;
}

// The engine a request asks for: the thread's own, or, while every
// application shares the input mode, the one the host last used.
struct EngineChoice {
    const std::string &id;
    bool shared;
};

void AppendEngineChoice(std::string &json, const EngineChoice &engine) {
    if (engine.shared) {
        json += R"(,"shared":true)";
        return;
    }
    json += R"(,"engine":")";
    AppendJsonEscaped(json, engine.id);
    json += '"';
}

std::string ActivateRequest(uint32_t context, HWND callback,
                            const EngineChoice &engine) {
    std::string json = R"({"method":"activate","context":)";
    json += std::to_string(context);
    json += R"(,"callback":)";
    json += std::to_string(HwndToWire(callback));
    AppendEngineChoice(json, engine);
    json += '}';
    return json;
}

std::string KeyEventRequest(const WebKeyEvent &event, uint32_t context,
                            bool shiftUsed, bool shared) {
    std::string json;
    json.reserve(256);
    json += R"({"method":"keyEvent","context":)";
    json += std::to_string(context);
    if (shiftUsed) {
        json += R"(,"shiftUsed":true)";
    }
    if (shared) {
        json += R"(,"shared":true)";
    }
    json += R"(,"event":)";
    AppendWebKeyEventJson(json, event);
    json += '}';
    return json;
}

std::string DeactivateRequest(uint32_t context, bool release = false) {
    std::string json = R"({"method":"deactivate","context":)";
    json += std::to_string(context);
    if (release) {
        json += R"(,"release":true)";
    }
    json += '}';
    return json;
}

std::string PullRenderRequest(uint32_t context) {
    return R"({"method":"pullRender","context":)" + std::to_string(context) +
           '}';
}

std::string FocusOutRequest(uint32_t context) {
    return R"({"method":"focusOut","context":)" + std::to_string(context) +
           '}';
}

std::string MenuSelectRequest(const std::string &engineId,
                              uint32_t context) {
    std::string json = R"({"method":"menuSelect","context":)";
    json += std::to_string(context);
    json += R"(,"engine":")";
    AppendJsonEscaped(json, engineId);
    json += R"("})";
    return json;
}

// `hud` asks for the chord's version of the flyout; `point` is then the
// foreground window's center rather than a click.
std::string ShowSwitcherRequest(uint32_t context, HWND callback, bool active,
                                bool keyboardOff, const EngineChoice &engine,
                                bool chord,
                                const std::string &alphanumericLabel,
                                const std::string &alphanumericText,
                                POINT point, bool hud) {
    std::string json = R"({"method":"showSwitcher","context":)";
    json += std::to_string(context);
    json += R"(,"callback":)";
    json += std::to_string(HwndToWire(callback));
    json += R"(,"active":)";
    json += active ? "true" : "false";
    if (keyboardOff) {
        json += R"(,"keyboardOff":true)";
    }
    AppendEngineChoice(json, engine);
    json += R"(,"chord":)";
    json += chord ? "true" : "false";
    if (hud) {
        json += R"(,"hud":true)";
    }
    json += R"(,"alphanumericLabel":")";
    AppendJsonEscaped(json, alphanumericLabel);
    json += R"(","alphanumericText":")";
    AppendJsonEscaped(json, alphanumericText);
    json += R"(","x":)";
    json += std::to_string(point.x);
    json += R"(,"y":)";
    json += std::to_string(point.y);
    json += '}';
    return json;
}

std::string ContextMenuRequest(uint32_t context, HWND callback,
                               bool alphanumeric, bool keyboardOff,
                               const EngineChoice &engine, POINT point,
                               const RECT *area) {
    std::string json = R"({"method":"showContextMenu","context":)";
    json += std::to_string(context);
    json += R"(,"callback":)";
    json += std::to_string(HwndToWire(callback));
    json += R"(,"alphanumeric":)";
    json += alphanumeric ? "true" : "false";
    json += R"(,"keyboardOff":)";
    json += keyboardOff ? "true" : "false";
    AppendEngineChoice(json, engine);
    json += R"(,"x":)";
    json += std::to_string(point.x);
    json += R"(,"y":)";
    json += std::to_string(point.y);
    if (area != nullptr) {
        json += ',';
        AppendAnchorRectJson(json, *area);
    }
    json += '}';
    return json;
}

std::string MenuKeyRequest(HWND callback, const char *key) {
    std::string json = CallbackRequest("menuKey", callback);
    json += R"(,"key":")";
    json += key;
    json += R"("})";
    return json;
}

// The flyout calls that only its owner may make name the owner by its
// callback window.
std::string MenuOwnerRequest(const char *method, HWND callback) {
    return CallbackRequest(method, callback) + '}';
}

std::string OpenLookupRequest(HWND callback, const std::wstring &text) {
    std::string json = CallbackRequest("openLookup", callback);
    json += R"(,"text":)";
    AppendJsonString(json, Narrow(text));
    json += '}';
    return json;
}

std::string DescribeButton(const RECT *area) {
    if (area == nullptr) {
        return "no button rect";
    }
    return "button " + std::to_string(area->left) + ',' +
           std::to_string(area->top) + '-' + std::to_string(area->right) +
           ',' + std::to_string(area->bottom);
}

bool IsShift(WPARAM wparam) {
    return wparam == VK_SHIFT || wparam == VK_LSHIFT || wparam == VK_RSHIFT;
}

// The chord never needs to know which of the two arrived: held state
// comes from GetKeyState.
bool IsChordModifier(WPARAM wparam) {
    return wparam == VK_CONTROL || wparam == VK_LCONTROL ||
           wparam == VK_RCONTROL || IsShift(wparam);
}

// Converts from the app's coordinate space to physical pixels — the
// protocol's anchor space. Identity for per-monitor-aware apps; corrects
// the DWM-virtualized coordinates of unaware ones.
void ToPhysical(HWND reference, RECT *rect) {
    if (reference == nullptr) {
        return;
    }
    POINT topLeft = {rect->left, rect->top};
    POINT bottomRight = {rect->right, rect->bottom};
    if (LogicalToPhysicalPointForPerMonitorDPI(reference, &topLeft) &&
        LogicalToPhysicalPointForPerMonitorDPI(reference, &bottomRight)) {
        rect->left = topLeft.x;
        rect->top = topLeft.y;
        rect->right = bottomRight.x;
        rect->bottom = bottomRight.y;
    }
}

// A clone spanning [from, to) in UTF-16 units from the range's start.
// The end shifts first: ShiftStart cannot pass the end anchor.
ITfRange *CloneSubRange(TfEditCookie cookie, ITfRange *range, LONG from,
                        LONG to) {
    ITfRange *clone = nullptr;
    if (FAILED(range->Clone(&clone)) || clone == nullptr) {
        return nullptr;
    }
    clone->Collapse(cookie, TF_ANCHOR_START);
    LONG moved = 0;
    clone->ShiftEnd(cookie, to, &moved, nullptr);
    if (from > 0) {
        clone->ShiftStart(cookie, from, &moved, nullptr);
    }
    return clone;
}

// Moves the selection to a collapsed caret `offset` UTF-16 units from the
// range's start (absent = the range's end); without this the selection
// stays at the composition start.
void CollapseSelectionAt(ITfContext *context, TfEditCookie cookie,
                         ITfRange *range, std::optional<int> offset) {
    ITfRange *caret = nullptr;
    if (offset) {
        caret = CloneSubRange(cookie, range, *offset, *offset);
    } else if (FAILED(range->Clone(&caret)) || caret == nullptr) {
        caret = nullptr;
    } else {
        caret->Collapse(cookie, TF_ANCHOR_END);
    }
    if (caret == nullptr) {
        return;
    }
    TF_SELECTION selection;
    selection.range = caret;
    selection.style.ase = TF_AE_NONE;
    selection.style.fInterimChar = FALSE;
    context->SetSelection(cookie, 1, &selection);
    caret->Release();
}

// A modifier, lock or level-shift key pressed alone only changes the
// keyboard's state and never reaches engines (the contract's handleKey), so
// the RPC, and its autorepeat while held, is skipped. AltGr arrives as
// VK_RMENU with a synthesized VK_LCONTROL.
bool IsStateOnlyKey(WPARAM wparam) {
    switch (wparam) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
        return true;
    default:
        return false;
    }
}

// Scan code and extended flag: the bits hosts preserve between a press's
// test and down even when they re-dispatch the event.
LPARAM KeyIdentity(LPARAM lparam) { return lparam & 0x01FF0000; }

// The previous-state flag: set on an autorepeat and on a release. WPF
// never sets it on a key-down and always on a key-up.
bool IsRepeat(LPARAM lparam) { return (lparam & (1 << 30)) != 0; }

// A host that only ever tests would grow the verdict list without bound.
constexpr size_t c_MaxPendingVerdicts = 8;

constexpr wchar_t c_CallbackWindowClass[] = L"MacishTypeTipCallback";

// Posted to the callback window rather than registered: the sender and the
// receiver are the same process, and the class is this TIP's alone. wparam
// carries the renderId the hide belongs to.
constexpr UINT c_HideForwardMessage = WM_APP + 1;

// Carries the re-measure out of the edit session the first measurement
// was taken in, on the next turn of the message loop.
constexpr UINT c_SettleAnchorMessage = WM_APP + 2;

// A button press seen by the HUD's mouse hook, carried out of the hook.
constexpr UINT c_MenuClickMessage = WM_APP + 3;

// Carries the switch to alphanumeric out of the activate that found no
// engine: that activate can run inside the open/close compartment's change
// notification, where a write to the compartment does not stick.
constexpr UINT c_NoEngineMessage = WM_APP + 4;

// Ends the badge's hold on the mode (TextService::FocusLost) where the
// thread focus stays: leaving for another application, it follows the
// document focus away ~100 ms later.
constexpr UINT_PTR c_BadgeHoldTimer = 0xC1;
constexpr UINT c_BadgeHoldMs = 500;

// The service whose mouse hook the thread runs (UpdateClickWatch).
thread_local TextService *t_clickWatcher = nullptr;

bool KeyHeld(int key) { return (GetKeyState(key) & 0x8000) != 0; }

bool WinHeld() { return KeyHeld(VK_LWIN) || KeyHeld(VK_RWIN); }

// Whether the keyboard focus, or the foreground window while none has it,
// belongs to another thread. The focus counts first: another thread may
// own an application's top-level window (a UWP app's frame).
bool FocusElsewhere() {
    GUITHREADINFO info = {sizeof(info)};
    HWND window = GetGUIThreadInfo(0, &info) && info.hwndFocus != nullptr
                      ? info.hwndFocus
                      : GetForegroundWindow();
    return window == nullptr ||
           GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId();
}

// Held with another key, these make it a shortcut.
bool ShortcutModifierHeld() {
    return KeyHeld(VK_CONTROL) || KeyHeld(VK_MENU) || WinHeld();
}

bool MouseButtonHeld() {
    return KeyHeld(VK_LBUTTON) || KeyHeld(VK_RBUTTON) || KeyHeld(VK_MBUTTON) ||
           KeyHeld(VK_XBUTTON1) || KeyHeld(VK_XBUTTON2);
}

// The key's physical state now, ahead of any messages still queued.
bool AsyncKeyHeld(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

bool CapsLockOn() { return (GetKeyState(VK_CAPITAL) & 0x1) != 0; }

// The thread's own view, which keys still queued are translated by.
void SetCapsLockOn(bool on) {
    BYTE keys[256] = {};
    if (GetKeyboardState(keys)) {
        keys[VK_CAPITAL] =
            static_cast<BYTE>((keys[VK_CAPITAL] & 0x80) | (on ? 0x1 : 0x0));
        SetKeyboardState(keys);
    }
}

// The "press the Shift key" choice for turning Caps Lock off, under which
// Caps Lock only turns it on.
bool ShiftTurnsCapsLockOff() {
    constexpr DWORD c_ShiftLock = 0x00010000;
    DWORD attributes = 0;
    DWORD size = sizeof(attributes);
    return RegGetValueW(HKEY_CURRENT_USER, L"Keyboard Layout", L"Attributes",
                        RRF_RT_REG_DWORD, nullptr, &attributes,
                        &size) == ERROR_SUCCESS &&
           (attributes & c_ShiftLock) != 0;
}

// Under that choice, Shift turning Caps Lock off arrives as a Caps Lock
// press and release the system adds while Shift is down. Unlike the user's
// press, which there only turns it on, they leave Caps Lock off. The
// registry is read only for Caps Lock events under Shift.
bool ShiftLockEcho(WPARAM wparam) {
    return wparam == VK_CAPITAL && KeyHeld(VK_SHIFT) && !CapsLockOn() &&
           ShiftTurnsCapsLockOff();
}

// A key whose state moved since a tap's press, the tap key's own entries
// aside; -1 for none. It catches keys the sink never heard of.
template <typename Own>
int MovedKey(const BYTE (&atPress)[256], Own own) {
    BYTE keys[256] = {};
    GetKeyboardState(keys);
    for (int key = 0; key < 256; key++) {
        if (keys[key] != atPress[key] && !own(key)) {
            return key;
        }
    }
    return -1;
}

bool HeldTooLong(uint64_t held, const TextServiceSettings &settings) {
    return settings.holdLimitMilliseconds != 0 &&
           held > settings.holdLimitMilliseconds;
}

LRESULT CALLBACK CallbackWindowProc(HWND window, UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    // The window's lifetime belongs to Deactivate alone; a top-level
    // window is exposed to broadcast close requests DefWindowProc would
    // otherwise honor.
    if (message == WM_CLOSE) {
        return 0;
    }
    auto *service = reinterpret_cast<TextService *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (service != nullptr) {
        if (message == DoorbellMessage()) {
            if (wparam == c_MenuDoorbell) {
                service->OnMenuEvent();
            } else {
                service->OnRenderPending();
            }
            return 0;
        }
        if (message == c_HideForwardMessage) {
            service->OnHideForward(static_cast<uint32_t>(wparam));
            return 0;
        }
        if (message == c_SettleAnchorMessage) {
            service->RemeasureAnchor(TextService::AnchorPass::Settle);
            return 0;
        }
        if (message == c_MenuClickMessage) {
            service->OnMenuClick();
            return 0;
        }
        if (message == c_NoEngineMessage) {
            service->OnNoEngine();
            return 0;
        }
        if (message == WM_SETTINGCHANGE && lparam != 0 &&
            wcscmp(reinterpret_cast<const wchar_t *>(lparam),
                   L"ImmersiveColorSet") == 0) {
            service->OnThemeChanged();
            return 0;
        }
        if (message == WM_DISPLAYCHANGE) {
            service->OnDisplayChanged();
            return 0;
        }
        if (message == TextServiceSettingsChangedMessage()) {
            service->OnTextServiceSettingsChanged();
            return 0;
        }
        if (message == WM_TIMER) {
            if (wparam == c_BadgeHoldTimer) {
                service->ReleaseBadgeHold();
            } else {
                service->OnAnchorRetryTimer(wparam);
            }
            return 0;
        }
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

// A hidden top-level window, not a message-only one: theme changes only
// broadcast to top-level windows, and the doorbell posts fine either way.
HWND CreateCallbackWindow(TextService *service) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &CallbackWindowProc;
        windowClass.hInstance = g_module;
        windowClass.lpszClassName = c_CallbackWindowClass;
        RegisterClassW(&windowClass);
        registered = true;
    }
    HWND window = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, c_CallbackWindowClass, L"",
        WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_module, nullptr);
    if (window != nullptr) {
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(service));
        // The host and the settings app run at medium integrity; without
        // this an elevated app's UIPI silently filters their messages.
        ChangeWindowMessageFilterEx(window, DoorbellMessage(), MSGFLT_ALLOW,
                                    nullptr);
        ChangeWindowMessageFilterEx(window,
                                    TextServiceSettingsChangedMessage(),
                                    MSGFLT_ALLOW, nullptr);
    }
    return window;
}

} // namespace

TextService::TextService() { InterlockedIncrement(&g_moduleRefCount); }

TextService::~TextService() {
    // The mouse hook must not outlive this service.
    _shiftTap.Reset(false, 0);
    _capsTap.Reset(false, 0);
    MenuClosed();
    InterlockedDecrement(&g_moduleRefCount);
}

// IUnknown -------------------------------------------------------------------

STDMETHODIMP TextService::QueryInterface(REFIID riid, void **object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor)) {
        *object = static_cast<ITfTextInputProcessor *>(this);
    } else if (IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *object = static_cast<ITfTextInputProcessorEx *>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *object = static_cast<ITfThreadMgrEventSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadFocusSink)) {
        *object = static_cast<ITfThreadFocusSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *object = static_cast<ITfKeyEventSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *object = static_cast<ITfCompositionSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfTextEditSink)) {
        *object = static_cast<ITfTextEditSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfTextLayoutSink)) {
        *object = static_cast<ITfTextLayoutSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider)) {
        *object = static_cast<ITfDisplayAttributeProvider *>(this);
    } else if (IsEqualIID(riid, IID_ITfCompartmentEventSink)) {
        *object = static_cast<ITfCompartmentEventSink *>(this);
    } else {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) TextService::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) TextService::Release() {
    LONG count = InterlockedDecrement(&_refCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

// Activation -------------------------------------------------------------------

STDMETHODIMP TextService::Activate(ITfThreadMgr *threadMgr,
                                   TfClientId clientId) {
    return ActivateEx(threadMgr, clientId, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr *threadMgr,
                                     TfClientId clientId, DWORD flags) {
    MACISHTYPE_INFO() << "ActivateEx " << VersionFull()
                      << " flags=" << LogHex(flags) << ' ' << ProcessTag();
    _threadMgr = threadMgr;
    _threadMgr->AddRef();
    _clientId = clientId;
    _messageWindow = CreateCallbackWindow(this);

    _threadMgrSinkCookie =
        AdviseSinkOn(_threadMgr, IID_ITfThreadMgrEventSink,
                     static_cast<ITfThreadMgrEventSink *>(this));
    _threadFocusSinkCookie =
        AdviseSinkOn(_threadMgr, IID_ITfThreadFocusSink,
                     static_cast<ITfThreadFocusSink *>(this));
    ITfKeystrokeMgr *keystrokeMgr = nullptr;
    if (SUCCEEDED(_threadMgr->QueryInterface(
            IID_ITfKeystrokeMgr, reinterpret_cast<void **>(&keystrokeMgr)))) {
        keystrokeMgr->AdviseKeyEventSink(
            _clientId, static_cast<ITfKeyEventSink *>(this), TRUE);
        keystrokeMgr->Release();
    }
    // GUID_PROP_ATTRIBUTE values are atoms, not GUIDs.
    ITfCategoryMgr *categoryMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                                   reinterpret_cast<void **>(&categoryMgr)))) {
        for (size_t i = 0; i < c_DisplayAttributeCount; ++i) {
            categoryMgr->RegisterGUID(*DisplayAttributeAt(i).guid,
                                      &_displayAttributeAtoms[i]);
        }
        categoryMgr->Release();
    }
    ITfCompartmentMgr *compartments = nullptr;
    if (SUCCEEDED(_threadMgr->QueryInterface(
            IID_ITfCompartmentMgr,
            reinterpret_cast<void **>(&compartments)))) {
        compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE,
                                     &_openCloseCompartment);
        compartments->Release();
    }
    if (_openCloseCompartment != nullptr) {
        _compartmentSinkCookie =
            AdviseSinkOn(_openCloseCompartment, IID_ITfCompartmentEventSink,
                         static_cast<ITfCompartmentEventSink *>(this));
    }
    TextServiceSettings settings = ReadTextServiceSettings();
    UpdateSharing(settings.shareInputMode);
    SeedMode(settings);
    AdoptSharedEngine("activate");
    if (!_alphanumeric) {
        EnsureEngineLabel();
    }
    ResetKeyGestures();
    _lightTheme = TaskbarUsesLightTheme();
    _keyboardOff = FocusKeyboardOff();
    _fullwidthState = ReadFullwidthState();
    ITfLangBarItemMgr *langBarMgr = nullptr;
    if (SUCCEEDED(_threadMgr->QueryInterface(
            IID_ITfLangBarItemMgr,
            reinterpret_cast<void **>(&langBarMgr)))) {
        _button = new (std::nothrow) InputModeButton(
            this, BadgeAlphanumeric(), BadgeKeyboardOff(), _lightTheme,
            FullwidthShown(), DisplayedLabel(), _engineName);
        if (_button != nullptr) {
            HRESULT hr = langBarMgr->AddItem(_button);
            if (FAILED(hr)) {
                MACISHTYPE_ERROR()
                    << "langbar AddItem failed hr=" << LogHex(hr);
                _button->Release();
                _button = nullptr;
            }
        }
        langBarMgr->Release();
    } else {
        MACISHTYPE_INFO() << "langbar item mgr unavailable";
    }
    _pipe.RequestIfAbsent();
    // A document already focused at activation never reports itself
    // through OnSetFocus (Win+Space back into this service is the
    // everyday case), so ask for it, after the calls above that may let a
    // focus change through.
    ITfDocumentMgr *focus = nullptr;
    if (SUCCEEDED(_threadMgr->GetFocus(&focus)) && focus != nullptr) {
        FocusGained(focus);
        focus->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    MACISHTYPE_INFO() << "Deactivate " << ProcessTag();
    DismissMenu("deactivate");
    // Cut the window's path back in first: teardown must not re-enter
    // through a broadcast or a queued doorbell.
    if (_messageWindow != nullptr) {
        SetWindowLongPtrW(_messageWindow, GWLP_USERDATA, 0);
    }
    TrackContext(nullptr);
    ResetKeyGestures();
    _badgeHoldsMode = false;
    // The compartment sinks go first so teardown cannot re-enter a
    // half-dismantled service. The shared mode stays as it is: other
    // applications go on sharing it.
    if (_openCloseCompartment != nullptr) {
        UnadviseSinkOn(_openCloseCompartment, &_compartmentSinkCookie);
        _openCloseCompartment->Release();
        _openCloseCompartment = nullptr;
    }
    StopSharing(false);
    // The button goes before the thread manager teardown: RemoveItem needs
    // a live ITfLangBarItemMgr, and a detached button answers the tray's
    // late queries from its own state copy. The member drops first so a
    // reentrant UpdateModeButton cannot ping a half-removed item.
    if (_button != nullptr) {
        InputModeButton *button = _button;
        _button = nullptr;
        button->Detach();
        ITfLangBarItemMgr *langBarMgr = nullptr;
        if (_threadMgr != nullptr &&
            SUCCEEDED(_threadMgr->QueryInterface(
                IID_ITfLangBarItemMgr,
                reinterpret_cast<void **>(&langBarMgr)))) {
            langBarMgr->RemoveItem(button);
            langBarMgr->Release();
        }
        button->Release();
    }
    TrackFocusedDocument(nullptr);
    ReleaseContext();
    if (_messageWindow != nullptr) {
        DestroyWindow(_messageWindow);
        _messageWindow = nullptr;
    }
    if (_threadMgr != nullptr) {
        ITfKeystrokeMgr *keystrokeMgr = nullptr;
        if (SUCCEEDED(_threadMgr->QueryInterface(
                IID_ITfKeystrokeMgr,
                reinterpret_cast<void **>(&keystrokeMgr)))) {
            keystrokeMgr->UnadviseKeyEventSink(_clientId);
            keystrokeMgr->Release();
        }
        UnadviseSinkOn(_threadMgr, &_threadFocusSinkCookie);
        UnadviseSinkOn(_threadMgr, &_threadMgrSinkCookie);
        _threadMgr->Release();
        _threadMgr = nullptr;
    }
    if (_composition != nullptr) {
        _composition->Release();
        _composition = nullptr;
    }
    // The same instance can be activated again: nothing from this
    // activation may leak into the next one but the mode and the engine the
    // window returns to, which the badge goes on showing.
    DiscardPressCaches();
    _pulledRender.clear();
    _fullwidthState = {};
    _clientId = TF_CLIENTID_NULL;
    return S_OK;
}

// ITfThreadMgrEventSink ---------------------------------------------------------

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr *) { return S_OK; }
STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr *) { return S_OK; }

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr *focus,
                                     ITfDocumentMgr *previousFocus) {
    MACISHTYPE_DEBUG() << "OnSetFocus focus=" << (focus != nullptr ? 1 : 0)
                       << " previous=" << (previousFocus != nullptr ? 1 : 0)
                       << ' ' << ProcessTag();
    // Presses answered under the old focus must not answer presses in the
    // new one, and their key-ups may never reach this thread.
    DiscardPressCaches();
    ResetKeyGestures();
    if (focus != nullptr) {
        // A process that lives on, like the Start menu's search, is
        // activated once and then only gains the focus.
        _pipe.RequestIfAbsent();
        FocusGained(focus);
    } else {
        FocusLost();
    }
    return S_OK;
}

// A document gaining focus starts the session right away, as the
// contract specifies activate(); the host serializes activates, so
// another thread's late deactivate cannot take this one down. The
// session is per thread: another document on the same thread keeps it.
void TextService::FocusGained(ITfDocumentMgr *document) {
    if (!TrackFocusedDocument(document)) {
        return;
    }
    SetKeyboardOff(DocumentKeyboardOff(document), "focus");
    // Back in a document with the keyboard off too (a password field).
    ReleaseBadgeHold();
    // The stale context must not receive mode ops, and ops for the old
    // focus must not land in the new one: those pulled before, and those
    // the activate hands over. A document with the keyboard off starts no
    // session; one the thread already runs stays, as Edge passes its focus
    // back and forth between such a document and its text field.
    TrackContext(nullptr);
    ReconcileSharedMode("focus");
    EnsureSessionActive();
    _pulledRender.clear();
}

void TextService::FocusLost() {
    TrackFocusedDocument(nullptr);
    if (_sessionActive) {
        // The composition is already gone: the app terminated it ahead of
        // the focus change and focusOut took the staged prefix, so the
        // reply's ops have nowhere to land. The context still tracked is
        // the one that just lost focus; they must not be applied there.
        auto reply = CallBackend(DeactivateRequest(_context));
        JsonValue parsed;
        if (reply && ParseJson(*reply, &parsed)) {
            const JsonValue *render = parsed.Field("render");
            if (render != nullptr && !render->items.empty()) {
                MACISHTYPE_DEBUG() << "deactivate on focus loss returned "
                                      "ops with nowhere to apply them";
            }
        }
    }
    _sessionActive = false;
    // Leaving for another application, the badge keeps the mode it showed
    // rather than the keyboard off: the tray goes on showing this thread's
    // button until the thread focus follows, and when the thread comes back
    // it shows the last icon the thread drew before the new one.
    if (!_keyboardOff && FocusElsewhere() && _messageWindow != nullptr) {
        MACISHTYPE_DEBUG() << "badge holds the mode " << ProcessTag();
        _badgeHoldsMode = true;
        // Once the thread focus has gone too, the hold lasts until it
        // comes back.
        if (ThreadFocused()) {
            SetTimer(_messageWindow, c_BadgeHoldTimer, c_BadgeHoldMs,
                     nullptr);
        }
    }
    SetKeyboardOff(true, "focus lost");
}

void TextService::ReleaseBadgeHold() {
    if (!_badgeHoldsMode) {
        return;
    }
    _badgeHoldsMode = false;
    KillTimer(_messageWindow, c_BadgeHoldTimer);
    UpdateModeButton();
}

void TextService::ReleaseContext() {
    if (_context != 0) {
        CallBackend(DeactivateRequest(_context, true));
    }
    _context = 0;
    _sessionActive = false;
    _engineFullwidthFromReply = false;
}

bool TextService::FocusKeyboardOff(ITfContext *leaving,
                                   bool *noDocument) const {
    ITfDocumentMgr *focus = nullptr;
    if (_threadMgr == nullptr || FAILED(_threadMgr->GetFocus(&focus))) {
        focus = nullptr;
    }
    if (noDocument != nullptr) {
        *noDocument = focus == nullptr;
    }
    bool off = DocumentKeyboardOff(focus, leaving);
    if (focus != nullptr) {
        focus->Release();
    }
    return off;
}

void TextService::SetKeyboardOff(bool off, const char *source) {
    if (off == _keyboardOff) {
        return;
    }
    _keyboardOff = off;
    MACISHTYPE_DEBUG() << "keyboard " << (off ? "off" : "on")
                       << " (source=" << source << ") " << ProcessTag();
    // Either flyout offers what the old state allowed.
    DismissMenu("keyboard");
    if (off) {
        // Gestures under way belong to the state just left, and their
        // key-ups may now be left alone. Verdicts stay: a press tested
        // before the change keeps its decision (OnKeyDown), and a key left
        // alone settles its own (LeavesKeyAlone).
        ResetKeyGestures();
    } else {
        // Nothing is tracked while keys are left alone, so turning the
        // keyboard on drops nothing. The system's Ctrl+Space may have
        // flipped the compartment while the mode was held (OnChange); the
        // mode it held is the one of record.
        AlignOpenCloseValue();
        ReleaseBadgeHold();
    }
    UpdateModeButton();
}

void TextService::SettleKeyboardOff(const char *source, ITfContext *leaving) {
    SetKeyboardOff(FocusKeyboardOff(leaving), source);
}

bool TextService::TrackFocusedDocument(ITfDocumentMgr *document) {
    if (_focusedDocument == document) {
        return false;
    }
    if (_focusedDocument != nullptr) {
        _focusedDocument->Release();
    }
    _focusedDocument = document;
    if (_focusedDocument != nullptr) {
        _focusedDocument->AddRef();
    }
    return true;
}

STDMETHODIMP TextService::OnSetThreadFocus() {
    MACISHTYPE_DEBUG() << "OnSetThreadFocus visible="
                       << (_candidatesVisible ? 1 : 0) << ' ' << ProcessTag();
    // A host can return to its document without reporting it (the Start
    // menu's search only reports the leaving), so the keyboard state is
    // judged again from the focus.
    SettleKeyboardOff("thread focus");
    // Back with the keyboard still off: the badge shows it now.
    ReleaseBadgeHold();
    // Alphanumeric typing reads the full-width modes on every key, and no
    // reply refreshes them there: a broadcast that went missing heals here.
    RefreshFullwidth();
    // For a host that comes back without a document focus event, as the
    // keyboard state above.
    ReconcileSharedMode("thread focus");
    // Trails the document focus by ~100 ms: a focused thread whose
    // activate did not land (the backend was mid-restart) gets a second
    // chance before the first key.
    if (_focusedDocument != nullptr) {
        EnsureSessionActive();
    }
    _pipe.RequestIfAbsent();
    return S_OK;
}

STDMETHODIMP TextService::OnKillThreadFocus() {
    MACISHTYPE_DEBUG() << "OnKillThreadFocus visible="
                       << (_candidatesVisible ? 1 : 0) << ' ' << ProcessTag();
    AbandonCandidates("focus");
    // The hold now lasts until the thread comes back.
    if (_badgeHoldsMode) {
        KillTimer(_messageWindow, c_BadgeHoldTimer);
    }
    return S_OK;
}

// The focused document's top context can change under the same focus.
STDMETHODIMP TextService::OnPushContext(ITfContext *) {
    SettleKeyboardOff("push");
    return S_OK;
}

STDMETHODIMP TextService::OnPopContext(ITfContext *context) {
    SettleKeyboardOff("pop", context);
    return S_OK;
}

// Keys ---------------------------------------------------------------------------

std::optional<std::string>
TextService::CallBackend(const std::string &request, bool handForeground) {
    auto reply = _pipe.Call(request, handForeground);
    if (uint32_t instance = _pipe.HostInstance();
        instance != _hostInstance) {
        // A different host process: the context it issued is not ours,
        // and it holds no session for us no matter what it replied.
        _hostInstance = instance;
        _context = 0;
        _sessionActive = false;
        _engineFullwidthFromReply = false;
        // Nor is a flyout the previous host had up still ours to answer.
        MenuClosed();
    }
    return reply;
}

void TextService::EnsureSessionActive() {
    // Alphanumeric, the keyboard being off included, has no session to
    // start; a key that finds the keyboard on starts it.
    if (_sessionActive || AlphanumericInEffect()) {
        return;
    }
    // The thread's engine choice rides along: the host mirrors it per
    // context, so a host restart does not reset it. A shared mode takes
    // the engine the host last used instead.
    auto reply = CallBackend(
        ActivateRequest(_context, _messageWindow, {_engineId, Sharing()}));
    JsonValue parsed;
    bool parsedReply = reply && ParseJson(*reply, &parsed);
    _sessionActive = parsedReply && parsed.BoolField("ok");
    _noEngine = parsedReply && parsed.StringField("error") == "no-engine";
    if (_sessionActive) {
        _context = parsed.Uint32Field("context", _context);
    }
    MACISHTYPE_DEBUG() << "activate sent ok=" << (_sessionActive ? 1 : 0)
                       << " context=" << _context << ' ' << ProcessTag();
    if (parsedReply) {
        // What was still queued for the context, a session the host ended
        // among it, lands ahead of anything the new session renders.
        QueueRenderOps(parsed);
        if (!_pulledRender.empty()) {
            RequestApplyPulled(nullptr);
        }
    }
    if (_sessionActive) {
        SyncModeFromReply(parsed, "activate");
        UpdateModeButton();
    } else if (_noEngine) {
        // No engine is turned on: the thread types alphanumeric until
        // the user switches back. Keys pass through meanwhile, there being
        // no session to take them.
        PostMessageW(_messageWindow, c_NoEngineMessage, 0, 0);
    }
}

void TextService::OnNoEngine() {
    if (_noEngine && !_alphanumeric) {
        SwitchMode(true, "no-engine");
    }
}

void TextService::SyncModeFromReply(const JsonValue &reply,
                                    const char *source) {
    // The mode itself is this thread's to own; the reply only names the
    // engine actually serving the session.
    const std::string &engine = reply.StringField("engine");
    if (!engine.empty()) {
        if (engine != _engineId) {
            _engineId = engine;
            MACISHTYPE_DEBUG() << "engine -> " << engine << " (source="
                               << source << ")";
        }
        _engineFullwidthInput = reply.BoolField("fullwidthInput");
        _engineFullwidthFromReply = true;
    }
    // Read again in case a broadcast went missing; the callers update the
    // badge.
    _fullwidthState = ReadFullwidthState();
    const std::string &label = reply.StringField("label");
    if (!label.empty()) {
        _engineLabel = Widen(label);
    }
    const std::string &name = reply.StringField("name");
    if (!name.empty()) {
        _engineName = Widen(name);
    }
}

TextService::KeyVerdict *TextService::FindVerdict(WPARAM wparam,
                                                  LPARAM lparam) {
    for (KeyVerdict &pending : _pendingVerdicts) {
        if (pending.wparam == wparam &&
            pending.identity == KeyIdentity(lparam)) {
            return &pending;
        }
    }
    return nullptr;
}

void TextService::StoreVerdict(KeyVerdict verdict) {
    if (_pendingVerdicts.size() >= c_MaxPendingVerdicts) {
        _pendingVerdicts.erase(_pendingVerdicts.begin());
    }
    _pendingVerdicts.push_back(std::move(verdict));
}

std::optional<TextService::KeyVerdict>
TextService::TakeVerdict(WPARAM wparam, LPARAM lparam) {
    KeyVerdict *pending = FindVerdict(wparam, lparam);
    if (pending == nullptr) {
        return std::nullopt;
    }
    KeyVerdict verdict = std::move(*pending);
    DropVerdict(wparam);
    return verdict;
}

void TextService::DropVerdict(WPARAM wparam) {
    std::erase_if(_pendingVerdicts, [wparam](const KeyVerdict &pending) {
        return pending.wparam == wparam;
    });
}

void TextService::MarkVerdictReleased(WPARAM wparam) {
    for (KeyVerdict &pending : _pendingVerdicts) {
        if (pending.wparam == wparam) {
            pending.released = true;
        }
    }
}

TextService::KeyVerdict *TextService::ReusableVerdict(WPARAM wparam,
                                                       LPARAM lparam) {
    KeyVerdict *pending = FindVerdict(wparam, lparam);
    return pending != nullptr && !IsRepeat(lparam) && !pending->released
               ? pending
               : nullptr;
}

std::optional<TextService::KeyVerdict>
TextService::QueryBackend(ITfContext *context, WPARAM wparam, LPARAM lparam) {
    if (IsStateOnlyKey(wparam)) {
        return std::nullopt;
    }
    // The key handlers already ran EnsureSessionActive; a still-inactive
    // session means the backend is out of reach for this press.
    if (!_sessionActive) {
        return std::nullopt;
    }
    WebKeyEvent event = TranslateKeyEvent(wparam, lparam);
    auto reply =
        CallBackend(KeyEventRequest(event, _context, _shiftUsed, Sharing()));
    KeyVerdict verdict;
    verdict.wparam = wparam;
    verdict.identity = KeyIdentity(lparam);
    bool parsed = reply && ParseJson(*reply, &verdict.reply);
    if (parsed && verdict.reply.BoolField("inactive")) {
        // The host runs no session for this context: another one is
        // active (a focus change this thread never saw), the host ended it
        // when its engine went away, or the shared engine moved on.
        // Re-activate and send the same key once more, so it neither
        // reaches another session nor falls through. The activate may
        // issue a new context (a new host).
        MACISHTYPE_DEBUG() << "key answered inactive, re-activating "
                           << ProcessTag();
        _sessionActive = false;
        EnsureSessionActive();
        reply = _sessionActive ? CallBackend(KeyEventRequest(
                                     event, _context, _shiftUsed, Sharing()))
                               : std::nullopt;
        verdict.reply = {};
        parsed = reply && ParseJson(*reply, &verdict.reply);
    }
    if (!reply) {
        _sessionActive = false;
        return std::nullopt;
    }
    if (!parsed || !verdict.reply.IsObject()) {
        MACISHTYPE_ERROR() << "bad key reply";
        return std::nullopt;
    }
    verdict.handled = verdict.reply.BoolField("handled");
    ClaimPassthrough(context, event, verdict);
    return verdict;
}

void TextService::ClaimPassthrough(ITfContext *context,
                                   const WebKeyEvent &event,
                                   KeyVerdict &verdict) {
    if (verdict.handled || HasShortcutModifier(event) ||
        !ReplyCommits(verdict.reply) || !ImmBridgedContext(context)) {
        return;
    }
    verdict.commitEdit.append = PassthroughText(event);
    verdict.commitEdit.eraseTail = event.key == "Backspace";
    verdict.claimed = true;
    verdict.handled = true;
    MACISHTYPE_DEBUG() << "IMM32 document: took " << event.code;
}

STDMETHODIMP TextService::OnSetFocus(BOOL foreground) {
    (void)foreground;
    // A chord's remaining key-up may never arrive after a focus change.
    ResetKeyGestures();
    return S_OK;
}

// Where the application turned the keyboard off, every key is its own:
// no engine, and no gesture either (the built-in IME switches nothing in a
// password field). An open flyout still has the keyboard. A key names the
// context it goes to, which settles the state even when no focus change
// reported it; a key with no context is judged by the focus.
bool TextService::LeavesKeyAlone(ITfContext *context, WPARAM wparam,
                                 LPARAM lparam, bool down) {
    SetKeyboardOff(context != nullptr ? KeyboardOff(context)
                                      : FocusKeyboardOff(),
                   "key");
    if (MenuOpen() || !_keyboardOff) {
        return false;
    }
    // The keys RestoreCapsLock sent, and the system's own Caps Lock echo,
    // still have to be heard wherever they land.
    if (!HearRestoreKey(wparam, lparam, down)) {
        TakeShiftLockEcho(wparam);
    }
    // A key left alone ends what it was part of. A press left alone drops
    // a verdict its test phase took before the keyboard went off; a
    // release marks it released as KeyUp would, so a down re-dispatched
    // after it still finds the decision (OnKeyDown), and ends a gesture
    // its press began.
    if (down) {
        DropVerdict(wparam);
    } else {
        MarkVerdictReleased(wparam);
        ResetKeyGestures();
    }
    return true;
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext *context, WPARAM wparam,
                                        LPARAM lparam, BOOL *eaten) {
    // A press tested once already keeps that decision.
    if (ReusableVerdict(wparam, lparam) == nullptr &&
        LeavesKeyAlone(context, wparam, lparam, true)) {
        *eaten = FALSE;
        return S_OK;
    }
    GestureKeyDown(wparam, lparam);
    // State-only presses are never queried; they must not disturb the
    // verdicts of keys still waiting for their down phase.
    if (IsStateOnlyKey(wparam)) {
        *eaten = FALSE;
        return S_OK;
    }
    if (MenuOpen()) {
        // The switcher has the keyboard for as long as it is up: nothing
        // reaches the application, and the keys it answers are forwarded
        // from the down phase, once per press.
        *eaten = TRUE;
        return S_OK;
    }
    EnsureSessionActive();
    BackfillEndOp();
    if (_alphanumeric && !_pulledRender.empty()) {
        // Alphanumeric typing never reaches the backend. Whatever is left
        // to flush (a switch's end op, mouse ops) goes through the async
        // apply: the test phase must not write the document.
        RequestApplyPulled(context);
    }
    // An initial press may be tested more than once and the engine must
    // see it only once, so an already-answered press reuses its verdict.
    // Autorepeat is the opposite: each repeat is a fresh event the
    // engine is entitled to (an unhandled key's repeats never reach the
    // down phase, so only a fresh query delivers them). A released
    // verdict never answers a test: that press is over, this is a new one.
    if (KeyVerdict *pending = ReusableVerdict(wparam, lparam)) {
        *eaten = pending->handled ? TRUE : FALSE;
        return S_OK;
    }
    DropVerdict(wparam);
    if (_alphanumeric) {
        // The key passes untouched unless it is the mode's own, which the
        // down phase acts on.
        KeyVerdict verdict = AlphanumericVerdict(context, wparam, lparam);
        *eaten = verdict.handled ? TRUE : FALSE;
        if (verdict.handled) {
            StoreVerdict(std::move(verdict));
        }
        return S_OK;
    }
    if (auto verdict = QueryBackend(context, wparam, lparam)) {
        *eaten = verdict->handled ? TRUE : FALSE;
        if (!verdict->handled || verdict->claimed) {
            // An unhandled test often never reaches the down phase (the
            // app takes the key itself), so ops riding the reply -- a
            // dismissal flushing its held text before the key falls
            // through -- must land here, ahead of the app's own handling.
            // A taken key came from that same reply, so it lands here too.
            ApplyVerdictRender(context, *verdict);
        }
        StoreVerdict(std::move(*verdict));
    } else {
        *eaten = FALSE;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext *context, WPARAM wparam,
                                      LPARAM lparam, BOOL *eaten) {
    KeyUp(context, wparam, lparam, true, eaten);
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext *context, WPARAM wparam,
                                    LPARAM lparam, BOOL *eaten) {
    // A press whose test phase went to the engine keeps that decision, its
    // release included: a down can be re-dispatched after its own up.
    if (FindVerdict(wparam, lparam) == nullptr &&
        LeavesKeyAlone(context, wparam, lparam, true)) {
        *eaten = FALSE;
        return S_OK;
    }
    GestureKeyDown(wparam, lparam);
    if (IsStateOnlyKey(wparam)) {
        *eaten = FALSE;
        return S_OK;
    }
    if (MenuOpen()) {
        *eaten = TRUE;
        MenuKeyDown(wparam);
        return S_OK;
    }
    EnsureSessionActive();
    BackfillEndOp();
    KeyVerdict alphanumeric;
    if (_alphanumeric) {
        std::optional<KeyVerdict> tested = TakeVerdict(wparam, lparam);
        // Some hosts skip the test phase.
        alphanumeric = tested ? std::move(*tested)
                              : AlphanumericVerdict(context, wparam, lparam);
        // With no host to turn it over, the toggle types the space it
        // would have (U+3000 in full-width).
        if (alphanumeric.alphanumericToggle &&
            !ToggleAlphanumericFullwidth()) {
            alphanumeric.alphanumericText =
                _fullwidthState.alphanumeric ? "\xE3\x80\x80" : " ";
        }
        if (!alphanumeric.alphanumericText.empty()) {
            // Typed by the drain below, after whatever it lands first.
            RenderOp op{RenderOp::Kind::Commit};
            op.text = alphanumeric.alphanumericText;
            _pulledRender.push_back(std::move(op));
        }
    }
    // Pending ops (a mode switch's end op included) must land before this
    // key reaches the app.
    DrainPulledBeforeKey(context);
    if (_alphanumeric) {
        // Direct input: the drain above already landed anything queued,
        // and no sink follows a context that sees no composition.
        *eaten = alphanumeric.handled ? TRUE : FALSE;
        return S_OK;
    }
    // Pulled ops and layout tracking follow the context of the last key
    // the engine saw.
    TrackContext(context);
    std::optional<KeyVerdict> verdict = TakeVerdict(wparam, lparam);
    if (!verdict) {
        // Some hosts skip the test phase; pay the RPC here instead.
        verdict = QueryBackend(context, wparam, lparam);
    }
    if (!verdict || !verdict->handled) {
        if (verdict) {
            ApplyVerdictRender(context, *verdict);
        }
        *eaten = FALSE;
        return S_OK;
    }
    *eaten = TRUE;
    ApplyVerdictRender(context, *verdict);
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext *context, WPARAM wparam,
                                  LPARAM lparam, BOOL *eaten) {
    KeyUp(context, wparam, lparam, false, eaten);
    return S_OK;
}

void TextService::KeyUp(ITfContext *context, WPARAM wparam, LPARAM lparam,
                        bool test, BOOL *eaten) {
    if (LeavesKeyAlone(context, wparam, lparam, false) ||
        HearRestoreKey(wparam, lparam, false) || TakeShiftLockEcho(wparam)) {
        *eaten = FALSE;
        return;
    }
    if (ChordKeyUp(wparam)) {
        FireChord(test ? "TU" : "KU");
    }
    if (IsChordModifier(wparam)) {
        MenuChordReleaseCheck();
    }
    TapKeyUp(wparam, lparam, test);
    MarkVerdictReleased(wparam);
    // Win32 controls act on the key-up, so the switcher's keys are taken on
    // the way up as well; the modifiers keep passing, or the chords break.
    *eaten = MenuOpen() && !IsStateOnlyKey(wparam) ? TRUE : FALSE;
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext *, REFGUID, BOOL *eaten) {
    *eaten = FALSE;
    return S_OK;
}

// Input mode ----------------------------------------------------------------------

void TextService::ChordKeyDown(WPARAM wparam) {
    if (IsChordModifier(wparam)) {
        // Arm on physically-held state: key-ups can be lost, so event
        // bookkeeping alone would leave stale halves behind.
        if (KeyHeld(VK_CONTROL) && KeyHeld(VK_SHIFT)) {
            _chordArmed = true;
        }
        return;
    }
    _chordArmed = false;
}

bool TextService::ChordKeyUp(WPARAM wparam) {
    if (!IsChordModifier(wparam)) {
        // Orphan ups included: a down the system ate still means this
        // was a shortcut, not the bare chord.
        _chordArmed = false;
        return false;
    }
    if (!_chordArmed) {
        return false;
    }
    _chordArmed = false;
    if (KeyHeld(VK_MENU) || WinHeld()) {
        return false;
    }
    return CtrlShiftCyclesEngines();
}

void TextService::ResetKeyGestures() {
    _chordArmed = false;
    uint64_t now = GetTickCount64();
    _shiftTap.Reset(AsyncKeyHeld(VK_SHIFT), now);
    _shiftUsed = false;
    _capsTap.Reset(AsyncKeyHeld(VK_CAPITAL), now);
    _capsReleaseOnlyTaken = false;
    UpdateClickWatch();
}

void TextService::GestureKeyDown(WPARAM wparam, LPARAM lparam) {
    if (HearRestoreKey(wparam, lparam, true) || TakeShiftLockEcho(wparam)) {
        return;
    }
    ChordKeyDown(wparam);
    TapKeyDown(wparam, lparam);
}

void TextService::InterruptTaps(const char *cause, const KeyTap *spare) {
    if (&_shiftTap != spare && _shiftTap.Interrupt()) {
        MACISHTYPE_DEBUG() << "shift tap spoiled by " << cause;
    }
    if (&_capsTap != spare && _capsTap.Interrupt()) {
        MACISHTYPE_DEBUG() << "caps lock tap spoiled by " << cause;
    }
}

// The system's Caps Lock press and release when Shift turns Caps Lock off
// are no one's gesture; a Shift tap under way takes the toggle they made as
// its own.
bool TextService::TakeShiftLockEcho(WPARAM wparam) {
    if (!ShiftLockEcho(wparam)) {
        return false;
    }
    BYTE keys[256] = {};
    if (GetKeyboardState(keys)) {
        _shiftTapKeyState[VK_CAPITAL] = keys[VK_CAPITAL];
    }
    return true;
}

// Shift and Caps Lock each rule out a tap of the other.
void TextService::TapKeyDown(WPARAM wparam, LPARAM lparam) {
    if (wparam == VK_CAPITAL) {
        InterruptTaps("caps lock", &_capsTap);
        CapsTapPress(lparam);
    } else if (IsShift(wparam)) {
        InterruptTaps("shift", &_shiftTap);
        ShiftTapPress(lparam);
    } else {
        InterruptTaps("a key");
        if (wparam != VK_SPACE && !IsStateOnlyKey(wparam) &&
            KeyHeld(VK_SHIFT)) {
            _shiftUsed = true;
        }
    }
    UpdateClickWatch();
}

void TextService::TapKeyUp(WPARAM wparam, LPARAM lparam, bool test) {
    if (wparam == VK_CAPITAL) {
        InterruptTaps("caps lock", &_capsTap);
        // A release that says its key was not down, with no press heard:
        // see CapsReleaseOnly. A press that was heard can end in one too,
        // when the keys sent to put Caps Lock back released it early.
        if (!_capsTap.Down() && !IsRepeat(lparam)) {
            CapsReleaseOnly(test);
        } else {
            CapsTapRelease();
        }
    } else if (IsShift(wparam)) {
        InterruptTaps("shift", &_shiftTap);
        ShiftTapRelease();
        if (!KeyHeld(VK_SHIFT)) {
            _shiftUsed = false;
        }
    } else {
        InterruptTaps("a key");
    }
    UpdateClickWatch();
}

void TextService::ShiftTapPress(LPARAM lparam) {
    bool fresh = _shiftTap.Press(IsRepeat(lparam), GetTickCount64());
    // The other Shift joining in arrives flagged as a repeat, VK_SHIFT being
    // down already, and whichever of the two goes up first is never
    // reported: both down is the only sign of it.
    if (KeyHeld(VK_LSHIFT) && KeyHeld(VK_RSHIFT)) {
        InterruptTaps("the other shift");
        return;
    }
    // Any unflagged press starts a new hold, even one the tap takes for a
    // repeat: the last hold's release may have gone unheard, as the system's
    // layout hotkey lets only one of a chord's key-ups through.
    if (!IsRepeat(lparam)) {
        _shiftUsed = false;
    }
    if (!fresh) {
        return;
    }
    // With Ctrl it is our own chord, with Alt or Win a shortcut; with a
    // mouse button, a drag.
    if (MenuOpen() || ShortcutModifierHeld() || MouseButtonHeld()) {
        _shiftTap.Interrupt();
        return;
    }
    // Which Shift it is, from the thread's key state: some hosts leave the
    // scan code out.
    _shiftTapSide = KeyHeld(VK_LSHIFT)   ? ShiftSide::Left
                    : KeyHeld(VK_RSHIFT) ? ShiftSide::Right
                                         : ShiftSide::Unknown;
    GetKeyboardState(_shiftTapKeyState);
    MACISHTYPE_DEBUG() << "shift tap armed";
}

// With Shift it is Caps Lock itself; with the others, a shortcut or a drag.
bool TextService::CapsTapRuledOut() {
    return MenuOpen() || KeyHeld(VK_SHIFT) || ShortcutModifierHeld() ||
           MouseButtonHeld();
}

void TextService::CapsTapPress(LPARAM lparam) {
    if (!_capsTap.Press(IsRepeat(lparam), GetTickCount64())) {
        return;
    }
    if (CapsTapRuledOut()) {
        _capsTap.Interrupt();
        return;
    }
    bool scanCode = KeyIdentity(lparam) != 0;
    _capsRestore.Pressed(CapsLockOn(), scanCode);
    GetKeyboardState(_capsTapKeyState);
    MACISHTYPE_DEBUG() << "caps lock tap armed"
                       << (scanCode ? "" : " (no scan code)");
}

// The settings are read only on a release, for a tap that is complete: a
// Shift press that ends up typing a capital reads no registry.
void TextService::ShiftTapRelease() {
    std::optional<uint64_t> held = _shiftTap.Lift(GetTickCount64());
    if (!held || MenuOpen()) {
        return;
    }
    TextServiceSettings settings = ReadTextServiceSettings();
    if (!ShiftTapSwitches(settings.alphanumericModeKey, _shiftTapSide)) {
        return;
    }
    if (HeldTooLong(*held, settings)) {
        MACISHTYPE_DEBUG() << "shift held too long to tap";
        return;
    }
    if (int key = MovedKey(_shiftTapKeyState,
                           [](int candidate) { return IsShift(candidate); });
        key >= 0) {
        MACISHTYPE_DEBUG() << "shift tap spoiled by key state " << key;
        return;
    }
    MACISHTYPE_DEBUG() << "shift tap";
    SwitchMode(!_alphanumeric, "shift");
}

// Held past the limit, it was Caps Lock itself, and the toggle the press
// made stands.
void TextService::CapsTapRelease() {
    std::optional<uint64_t> held = _capsTap.Lift(GetTickCount64());
    if (!held || MenuOpen()) {
        return;
    }
    TextServiceSettings settings = ReadTextServiceSettings();
    if (settings.alphanumericModeKey != AlphanumericModeKey::CapsLock) {
        return;
    }
    if (HeldTooLong(*held, settings)) {
        MACISHTYPE_DEBUG() << "caps lock held too long to tap";
        return;
    }
    // A Shift sent to put an earlier tap's Caps Lock back moves Shift's
    // entries; a Shift of the user's would have ruled the tap out already.
    if (int key = MovedKey(_capsTapKeyState,
                           [](int candidate) {
                               return candidate == VK_CAPITAL ||
                                      IsShift(candidate);
                           });
        key >= 0) {
        MACISHTYPE_DEBUG() << "caps lock tap spoiled by key state " << key;
        return;
    }
    MACISHTYPE_DEBUG() << "caps lock tap";
    RestoreCapsLock();
    SwitchMode(!_alphanumeric, "capsLock");
}

// Where Shift turns Caps Lock off, a press on Caps Lock already on toggles
// nothing and comes with no key-down at all, only a release that says the
// key was not down: a tap however long it was held, with nothing to put
// back. With no press seen, nothing typed while it was down rules it out.
// A host may show that release to the test sink and then the real one; it
// switches once.
void TextService::CapsReleaseOnly(bool test) {
    if (std::exchange(_capsReleaseOnlyTaken, false) && !test) {
        return;
    }
    if (CapsTapRuledOut()) {
        return;
    }
    if (ReadTextServiceSettings().alphanumericModeKey !=
            AlphanumericModeKey::CapsLock ||
        !ShiftTurnsCapsLockOff()) {
        return;
    }
    _capsReleaseOnlyTaken = test;
    MACISHTYPE_DEBUG() << "caps lock tap, release only";
    SwitchMode(!_alphanumeric, "capsLock");
}

// Ahead of the switch, which takes a pipe round trip: keys queued behind
// the release go by the thread's key state, set here at once, while the
// keys sent go round the input stream for every other thread and the
// keyboard light.
void TextService::RestoreCapsLock() {
    uint64_t now = GetTickCount64();
    if (!_capsRestore.MaySend(now)) {
        MACISHTYPE_ERROR() << "caps lock restore withheld: the keys sent "
                              "before have not come back";
        return;
    }
    std::optional<CapsLockRestore::Plan> plan =
        _capsRestore.Undo(CapsLockOn(), ShiftTurnsCapsLockOff());
    if (!plan) {
        return;
    }
    bool shift = plan->key == CapsLockRestore::Key::Shift;
    // A Shift sent while the user holds a modifier would release their
    // Shift or complete a shortcut with the other ones; a Shift already
    // held turns Caps Lock off by itself.
    if (shift && (AsyncKeyHeld(VK_SHIFT) || AsyncKeyHeld(VK_CONTROL) ||
                  AsyncKeyHeld(VK_MENU) || AsyncKeyHeld(VK_LWIN) ||
                  AsyncKeyHeld(VK_RWIN))) {
        MACISHTYPE_DEBUG() << "caps lock restore left to the keys held";
        return;
    }
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = shift ? VK_SHIFT : VK_CAPITAL;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    UINT sent = SendInput(2, inputs, sizeof(INPUT));
    if (sent == 1) {
        // The press went alone; the key must not stay down.
        sent += SendInput(1, &inputs[1], sizeof(INPUT));
    }
    if (sent == 0) {
        MACISHTYPE_ERROR() << "caps lock restore not sent, error "
                           << GetLastError();
        return;
    }
    _capsRestore.Sent(*plan, now);
    if (sent != 2) {
        MACISHTYPE_ERROR() << "caps lock restore release not sent, error "
                           << GetLastError();
        return;
    }
    SetCapsLockOn(plan->on);
    MACISHTYPE_DEBUG() << "caps lock restore sent "
                       << (shift ? "shift" : "caps lock") << ", caps lock "
                       << (plan->on ? "on" : "off");
}

bool TextService::HearRestoreKey(WPARAM wparam, LPARAM lparam, bool down) {
    CapsLockRestore::Key key;
    if (wparam == VK_CAPITAL) {
        key = CapsLockRestore::Key::CapsLock;
    } else if (IsShift(wparam)) {
        key = CapsLockRestore::Key::Shift;
    } else {
        return false;
    }
    CapsLockRestore::Verdict verdict = _capsRestore.Hear(
        key, down, KeyIdentity(lparam) != 0, GetTickCount64());
    if (!verdict.ours) {
        return false;
    }
    if (verdict.toggleBack) {
        SetCapsLockOn(!CapsLockOn());
    }
    MACISHTYPE_DEBUG() << "caps lock restore key " << (down ? "down" : "up")
                       << " back";
    return true;
}

void TextService::BackfillEndOp() {
    if (_alphanumeric && _composition != nullptr && _pulledRender.empty()) {
        MACISHTYPE_DEBUG() << "local end op synthesized";
        _pulledRender.push_back({RenderOp::Kind::End});
    }
}

void TextService::DiscardPressCaches() {
    _pendingVerdicts.clear();
    StopCandidateTracking();
}

void TextService::QueueRenderOps(const JsonValue &reply) {
    const JsonValue *render = reply.Field("render");
    if (render == nullptr) {
        return;
    }
    std::vector<RenderOp> ops = ParseRenderOps(*render);
    _pulledRender.insert(_pulledRender.end(),
                         std::make_move_iterator(ops.begin()),
                         std::make_move_iterator(ops.end()));
}

void TextService::ApplyPulledToBestContext() {
    if (_currentContext != nullptr) {
        RequestApplyPulled(_currentContext);
        return;
    }
    if (ITfContext *context = FocusedContext()) {
        RequestApplyPulled(context);
        context->Release();
    }
}

ITfContext *TextService::FocusedContext() const {
    ITfDocumentMgr *document = nullptr;
    if (_threadMgr == nullptr || FAILED(_threadMgr->GetFocus(&document)) ||
        document == nullptr) {
        return nullptr;
    }
    ITfContext *context = nullptr;
    document->GetTop(&context);
    document->Release();
    return context;
}

std::wstring TextService::SelectedText() {
    ITfContext *context = FocusedContext();
    if (context == nullptr) {
        return {};
    }
    auto text = std::make_shared<std::wstring>();
    if (!KeyboardOff(context)) {
        if (ITfContext *behind = ContextBehind(context)) {
            context->Release();
            context = behind;
        }
        RunEditSession(
            context, TF_ES_SYNC | TF_ES_READ,
            [context, text](TfEditCookie cookie) {
                TF_SELECTION selection = {};
                ULONG fetched = 0;
                if (FAILED(context->GetSelection(cookie, TF_DEFAULT_SELECTION,
                                                 1, &selection, &fetched)) ||
                    fetched == 0 || selection.range == nullptr) {
                    return;
                }
                wchar_t units[c_MaxSelectedUnits];
                ULONG count = 0;
                if (SUCCEEDED(selection.range->GetText(
                        cookie, 0, units, ARRAYSIZE(units), &count))) {
                    text->assign(units, count);
                }
                selection.range->Release();
            });
    }
    context->Release();
    // The cut may leave half a surrogate pair.
    if (!text->empty() && IS_HIGH_SURROGATE(text->back())) {
        text->pop_back();
    }
    return *text;
}

void TextService::UpdateModeButton() {
    if (_button == nullptr) {
        return;
    }
    _button->UpdateState(BadgeAlphanumeric(), BadgeKeyboardOff(), _lightTheme,
                         FullwidthShown(), DisplayedLabel(), _engineName);
}

void TextService::RefreshFullwidth() {
    _fullwidthState = ReadFullwidthState();
    UpdateModeButton();
}

TextService::KeyVerdict
TextService::AlphanumericVerdict(ITfContext *context, WPARAM wparam,
                                 LPARAM lparam) const {
    KeyVerdict verdict;
    verdict.wparam = wparam;
    verdict.identity = KeyIdentity(lparam);
    // Half-width typing translates Space alone, for the toggle.
    if (context == nullptr ||
        (wparam != VK_SPACE && !_fullwidthState.alphanumeric)) {
        return verdict;
    }
    WebKeyEvent event = TranslateKeyEvent(wparam, lparam);
    if (TogglesFullwidth(event, _shiftUsed)) {
        // A held toggle repeats; only the press itself turns it over.
        verdict.handled = true;
        verdict.alphanumericToggle = !event.repeat;
        return verdict;
    }
    if (_fullwidthState.alphanumeric) {
        verdict.alphanumericText =
            fullwidthTextFor(event).value_or(std::string());
    }
    verdict.handled = !verdict.alphanumericText.empty();
    return verdict;
}

bool TextService::ToggleAlphanumericFullwidth() {
    auto reply = CallBackend(R"({"method":"toggleAlphanumericFullwidth"})");
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        MACISHTYPE_ERROR() << "alphanumeric full-width not turned over: "
                           << (reply ? *reply : std::string("no host"));
        return false;
    }
    // The broadcast saying so reaches this thread only once the key is done.
    RefreshFullwidth();
    return true;
}

void TextService::SwitchMode(bool alphanumeric, const char *source,
                             bool followed) {
    _alphanumeric = alphanumeric;
    if (alphanumeric && _sessionActive) {
        // An unreachable host leaves the composition to BackfillEndOp on
        // the next key.
        auto reply = CallBackend(DeactivateRequest(_context));
        _sessionActive = false;
        JsonValue parsed;
        if (reply && ParseJson(*reply, &parsed)) {
            QueueRenderOps(parsed);
        }
    }
    AdoptMode(source, followed);
}

void TextService::AdoptMode(const char *source, bool followed) {
    // The previous mode's per-press caches must not answer for the new
    // one, and the window visibility flag is stale (the host hides the
    // window when the session ends, with no renderId handshake).
    DiscardPressCaches();
    // Following can happen as a focus arrives, where ops for the focus
    // left must not land in the new one: they go with the focus change, or
    // land with the next key.
    if (!followed && !_pulledRender.empty()) {
        ApplyPulledToBestContext();
    }
    if (_alphanumeric) {
        // Direct input has no use for the context's layout and edit
        // sinks; the ops just queued hold their own reference to the
        // context they apply to.
        TrackContext(nullptr);
    } else {
        // A thread without a focused document does not activate here, nor
        // does one following another application: its focus or next key
        // does.
        EnsureEngineLabel();
        if (!followed && _focusedDocument != nullptr) {
            EnsureSessionActive();
        }
    }
    if (FocusedDocumentKeyboardOff()) {
        // The mode is the one a text focus returns to; that focus realigns
        // the compartment (SetKeyboardOff).
        SetKeyboardOff(true, source);
    } else {
        AlignOpenCloseValue();
    }
    UpdateModeButton();
    MACISHTYPE_DEBUG() << "mode -> " << ModeName(_alphanumeric)
                       << " (source=" << source
                       << (followed ? ", followed)" : ")");
    if (!followed) {
        PublishMode(source);
    }
}

void TextService::AdoptSharedEngine(const char *source) {
    if (!Sharing()) {
        return;
    }
    JsonValue state;
    if (!ParseJson(ReadLastUsedEngineState(), &state)) {
        return;
    }
    // There fullwidthInput is the engine's guess; a thread whose session on
    // the engine answered keeps that answer.
    bool keep = _engineFullwidthFromReply &&
                state.StringField("engine") == _engineId;
    bool fullwidthInput = _engineFullwidthInput;
    SyncModeFromReply(state, source);
    if (keep) {
        _engineFullwidthInput = fullwidthInput;
    } else {
        _engineFullwidthFromReply = false;
    }
}

void TextService::EnsureEngineLabel() {
    if (!_engineLabel.empty()) {
        return;
    }
    // The engine is the host's to pick: only the badge and name are taken.
    JsonValue state;
    if (ParseJson(ReadLastUsedEngineState(), &state)) {
        _engineLabel = Widen(state.StringField("label"));
        _engineName = Widen(state.StringField("name"));
    }
}

std::optional<JsonValue> TextService::RequestFlyout(Flyout flyout,
                                                   const char *method,
                                                   const std::string &request) {
    // No host means nothing for the flyout to offer either.
    auto reply = CallBackend(request);
    if (!reply) {
        MACISHTYPE_ERROR() << method << " rpc unreachable";
        return std::nullopt;
    }
    JsonValue parsed;
    if (!ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        MACISHTYPE_ERROR() << method << " refused: " << *reply;
        return std::nullopt;
    }
    _openFlyout = flyout;
    // A Shift or Caps Lock held through a click on the taskbar button is
    // not a tap: the click went to the shell's thread, out of this one's
    // sight.
    InterruptTaps("a flyout");
    UpdateClickWatch();
    return parsed;
}

// The flyout opens on the mode in effect, with the engines disabled where
// the keyboard is off; the Ctrl+Shift hint is left out wherever the chord
// does nothing.
std::optional<JsonValue> TextService::OpenSwitcher(POINT anchor, bool hud) {
    // Judged by the focus, as the pick will be: a click reaches here with
    // no key to have judged it. Where the keyboard is off the chord does
    // nothing more; it gets here then only past a menu that was up, or when
    // its key's context and the focus disagree.
    SettleKeyboardOff("switcher");
    if (hud && _keyboardOff) {
        return std::nullopt;
    }
    return RequestFlyout(
        Flyout::Switcher, "showSwitcher",
        ShowSwitcherRequest(_context, _messageWindow, AlphanumericInEffect(),
                            _keyboardOff, {_engineId, Sharing()},
                            !_keyboardOff && CtrlShiftCyclesEngines(),
                            Narrow(c_AlphanumericLabel),
                            Narrow(LoadModeString(IDS_MODE_ALPHANUMERIC)),
                            anchor, hud));
}

void TextService::ShowSwitcher(POINT point) {
    if (MenuOpen()) {
        // The full flyout's shield takes a second click before it gets
        // here; one during the chord's HUD, which has no shield, does land
        // and is ignored.
        return;
    }
    std::optional<JsonValue> reply = OpenSwitcher(point, false);
    if (!reply) {
        return;
    }
    AdoptEndedSession(*reply);
}

// The session goes the way a switch to alphanumeric ends it; the next key
// after the flyout closes starts one afresh.
void TextService::AdoptEndedSession(const JsonValue &reply) {
    _sessionActive = false;
    QueueRenderOps(reply);
    DiscardPressCaches();
    if (!_pulledRender.empty()) {
        ApplyPulledToBestContext();
    }
}

void TextService::ShowContextMenu(POINT point, const RECT *area) {
    if (MenuOpen()) {
        return;
    }
    // Judged by the focus, as for the switcher: a click has no key to have
    // judged it.
    SettleKeyboardOff("menu");
    std::optional<JsonValue> reply = RequestFlyout(
        Flyout::ContextMenu, "showContextMenu",
        ContextMenuRequest(_context, _messageWindow, AlphanumericInEffect(),
                           _keyboardOff, {_engineId, Sharing()}, point,
                           area));
    if (!reply) {
        return;
    }
    AdoptEndedSession(*reply);
    MACISHTYPE_DEBUG() << "context menu opened (click " << point.x << ','
                       << point.y << ", " << DescribeButton(area) << ')';
}

// The chord's switcher: the same flyout without its chrome, on the
// foreground window's monitor, and only after a pause, so a chord let go at
// once still switches unseen. The session stays up until the pick; the
// switch then ends it the way a pick from the full flyout does.
void TextService::ShowChordHud() {
    POINT anchor = {};
    RECT rect = {};
    HWND foreground = GetForegroundWindow();
    if (foreground != nullptr && GetWindowRect(foreground, &rect)) {
        anchor = {(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
    } else {
        GetCursorPos(&anchor);
    }
    if (!OpenSwitcher(anchor, true)) {
        return;
    }
    _menuChordActive = true;
    _hudClickWatch = true;
    UpdateClickWatch();
}

// The HUD has nothing under it to take a click, and the stock's goes away
// on one in the client all the same: the input area, the title bar. A tap
// gives way to a click or wheel with its key held (Shift+click extends a
// selection). This thread's mouse messages are the TIP's own to look at, so
// a thread-local hook sees them; they go through untouched.
void TextService::UpdateClickWatch() {
    bool wanted = _hudClickWatch || _shiftTap.Armed() || _capsTap.Armed();
    if (wanted == (_clickHook != nullptr)) {
        return;
    }
    if (wanted) {
        _clickHook = SetWindowsHookExW(WH_MOUSE, &TextService::ClickHookProc,
                                       nullptr, GetCurrentThreadId());
        if (_clickHook != nullptr) {
            t_clickWatcher = this;
        } else {
            MACISHTYPE_DEBUG() << "click hook unavailable";
        }
        return;
    }
    UnhookWindowsHookEx(_clickHook);
    _clickHook = nullptr;
    if (t_clickWatcher == this) {
        t_clickWatcher = nullptr;
    }
}

// Leaves the hook in place: the next key event takes it down.
LRESULT CALLBACK TextService::ClickHookProc(int code, WPARAM wparam,
                                            LPARAM lparam) {
    TextService *watcher = t_clickWatcher;
    if (code == HC_ACTION && watcher != nullptr) {
        switch (wparam) {
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
        case WM_NCLBUTTONDOWN:
        case WM_NCRBUTTONDOWN:
        case WM_NCMBUTTONDOWN:
        case WM_NCXBUTTONDOWN:
            if (watcher->_hudClickWatch && watcher->_messageWindow != nullptr) {
                PostMessageW(watcher->_messageWindow, c_MenuClickMessage, 0, 0);
            }
            [[fallthrough]];
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            watcher->InterruptTaps("the mouse");
            break;
        default:
            break;
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void TextService::OnMenuClick() { DismissMenu("click"); }

void TextService::MenuClosed() {
    _openFlyout = Flyout::None;
    _menuChordActive = false;
    _hudClickWatch = false;
    UpdateClickWatch();
}

void TextService::OnMenuEvent() {
    auto reply = CallBackend(MenuOwnerRequest("pullMenu", _messageWindow));
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed)) {
        MenuClosed();
        return;
    }
    const JsonValue *events = parsed.Field("events");
    if (events == nullptr || !events->IsArray()) {
        return;
    }
    for (const JsonValue &event : events->items) {
        const std::string &kind = event.StringField("event");
        if (kind == "closed") {
            MenuClosed();
            continue;
        }
        if (kind == "lookup") {
            std::wstring text = SelectedText();
            MACISHTYPE_DEBUG() << "looking up " << text.size()
                               << " selected unit(s)";
            CallBackend(OpenLookupRequest(_messageWindow, text), true);
            continue;
        }
        if (kind != "picked") {
            continue;
        }
        // Nothing switches where the keyboard is off, judged by the focus
        // at the pick; a change of the keyboard while the switcher was up
        // took it down, and a pick from it no longer counts.
        SettleKeyboardOff("switcher");
        if (_openFlyout != Flyout::Switcher || _keyboardOff) {
            continue;
        }
        // Alphanumeric is this thread's own. An engine pick always goes to
        // the host, which knows the engine the session runs: one picked
        // again stays as it was, and still counts as the one last used.
        if (event.BoolField("alphanumeric")) {
            if (!_alphanumeric) {
                SwitchMode(true, "menu");
            }
            continue;
        }
        const std::string &engine = event.StringField("engine");
        if (engine.empty()) {
            continue;
        }
        ApplyModeReply(CallBackend(MenuSelectRequest(engine, _context)),
                       "menu");
    }
}

void TextService::MenuKeyDown(WPARAM wparam) {
    // A key with Ctrl, Alt or Win on it is a shortcut, not navigation: taken
    // like the rest, and nothing more. That leaves a chord in progress with
    // only the chord itself; Escape could not help anyway, since Ctrl+Esc
    // is the system's and opens Start before anything reaches us.
    if (ShortcutModifierHeld()) {
        return;
    }
    static constexpr std::pair<WPARAM, const char *> c_Keys[] = {
        {VK_UP, "up"},       {VK_DOWN, "down"},    {VK_LEFT, "left"},
        {VK_RIGHT, "right"}, {VK_TAB, "tab"},      {VK_RETURN, "enter"},
        {VK_SPACE, "enter"}, {VK_ESCAPE, "escape"},
    };
    for (const auto &[virtualKey, name] : c_Keys) {
        if (virtualKey == wparam) {
            MenuKey(name);
            return;
        }
    }
}

void TextService::MenuKey(const char *key) {
    // Choosing a row may have the host open the settings app, whose window
    // comes forward only if the host may hand the foreground on.
    bool mayChoose = std::string_view(key) == "enter";
    if (!CallBackend(MenuKeyRequest(_messageWindow, key), mayChoose)) {
        // A flyout on a host that is gone is not up any more.
        MACISHTYPE_ERROR() << "menuKey rpc unreachable";
        MenuClosed();
    }
}

// The chord moves the flyout's selection the way Win+Space moves the stock
// one's; the switch itself waits for both modifiers to come up, like
// Alt+Tab.
void TextService::MenuChordReleaseCheck() {
    if (!_menuChordActive || KeyHeld(VK_CONTROL) || KeyHeld(VK_SHIFT)) {
        return;
    }
    _menuChordActive = false;
    MenuKey("chordReleased");
}

void TextService::DismissMenu(const char *source) {
    if (!MenuOpen()) {
        return;
    }
    MenuClosed();
    CallBackend(MenuOwnerRequest("dismissMenu", _messageWindow));
    MACISHTYPE_DEBUG() << "flyout dismissed (source=" << source << ")";
}

void TextService::OnThemeChanged() {
    _lightTheme = TaskbarUsesLightTheme();
    UpdateModeButton();
}

void TextService::OnDisplayChanged() {
    if (_button != nullptr) {
        _button->Refresh(TF_LBI_ICON);
    }
}

void TextService::OnTextServiceSettingsChanged() {
    bool wasSharing = Sharing();
    UpdateSharing(ReadTextServiceSettings().shareInputMode);
    AdoptSharedEngine("broadcast");
    RefreshFullwidth();
    if (_button != nullptr) {
        _button->Refresh(TF_LBI_TOOLTIP);
    }
    if (!wasSharing && Sharing()) {
        // Sharing just turned on: a shared mode still set is taken; with
        // none, the next application to gain the focus sets it.
        FollowSharedMode("sharing");
    }
}

void TextService::FireChord(const char *phase) {
    MACISHTYPE_INFO() << "chord fired (phase=" << phase << ")";
    // The input method's menu goes the way a click elsewhere takes it, and
    // the chord then does what it does with nothing up: a quick one switches
    // unseen, a held one brings up the HUD.
    if (_openFlyout == Flyout::ContextMenu) {
        DismissMenu("chord");
    }
    if (MenuOpen()) {
        _menuChordActive = true;
        MenuKey("chordNext");
        return;
    }
    ShowChordHud();
}

long TextService::ReadOpenCloseValue() {
    if (_openCloseCompartment == nullptr) {
        return -1;
    }
    return CompartmentValue(_openCloseCompartment).value_or(-1);
}

long TextService::AlignOpenCloseValue() {
    long observed = ReadOpenCloseValue();
    long desired = ModeValue(_alphanumeric);
    if (observed != desired) {
        WriteOpenCloseValue(desired);
    }
    return observed;
}

void TextService::WriteOpenCloseValue(long value) {
    if (_openCloseCompartment == nullptr) {
        return;
    }
    SetCompartmentValue(_openCloseCompartment, _clientId, value);
}

// The open/close compartment is shared with every other text service on
// the thread, so whatever it holds on activation is their state, not this
// one's -- an IME that was active in between leaves it open. The mode this
// service was left in is the authority, or on its first activation the
// user's default input mode, or the shared mode where every application
// shares one; the compartment is brought in line with it, which is also
// what keeps the system's Ctrl+Space toggling away from the state on
// display (it treats an empty compartment as open).
void TextService::SeedMode(const TextServiceSettings &settings) {
    std::optional<bool> shared = SharedMode();
    if (shared) {
        _alphanumeric = *shared;
    } else if (!_activatedBefore) {
        _alphanumeric =
            settings.defaultInputMode == DefaultInputMode::Alphanumeric;
    }
    _activatedBefore = true;
    long observed = AlignOpenCloseValue();
    MACISHTYPE_INFO() << "mode seed " << ModeName(_alphanumeric)
                      << (shared ? " (shared" : " (own") << ", compartment was "
                      << observed << ")";
}

bool TextService::ThreadFocused() const {
    BOOL threadFocus = FALSE;
    if (_threadMgr != nullptr) {
        _threadMgr->IsThreadFocus(&threadFocus);
    }
    return threadFocus != FALSE;
}

bool TextService::UserIsHere() const {
    return (_focusedDocument != nullptr || ThreadFocused()) &&
           !FocusElsewhere();
}

bool TextService::FocusedDocumentKeyboardOff() const {
    bool noDocument = false;
    return FocusKeyboardOff(nullptr, &noDocument) && !noDocument;
}

void TextService::UpdateSharing(bool share) {
    if (share == Sharing() || _threadMgr == nullptr) {
        return;
    }
    if (!share) {
        StopSharing(true);
        return;
    }
    ITfCompartmentMgr *globals = nullptr;
    HRESULT hr = _threadMgr->GetGlobalCompartment(&globals);
    if (SUCCEEDED(hr)) {
        hr = globals->GetCompartment(c_SharedInputModeCompartment,
                                     &_sharedCompartment);
        globals->Release();
    }
    if (FAILED(hr) || _sharedCompartment == nullptr) {
        // Tried again on every broadcast; logged once per error.
        HRESULT error = FAILED(hr) ? hr : E_POINTER;
        if (std::exchange(_sharingError, error) != error) {
            MACISHTYPE_ERROR() << "cannot open the shared input mode, hr="
                               << LogHex(error);
        }
        _sharedCompartment = nullptr;
        return;
    }
    _sharingError = S_OK;
    // Before any read of the value, so no change slips in between.
    _sharedSinkCookie =
        AdviseSinkOn(_sharedCompartment, IID_ITfCompartmentEventSink,
                     static_cast<ITfCompartmentEventSink *>(this));
    MACISHTYPE_DEBUG() << "sharing the input mode " << ProcessTag();
}

void TextService::StopSharing(bool clear) {
    if (!Sharing()) {
        return;
    }
    UnadviseSinkOn(_sharedCompartment, &_sharedSinkCookie);
    // Every sharing thread hears the setting go off; the first one clears
    // the value, which the others then find gone. ClearCompartment leaves a
    // global compartment as it was.
    if (clear && CompartmentValue(_sharedCompartment)) {
        VARIANT empty;
        VariantInit(&empty);
        HRESULT hr = _sharedCompartment->SetValue(_clientId, &empty);
        if (hr != S_OK) {
            MACISHTYPE_ERROR() << "shared input mode not cleared, hr="
                               << LogHex(hr);
        }
    }
    _sharedCompartment->Release();
    _sharedCompartment = nullptr;
    MACISHTYPE_DEBUG() << "not sharing the input mode " << ProcessTag();
}

std::optional<bool> TextService::SharedMode() const {
    std::optional<long> value =
        Sharing() ? CompartmentValue(_sharedCompartment) : std::nullopt;
    return value ? std::optional<bool>(*value == 0) : std::nullopt;
}

void TextService::PublishMode(const char *source) {
    // The keyboard is judged now: a switch posted to this thread (no
    // engine) can land after the focus moved to a password field. A value
    // the shared mode already holds would notify only this thread.
    if (!Sharing() || FocusedDocumentKeyboardOff() ||
        SharedMode() == _alphanumeric) {
        return;
    }
    // S_FALSE too is a refusal, for a type the compartment does not take.
    HRESULT hr = SetCompartmentValue(_sharedCompartment, _clientId,
                                     ModeValue(_alphanumeric));
    if (hr != S_OK) {
        MACISHTYPE_ERROR() << "shared input mode not stored, hr="
                           << LogHex(hr);
        return;
    }
    MACISHTYPE_DEBUG() << "shared mode <- " << ModeName(_alphanumeric)
                       << " (source=" << source << ")";
}

void TextService::FollowSharedMode(const char *source) {
    // This thread's own write comes back here inside SetValue, equal.
    std::optional<bool> shared = SharedMode();
    if (shared && *shared != _alphanumeric) {
        FollowMode(*shared, source);
    }
}

void TextService::ReconcileSharedMode(const char *source) {
    std::optional<bool> shared = SharedMode();
    if (!shared) {
        // The first application of the session to gain the focus, or the
        // first since sharing turned on, sets the shared mode (none is set
        // either while this thread does not share).
        PublishMode(source);
    } else if (*shared != _alphanumeric) {
        FollowMode(*shared, source);
    }
}

void TextService::FollowMode(bool alphanumeric, const char *source) {
    // The flyout showed a mode that is no longer this thread's.
    DismissMenu(source);
    SwitchMode(alphanumeric, source, true);
}

// The system's Ctrl+Space handler never reaches the key sink: it toggles
// the thread's open/close compartment instead, and this sink is where the
// press actually arrives.
STDMETHODIMP TextService::OnChange(REFGUID rguid) {
    if (IsEqualGUID(rguid, c_SharedInputModeCompartment)) {
        FollowSharedMode("shared");
        return S_OK;
    }
    if (!IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
        return S_OK;
    }
    long value = ReadOpenCloseValue();
    if (value < 0) {
        return S_OK;
    }
    bool alphanumeric = value == 0;
    if (alphanumeric == _alphanumeric) {
        // The echo of our own write, or a same-value rewrite.
        return S_OK;
    }
    bool here = UserIsHere();
    MACISHTYPE_DEBUG() << "openclose value=" << value
                       << " here=" << (here ? 1 : 0);
    // An external value change is the earliest sign the system hotkey
    // just consumed a key mid-chord.
    ResetKeyGestures();
    // Judged from the live focus, as the keys judge from their own context,
    // whatever the thread focus says: it trails the document focus
    // (OnSetThreadFocus). Only a document with the keyboard off holds the
    // mode; a write with no document in focus is an application's own
    // (IMM's open status set as its focus moves) and stands.
    bool noDocument = false;
    bool keyboardOff = FocusKeyboardOff(nullptr, &noDocument);
    if (keyboardOff && !noDocument) {
        // The system flips the compartment even where the keyboard is off;
        // the built-in IME's mode stays put there, and so does this one.
        // The compartment is left as it is (whoever wrote it may write it
        // again); marking the keyboard off has the next text focus realign
        // it (SetKeyboardOff).
        MACISHTYPE_DEBUG() << "mode held while the keyboard is off";
        SetKeyboardOff(true, "compartment");
        return S_OK;
    }
    // The flyout showed a mode that is no longer this thread's. Where the
    // user is, a shared mode takes the switch, the application's own write
    // included; elsewhere the write is the application's alone: this thread
    // follows it, the shared mode does not, and the next focus gain brings
    // back the shared one.
    DismissMenu("compartment");
    SwitchMode(alphanumeric, "compartment", !here);
    // After the switch, so a realignment finds nothing to write.
    SetKeyboardOff(keyboardOff, "compartment");
    return S_OK;
}

void TextService::ApplyModeReply(std::optional<std::string> reply,
                                 const char *source) {
    if (!reply) {
        // The session engine could not follow; the next key's activate
        // realigns it (the mode itself already lives in this thread).
        _sessionActive = false;
        MACISHTYPE_ERROR() << "mode rpc unreachable (source=" << source
                           << ")";
        return;
    }
    JsonValue parsed;
    if (!ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        MACISHTYPE_ERROR() << "mode reply rejected (source=" << source
                           << ")";
        return;
    }
    SyncModeFromReply(parsed, source);
    if (parsed.BoolField("kept") && !_alphanumeric && _sessionActive) {
        // The running session already had the engine picked and goes on
        // as it was, its composition and candidates included; the echo
        // may still have news for the badge. The pick still sets a shared
        // mode none has set yet.
        UpdateModeButton();
        PublishMode(source);
        return;
    }
    // A switch always lands on an engine.
    _alphanumeric = false;
    if (!parsed.BoolField("rebuilt")) {
        // The host had no session for this context: it does not know it
        // (a host restart, or a thread that never activated), or it ended
        // the session when its engine went away. The echo is fine, the
        // session is not: the next activate starts one.
        _sessionActive = false;
        _engineFullwidthFromReply = false;
        MACISHTYPE_DEBUG() << "mode reply without rebuild (source="
                           << source << ")";
    }
    QueueRenderOps(parsed);
    AdoptMode(source);
}

// Render application -------------------------------------------------------------

namespace {

ITfProperty *AttributeProperty(ITfContext *context) {
    ITfProperty *property = nullptr;
    if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &property))) {
        return nullptr;
    }
    return property;
}

} // namespace

void TextService::PaintCompositionAttributes(ITfContext *context,
                                             TfEditCookie cookie,
                                             ITfRange *range, LONG length,
                                             const RenderOp &op) {
    ITfProperty *property = AttributeProperty(context);
    if (property == nullptr) {
        return;
    }
    // Repaint from scratch: segment boundaries move between updates.
    property->Clear(cookie, range);
    LONG emphasisStart =
        std::clamp(static_cast<LONG>(op.emphasisStart), 0L, length);
    LONG emphasisEnd =
        std::clamp(static_cast<LONG>(op.emphasisEnd), 0L, length);
    if (emphasisEnd <= emphasisStart) {
        emphasisStart = 0;
        emphasisEnd = 0;
    }
    // Already ordered: the clamps above pin the emphasis range inside
    // the composition, or collapse it to nothing.
    LONG cuts[] = {0, emphasisStart, emphasisEnd, length};
    for (size_t i = 0; i + 1 < std::size(cuts); ++i) {
        LONG from = cuts[i];
        LONG to = cuts[i + 1];
        if (from >= to) {
            continue;
        }
        size_t attribute = c_ComposingAttribute;
        if (from >= emphasisStart && from < emphasisEnd) {
            attribute = c_EmphasisAttribute;
        }
        TfGuidAtom atom = _displayAttributeAtoms[attribute];
        if (atom == TF_INVALID_GUIDATOM) {
            continue;
        }
        ITfRange *segment = CloneSubRange(cookie, range, from, to);
        if (segment == nullptr) {
            continue;
        }
        VARIANT value;
        value.vt = VT_I4;
        value.lVal = static_cast<LONG>(atom);
        property->SetValue(cookie, segment, &value);
        segment->Release();
    }
    property->Release();
}

void TextService::ClearDisplayAttribute(ITfContext *context,
                                        TfEditCookie cookie,
                                        ITfRange *range) {
    ITfProperty *property = AttributeProperty(context);
    if (property == nullptr) {
        return;
    }
    property->Clear(cookie, range);
    property->Release();
}

void TextService::SetCompositionText(ITfContext *context, TfEditCookie cookie,
                                     const RenderOp &op) {
    if (op.text.empty()) {
        EndCompositionEmpty(cookie);
        return;
    }
    std::wstring text = Widen(op.text);
    if (_composition == nullptr) {
        ITfInsertAtSelection *insert = nullptr;
        if (FAILED(context->QueryInterface(
                IID_ITfInsertAtSelection,
                reinterpret_cast<void **>(&insert)))) {
            return;
        }
        ITfRange *range = nullptr;
        HRESULT hr = insert->InsertTextAtSelection(cookie, TF_IAS_QUERYONLY,
                                                   nullptr, 0, &range);
        insert->Release();
        if (FAILED(hr) || range == nullptr) {
            return;
        }
        ITfContextComposition *contextComposition = nullptr;
        if (FAILED(context->QueryInterface(
                IID_ITfContextComposition,
                reinterpret_cast<void **>(&contextComposition)))) {
            range->Release();
            return;
        }
        hr = contextComposition->StartComposition(
            cookie, range, static_cast<ITfCompositionSink *>(this),
            &_composition);
        contextComposition->Release();
        range->Release();
        if (FAILED(hr) || _composition == nullptr) {
            _composition = nullptr;
            MACISHTYPE_ERROR() << "StartComposition failed hr="
                               << LogHex(hr);
            return;
        }
    }
    ITfRange *range = nullptr;
    if (FAILED(_composition->GetRange(&range)) || range == nullptr) {
        return;
    }
    HRESULT hr = range->SetText(cookie, 0, text.c_str(),
                                static_cast<LONG>(text.size()));
    if (FAILED(hr)) {
        MACISHTYPE_ERROR() << "composition SetText failed hr=" << LogHex(hr)
                           << " length=" << text.size();
        if (CompositionEmptied(cookie)) {
            range->Release();
            EndComposition(cookie);
            return;
        }
    }
    PaintCompositionAttributes(context, cookie, range,
                               static_cast<LONG>(text.size()), op);
    CollapseSelectionAt(context, cookie, range, op.cursor);
    range->Release();
}

void TextService::CommitText(ITfContext *context, TfEditCookie cookie,
                             const std::wstring &text) {
    if (_composition == nullptr) {
        // Commit from idle: insert at the selection.
        ITfInsertAtSelection *insert = nullptr;
        if (SUCCEEDED(context->QueryInterface(
                IID_ITfInsertAtSelection,
                reinterpret_cast<void **>(&insert)))) {
            ITfRange *range = nullptr;
            insert->InsertTextAtSelection(cookie, 0, text.c_str(),
                                          static_cast<LONG>(text.size()),
                                          &range);
            if (range != nullptr) {
                // The insertion leaves the selection where it was, so the
                // next commit from idle would land ahead of this one.
                CollapseSelectionAt(context, cookie, range, std::nullopt);
                range->Release();
            }
            insert->Release();
        }
        return;
    }
    ITfRange *range = nullptr;
    if (SUCCEEDED(_composition->GetRange(&range)) && range != nullptr) {
        range->SetText(cookie, 0, text.c_str(),
                       static_cast<LONG>(text.size()));
        ClearDisplayAttribute(context, cookie, range);
        CollapseSelectionAt(context, cookie, range, std::nullopt);
        range->Release();
    }
    EndComposition(cookie);
}

void TextService::EndCompositionEmpty(TfEditCookie cookie) {
    if (_composition == nullptr) {
        return;
    }
    ITfRange *range = nullptr;
    if (SUCCEEDED(_composition->GetRange(&range)) && range != nullptr) {
        range->SetText(cookie, 0, L"", 0);
        range->Release();
    }
    EndComposition(cookie);
}

void TextService::EndComposition(TfEditCookie cookie) {
    _composition->EndComposition(cookie);
    _composition->Release();
    _composition = nullptr;
}

void TextService::ApplyRenderOps(ITfContext *context, TfEditCookie cookie,
                                 const std::vector<RenderOp> &ops,
                                 std::vector<Forward> *forwards) {
    for (const RenderOp &op : ops) {
        switch (op.kind) {
        case RenderOp::Kind::Composition:
            SetCompositionText(context, cookie, op);
            break;
        case RenderOp::Kind::Commit:
            CommitText(context, cookie, Widen(op.text));
            break;
        case RenderOp::Kind::End:
            EndCompositionEmpty(cookie);
            break;
        case RenderOp::Kind::Candidates: {
            _candidatesRenderId = op.renderId;
            _candidatesAnchorAt = op.anchorAt;
            _candidatesVisible = op.visible;
            _sentGeometry.reset();
            if (!op.visible) {
                Forward hide;
                AppendCandidatesForwardJson(hide.request, op.renderId, false,
                                            nullptr);
                forwards->push_back(std::move(hide));
                break;
            }
            AnchorMeasurement measured =
                MeasureAnchor(context, cookie, op.anchorAt, true);
            if (measured.fieldGone) {
                AbandonCandidates("show");
                break;
            }
            // Some hosts answer a measurement taken inside the session
            // that wrote the text from the layout they held before that
            // write, and never report the layout change that would
            // correct it; leaving the session is what corrects it.
            PostSettleAnchor();
            if (!measured.geometry) {
                // The host answered for a field it no longer shows. The
                // layout sink cannot rescue this one -- it fires with that
                // same answer -- and the message loop's turn can still land
                // before the host has switched fields; the timers cover
                // that.
                MACISHTYPE_DEBUG() << "anchor deferred, anchorAt="
                                   << op.anchorAt;
                ScheduleAnchorRetries();
                break;
            }
            MACISHTYPE_DEBUG() << "anchor measured, anchorAt=" << op.anchorAt
                               << " " << LogRect(measured.geometry->anchor);
            forwards->push_back({std::string(), measured.geometry});
            break;
        }
        }
    }
}

void TextService::DrainPulled(ITfContext *context, TfEditCookie cookie,
                              std::vector<Forward> *forwards) {
    if (_pulledRender.empty()) {
        return;
    }
    std::vector<RenderOp> ops = std::move(_pulledRender);
    _pulledRender.clear();
    ApplyRenderOps(context, cookie, ops, forwards);
}

void TextService::ApplyVerdictRender(ITfContext *context,
                                     KeyVerdict &verdict) {
    if (verdict.renderApplied) {
        return;
    }
    verdict.renderApplied = true;
    ApplyRender(context, verdict.reply, verdict.commitEdit);
}

void TextService::ApplyRender(ITfContext *context, const JsonValue &reply,
                              const CommitEdit &edit) {
    // Behind whatever was pulled earlier, in one drain; the edit goes to
    // the reply's last commit only.
    const size_t replyStart = _pulledRender.size();
    QueueRenderOps(reply);
    if (!edit.append.empty() || edit.eraseTail) {
        const auto replyEnd =
            _pulledRender.rend() - static_cast<std::ptrdiff_t>(replyStart);
        for (auto op = _pulledRender.rbegin(); op != replyEnd; ++op) {
            if (op->kind != RenderOp::Kind::Commit) {
                continue;
            }
            if (edit.eraseTail) {
                EraseLastCodePoint(&op->text);
            } else {
                op->text += edit.append;
            }
            break;
        }
    }
    DrainPulledBeforeKey(context);
}

void TextService::OnRenderPending() {
    auto reply = CallBackend(PullRenderRequest(_context));
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed)) {
        return;
    }
    QueueRenderOps(parsed);
    bool sessionEnded = parsed.BoolField("sessionEnded");
    if (sessionEnded) {
        _engineFullwidthFromReply = false;
    }
    if (sessionEnded && _sessionActive) {
        // The host ended the session when its engine went away. The thread
        // in front activates again now, to show the engine it lands on; one
        // behind must not take the session from it, and activates when it
        // comes back.
        _sessionActive = false;
        if (ThreadFocused() && _focusedDocument != nullptr) {
            EnsureSessionActive();
        }
    }
    if (_pulledRender.empty() || _currentContext == nullptr) {
        return;
    }
    RequestApplyPulled(_currentContext);
}

void TextService::RequestApplyPulled(ITfContext *context) {
    if (context == nullptr) {
        context = _currentContext;
    }
    if (context == nullptr) {
        // The ops stay queued; the next key (or doorbell) with a live
        // context drains them.
        return;
    }
    RunEditSession(context, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
                   [this, context](TfEditCookie cookie) {
                       std::vector<Forward> forwards;
                       DrainPulled(context, cookie, &forwards);
                       SendForwards(forwards);
                   });
}

void TextService::DrainPulledBeforeKey(ITfContext *context) {
    if (_pulledRender.empty()) {
        return;
    }
    auto forwards = std::make_shared<std::vector<Forward>>();
    bool applied = RunEditSession(
        context, TF_ES_SYNC | TF_ES_READWRITE,
        [this, context, forwards](TfEditCookie cookie) {
            DrainPulled(context, cookie, forwards.get());
        });
    SendForwards(*forwards);
    if (!applied) {
        // The ops land late, possibly after a key that goes on to the app.
        MACISHTYPE_NOTICE() << "pre-key drain fell back to async";
        RequestApplyPulled(context);
    }
}

namespace {

// A wrapped composition reads start-of-first-line to end-of-last, and that
// end is where the newest text is -- exactly what the window should keep
// clear of -- so an end to the left of the anchor is deliberately allowed.
std::optional<CompositionExtent>
CompositionSpan(ITfContextView *view, TfEditCookie cookie, ITfRange *range,
                const RECT &anchor, HWND reference) {
    RECT whole = {};
    BOOL clipped = FALSE;
    HRESULT hr = view->GetTextExt(cookie, range, &whole, &clipped);
    if (FAILED(hr)) {
        MACISHTYPE_DEBUG() << "composition span unmeasurable hr=" << LogHex(hr);
        return std::nullopt;
    }
    if (whole.right <= whole.left) {
        MACISHTYPE_DEBUG() << "composition span rejected, no width "
                           << LogRect(whole);
        return std::nullopt;
    }
    if (whole.left > anchor.left) {
        MACISHTYPE_DEBUG() << "composition span rejected, starts after the "
                              "anchor " << LogRect(whole);
        return std::nullopt;
    }
    ToPhysical(reference, &whole);
    return CompositionExtent{whole.left, whole.right};
}

// A rect in a window's client coordinates, in the host's screen space.
RECT ClientToScreenRect(HWND window, RECT rect) {
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT *>(&rect), 2);
    return rect;
}

struct Caret {
    RECT rect;
    HWND window;
};

// The system caret in the host's coordinate space.
std::optional<Caret> SystemCaret() {
    GUITHREADINFO info = {sizeof(info)};
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &info) ||
        info.hwndCaret == nullptr) {
        return std::nullopt;
    }
    return Caret{ClientToScreenRect(info.hwndCaret, info.rcCaret),
                 info.hwndCaret};
}

constexpr LONG c_MaxCellWidthInLineHeights = 3;

// msftedit's RichEdit in its default IMM mode, reached through CUAS, answers
// every range, the whole composition included, with the box from the caret
// to the field's right edge; only the caret in it is real. Such a box starts
// on the caret and is wider than any code unit or, near the edge, ends on it.
// Truthful hosts start a cell on the caret only when the cursor precedes it,
// and hosts answering with the whole run start it at the composition. Only
// a CUAS context, which is transitory, is asked.
bool AnswersWithCaretOnly(const RECT &cell) {
    std::optional<Caret> caret = SystemCaret();
    if (!caret) {
        return false;
    }
    bool startsOnCaret = std::abs(cell.left - caret->rect.left) <= 1;
    bool onCaretLine =
        caret->rect.top < cell.bottom && caret->rect.bottom > cell.top;
    if (!startsOnCaret || !onCaretLine) {
        return false;
    }
    if (cell.right - cell.left >
        (cell.bottom - cell.top) * c_MaxCellWidthInLineHeights) {
        return true;
    }
    RECT field = {};
    GetClientRect(caret->window, &field);
    field = ClientToScreenRect(caret->window, field);
    return cell.right >= field.right - 2 && cell.right <= field.right;
}

// GetText reads no more than its buffer holds, and may read less before the
// end, so a range is read in chunks, each moving a clone's start past what it
// read, until a read comes back empty. The cap guards against a store whose
// start never moves.
constexpr int c_MaxRangeChunks = 64;

HRESULT RangeLength(ITfRange *range, TfEditCookie cookie, ULONG *length) {
    *length = 0;
    ITfRange *rest = nullptr;
    HRESULT hr = range->Clone(&rest);
    if (FAILED(hr) || rest == nullptr) {
        return hr;
    }
    wchar_t chunk[256];
    for (int i = 0; i < c_MaxRangeChunks; ++i) {
        ULONG read = 0;
        hr = rest->GetText(cookie, TF_TF_MOVESTART, chunk, ARRAYSIZE(chunk),
                           &read);
        if (FAILED(hr) || read == 0) {
            break;
        }
        *length += read;
    }
    rest->Release();
    return hr;
}

// The line rect of a one-code-unit range at anchorAt (collapsed ranges
// measure unreliably in some apps; the shift clamps anchorAt naturally),
// converted to physical pixels.
bool CompositionAnchorExtent(ITfComposition *composition, ITfContext *context,
                             TfEditCookie cookie, int anchorAt, bool strict,
                             RECT *extent,
                             std::optional<CompositionExtent> *span) {
    ITfRange *range = nullptr;
    if (FAILED(composition->GetRange(&range)) || range == nullptr) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: no composition range";
        return false;
    }
    ULONG length = 0;
    HRESULT textResult = RangeLength(range, cookie, &length);
    if (length == 0) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: empty composition hr="
                           << LogHex(textResult);
        range->Release();
        return false;
    }
    bool pastEnd = anchorAt >= static_cast<int>(length);
    int clamped = std::clamp(anchorAt, 0, static_cast<int>(length) - 1);
    ITfRange *anchor = CloneSubRange(cookie, range, clamped, clamped + 1);
    if (anchor == nullptr) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: subrange clone failed";
        range->Release();
        return false;
    }
    ITfContextView *view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || view == nullptr) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: no active view";
        range->Release();
        anchor->Release();
        return false;
    }
    BOOL clipped = FALSE;
    HRESULT extentResult = view->GetTextExt(cookie, anchor, extent, &clipped);
    // Apps that answer before their layout is current hand back a
    // degenerate box (screen corner, zero height); the line height is
    // what places the panel, so require it.
    bool got = SUCCEEDED(extentResult) && extent->bottom > extent->top;
    if (!got) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: GetTextExt hr="
                           << LogHex(extentResult) << " " << LogRect(*extent);
    } else if (IsTransitoryContext(context) && AnswersWithCaretOnly(*extent)) {
        MACISHTYPE_DEBUG() << "anchor unmeasurable: caret-only answer "
                           << LogRect(*extent);
        got = false;
    }
    if (got) {
        if (pastEnd) {
            // The contract allows anchoring past the last character; the
            // measured cell is that character, so its right edge is the
            // anchor position (macOS parity).
            extent->left = extent->right;
        }
        HWND reference = nullptr;
        view->GetWnd(&reference);
        RECT referenceRect = {};
        RECT overlap = {};
        // A host that answers for a text field other than the focused one
        // hands back a caret that cannot belong to this view: the start
        // menu reports its taskbar search box for the first key after the
        // flyout opens. Both rects are in the host's coordinate space
        // until ToPhysical runs, so the mismatch is visible here. The log
        // names the two cases where no comparison happened rather than
        // printing a zeroed rectangle for both.
        if (reference != nullptr && strict) {
            GetWindowRect(reference, &referenceRect);
            // A caret is legitimately zero-width -- anchoring past the last
            // character collapses it on purpose -- and IntersectRect calls
            // any empty rect no intersection at all, so give it an extent.
            RECT probe = *extent;
            probe.right = std::max(probe.right, probe.left + 1);
            probe.bottom = std::max(probe.bottom, probe.top + 1);
            got = IntersectRect(&overlap, &probe, &referenceRect) != FALSE;
        }
        MACISHTYPE_DEBUG() << "GetTextExt " << LogRect(*extent)
                           << " clipped=" << (clipped != FALSE ? 1 : 0)
                           << " view="
                           << (reference == nullptr  ? std::string("none")
                               : strict              ? LogRect(referenceRect)
                                                     : std::string("unchecked"))
                           << (got ? "" : " REJECTED");
        if (got) {
            // Measured against the anchor before either is converted, so
            // both are still in the host's space.
            *span = CompositionSpan(view, cookie, range, *extent, reference);
            ToPhysical(reference, extent);
        }
    }
    view->Release();
    range->Release();
    anchor->Release();
    return got;
}

} // namespace

TextService::AnchorMeasurement
TextService::MeasureAnchor(ITfContext *context, TfEditCookie cookie,
                           int anchorAt, bool strict) {
    AnchorMeasurement measured;
    RECT extent = {};
    std::optional<CompositionExtent> span;
    if (_composition != nullptr && context != nullptr &&
        CompositionAnchorExtent(_composition, context, cookie, anchorAt, strict,
                                &extent, &span)) {
        measured.geometry = CandidateGeometry{extent, span};
        return measured;
    }
    // A host with a caret still places a window, emptied composition or
    // not: console-class hosts answer nothing else, and caret-only answers
    // carry nothing more, wherever anchorAt points.
    if (std::optional<Caret> caret = SystemCaret()) {
        extent = caret->rect;
        ToPhysical(caret->window, &extent);
        measured.geometry = CandidateGeometry{extent, std::nullopt};
        return measured;
    }
    measured.fieldGone = CompositionEmptied(cookie);
    return measured;
}

bool TextService::CompositionEmptied(TfEditCookie cookie) {
    if (_composition == nullptr) {
        return false;
    }
    ITfRange *range = nullptr;
    if (FAILED(_composition->GetRange(&range)) || range == nullptr) {
        return false;
    }
    BOOL empty = FALSE;
    HRESULT hr = range->IsEmpty(cookie, &empty);
    range->Release();
    return SUCCEEDED(hr) && empty != FALSE;
}

void TextService::TrackContext(ITfContext *context) {
    if (_currentContext == context) {
        return;
    }
    if (_currentContext != nullptr) {
        UnadviseContextSinks();
        _currentContext->Release();
    }
    _currentContext = context;
    if (_currentContext != nullptr) {
        _currentContext->AddRef();
        AdviseContextSinks();
    }
}

void TextService::AdviseContextSinks() {
    _layoutSinkCookie =
        AdviseSinkOn(_currentContext, IID_ITfTextLayoutSink,
                     static_cast<ITfTextLayoutSink *>(this));
    _textEditSinkCookie =
        AdviseSinkOn(_currentContext, IID_ITfTextEditSink,
                     static_cast<ITfTextEditSink *>(this));
}

void TextService::UnadviseContextSinks() {
    UnadviseSinkOn(_currentContext, &_textEditSinkCookie);
    UnadviseSinkOn(_currentContext, &_layoutSinkCookie);
}

// ITfTextLayoutSink ----------------------------------------------------------

namespace {

// A host that answered for a field it no longer shows corrects itself
// within a few tens of milliseconds and announces nothing, and the
// layout sink fires with that same answer, so only a re-measure of our
// own catches it. The posted settle is the first attempt and carries the
// show in practice; these cover it landing before the host switched.
// Ending the ladder with nothing measurable at all means the layout
// never settled, which is not the field having gone -- ITfTextEditSink
// reports that -- so the panel is left where it stands.
constexpr UINT_PTR c_AnchorRetryTimerBase = 0xB1;
constexpr UINT c_AnchorRetryDelaysMs[] = {25, 50};
constexpr size_t c_AnchorRetryCount = std::size(c_AnchorRetryDelaysMs);

} // namespace

void TextService::SendForwards(const std::vector<Forward> &forwards) {
    for (const Forward &forward : forwards) {
        if (!forward.show) {
            MACISHTYPE_DEBUG() << "forward " << forward.request;
            CallBackend(forward.request);
        } else if (_candidatesVisible && !_sentGeometry) {
            // A sink that fired during the session may have placed the
            // panel already, and a later op may have hidden it.
            ForwardAnchor(*forward.show);
        }
    }
}

void TextService::ForwardAnchor(const CandidateGeometry &geometry) {
    _sentGeometry = geometry;
    CancelAnchorRetries();
    std::string request;
    AppendCandidatesForwardJson(request, _candidatesRenderId, true,
                                &geometry.anchor, geometry.composition);
    MACISHTYPE_DEBUG() << "forward " << request;
    CallBackend(request);
}

// Which fields move the window is the host's to know, so any difference
// counts. The composing text's span grows with every keystroke, which is
// why the host has a path that moves the panel without redrawing it.
bool TextService::AnchorForwardDue(const CandidateGeometry &measured) const {
    return _sentGeometry != measured;
}

void TextService::PostSettleAnchor() {
    if (_messageWindow != nullptr) {
        PostMessageW(_messageWindow, c_SettleAnchorMessage, 0, 0);
    }
}

void TextService::ScheduleAnchorRetries() {
    if (_messageWindow == nullptr) {
        return;
    }
    for (size_t i = 0; i < c_AnchorRetryCount; ++i) {
        SetTimer(_messageWindow, c_AnchorRetryTimerBase + i,
                 c_AnchorRetryDelaysMs[i], nullptr);
    }
}

void TextService::CancelAnchorRetries() {
    if (_messageWindow == nullptr) {
        return;
    }
    for (size_t i = 0; i < c_AnchorRetryCount; ++i) {
        KillTimer(_messageWindow, c_AnchorRetryTimerBase + i);
    }
}

void TextService::StopCandidateTracking() {
    CancelAnchorRetries();
    _candidatesVisible = false;
    _sentGeometry.reset();
}

// The host took its text field away without ending the composition: hide
// the panel and drop the session, so the next key starts clean instead of
// appending to what the vanished field held.
void TextService::AbandonCandidates(const char *source) {
    if (!_candidatesVisible) {
        return;
    }
    MACISHTYPE_NOTICE() << "candidate surface gone, dropping the session"
                        << " (source=" << source << ")";
    // The next key re-activates, and the backend rebuilds its session on
    // activate.
    _sessionActive = false;
    DiscardPressCaches();
    // Every caller runs inside someone else's callback -- the host's own
    // edit transaction for the edit sink -- where a synchronous pipe call
    // would stall it. The state above is already consistent, so the hide
    // can leave on the next turn of the message loop.
    if (_messageWindow != nullptr) {
        PostMessageW(_messageWindow, c_HideForwardMessage,
                     static_cast<WPARAM>(_candidatesRenderId), 0);
    }
}

void TextService::OnHideForward(uint32_t renderId) {
    std::string request;
    AppendCandidatesForwardJson(request, renderId, false, nullptr);
    CallBackend(request);
}

void TextService::OnAnchorRetryTimer(UINT_PTR id) {
    if (id < c_AnchorRetryTimerBase ||
        id >= c_AnchorRetryTimerBase + c_AnchorRetryCount) {
        return;
    }
    KillTimer(_messageWindow, id);
    bool last = id - c_AnchorRetryTimerBase == c_AnchorRetryCount - 1;
    RemeasureAnchor(last ? AnchorPass::LastRetry : AnchorPass::Settle);
}

// Leaving the first measurement's session matters more than the delay: a
// host answers a measurement inside the session that wrote the text from
// the layout it had before that write.
void TextService::RemeasureAnchor(AnchorPass pass) {
    if (!_candidatesVisible || _currentContext == nullptr) {
        CancelAnchorRetries();
        return;
    }
    ITfContext *context = _currentContext;
    RunEditSession(context, TF_ES_ASYNCDONTCARE | TF_ES_READ,
                   [this, context, pass](TfEditCookie cookie) {
                       ReconcileAnchor(context, cookie, pass);
                   });
}

void TextService::ReconcileAnchor(ITfContext *context, TfEditCookie cookie,
                                  AnchorPass pass) {
    if (!_candidatesVisible) {
        return;
    }
    bool owed = !_sentGeometry;
    bool strict = !(owed && pass == AnchorPass::LastRetry);
    AnchorMeasurement measured =
        MeasureAnchor(context, cookie, _candidatesAnchorAt, strict);
    if (measured.fieldGone) {
        // The edit sink normally reports this first; a host that empties
        // the field without an edit record ends up here.
        AbandonCandidates(pass == AnchorPass::Layout ? "layout" : "retry");
        return;
    }
    if (measured.geometry) {
        bool due = AnchorForwardDue(*measured.geometry);
        MACISHTYPE_DEBUG() << "anchor re-measured "
                           << LogRect(measured.geometry->anchor)
                           << (due ? " -> forwarded" : " -> same")
                           << (owed ? " (show owed)" : "")
                           << (strict ? "" : " (unchecked)");
        if (due) {
            ForwardAnchor(*measured.geometry);
        }
        return;
    }
    if (pass == AnchorPass::Layout) {
        // Unmeasurable on the host's own notification, so the anchor it
        // holds is stale too: owe the forward again and let the ladder
        // deliver it.
        MACISHTYPE_DEBUG() << "layout re-measure unmeasurable";
        _sentGeometry.reset();
        ScheduleAnchorRetries();
    } else if (!strict) {
        MACISHTYPE_DEBUG() << "anchor retries exhausted";
    }
}

bool TextService::RunEditSession(ITfContext *context, DWORD flags,
                                 std::function<void(TfEditCookie)> body) {
    if (context == nullptr) {
        return false;
    }
    auto *session = new EditSession(this, context, std::move(body));
    const bool ownEdit = (flags & TF_ES_READWRITE) == TF_ES_READWRITE &&
                         context == _currentContext;
    const bool wasInOwnEdit = _inOwnEdit;
    _inOwnEdit = wasInOwnEdit || ownEdit;
    HRESULT sessionResult = S_OK;
    HRESULT hr =
        context->RequestEditSession(_clientId, session, flags, &sessionResult);
    _inOwnEdit = wasInOwnEdit;
    const bool ran = session->Ran();
    session->Release();
    if (FAILED(hr) || FAILED(sessionResult)) {
        if (SUCCEEDED(hr) && sessionResult == TF_E_SYNCHRONOUS) {
            MACISHTYPE_INFO() << "no synchronous edit session right now";
        } else {
            MACISHTYPE_ERROR() << "edit session failed hr=" << LogHex(hr)
                               << " session=" << LogHex(sessionResult);
        }
    }
    return ran;
}

STDMETHODIMP TextService::OnLayoutChange(ITfContext *context,
                                         TfLayoutCode lcode,
                                         ITfContextView *view) {
    (void)view;
    MACISHTYPE_DEBUG() << "OnLayoutChange lcode=" << lcode << " current="
                       << (context == _currentContext ? 1 : 0)
                       << " visible=" << (_candidatesVisible ? 1 : 0)
                       << " owed=" << (_sentGeometry ? 0 : 1);
    if (lcode != TF_LC_CHANGE || context != _currentContext) {
        return S_OK;
    }
    // Advising this sink is what makes the panel follow scrolling.
    RemeasureAnchor(AnchorPass::Layout);
    return S_OK;
}

// ITfTextEditSink -----------------------------------------------------------

// A host can take its text field away without ending the composition
// (the start menu dismissed by mouse): it empties the composition's
// range in an edit session of its own, and that edit is the only thing
// it reports. Neither thread nor document focus moves, the view window
// stays visible, and the context's status does not change.
STDMETHODIMP TextService::OnEndEdit(ITfContext *context, TfEditCookie cookie,
                                    ITfEditRecord *record) {
    (void)record;
    // This service's own writes never leave the composition empty, so the
    // question is only worth asking after the application's.
    if (context != _currentContext || _inOwnEdit || !_candidatesVisible) {
        return S_OK;
    }
    if (CompositionEmptied(cookie)) {
        AbandonCandidates("edit");
    }
    return S_OK;
}

// Composition termination ----------------------------------------------------------

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie ecWrite,
                                                  ITfComposition *composition) {
    std::string staged;
    if (auto reply = CallBackend(FocusOutRequest(_context))) {
        JsonValue parsed;
        if (ParseJson(*reply, &parsed)) {
            staged = parsed.StringField("staged");
        }
    }
    MACISHTYPE_DEBUG() << "composition terminated, staged length="
                       << staged.size();
    // The backend hid the window in focusOut; stop layout tracking.
    StopCandidateTracking();
    ITfRange *range = nullptr;
    if (composition != nullptr && SUCCEEDED(composition->GetRange(&range)) &&
        range != nullptr) {
        std::wstring stagedWide = Widen(staged);
        range->SetText(ecWrite, 0, stagedWide.c_str(),
                       static_cast<LONG>(stagedWide.size()));
        // Where the caret lands after SetText is the application's call;
        // pin it past the staged text as CommitText does.
        ITfContext *context = nullptr;
        if (SUCCEEDED(range->GetContext(&context)) && context != nullptr) {
            CollapseSelectionAt(context, ecWrite, range, std::nullopt);
            context->Release();
        }
        range->Release();
    }
    if (_composition != nullptr) {
        _composition->Release();
        _composition = nullptr;
    }
    return S_OK;
}

// ITfDisplayAttributeProvider -------------------------------------------------------

STDMETHODIMP TextService::EnumDisplayAttributeInfo(
    IEnumTfDisplayAttributeInfo **enumerator) {
    if (enumerator == nullptr) {
        return E_INVALIDARG;
    }
    auto *result = new (std::nothrow)
        MacishType::Windows::EnumDisplayAttributeInfo();
    if (result == nullptr) {
        return E_OUTOFMEMORY;
    }
    *enumerator = result;
    return S_OK;
}

STDMETHODIMP
TextService::GetDisplayAttributeInfo(REFGUID guid,
                                     ITfDisplayAttributeInfo **info) {
    if (info == nullptr) {
        return E_INVALIDARG;
    }
    const DisplayAttributeDescriptor *descriptor = FindDisplayAttribute(guid);
    if (descriptor == nullptr) {
        *info = nullptr;
        return E_INVALIDARG;
    }
    auto *result = new (std::nothrow)
        MacishType::Windows::DisplayAttributeInfo(*descriptor);
    if (result == nullptr) {
        return E_OUTOFMEMORY;
    }
    *info = result;
    return S_OK;
}

} // namespace MacishType::Windows
