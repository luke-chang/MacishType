#include "TextService.h"

#include <algorithm>
#include <functional>
#include <iterator>

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "DisplayAttribute.h"
#include "Guids.h"
#include "InputModeButton.h"
#include "WebKeymap.h"

extern LONG g_moduleRefCount; // DllMain.cpp
extern HMODULE g_module;      // DllMain.cpp

namespace MacishType::Windows {

namespace {

const char *ModeName(bool alphanumeric) {
    return alphanumeric ? "alphanumeric" : "chinese";
}

// Wraps a lambda as an ITfEditSession; edits from key handlers run
// synchronously (TF_ES_SYNC is legal there), pulled ops run
// TF_ES_ASYNCDONTCARE with the body holding its data by value.
class EditSession : public ITfEditSession {
public:
    explicit EditSession(std::function<void(TfEditCookie)> body)
        : _body(std::move(body)) {}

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
        _body(cookie);
        return S_OK;
    }

private:
    ~EditSession() = default;
    LONG _refCount = 1;
    std::function<void(TfEditCookie)> _body;
};

bool WithWriteSession(ITfContext *context, TfClientId clientId,
                      std::function<void(TfEditCookie)> body) {
    if (context == nullptr) {
        return false;
    }
    auto *session = new EditSession(std::move(body));
    HRESULT sessionResult = S_OK;
    HRESULT hr = context->RequestEditSession(
        clientId, session, TF_ES_SYNC | TF_ES_READWRITE, &sessionResult);
    if (FAILED(hr) || FAILED(sessionResult)) {
        MACISHTYPE_ERROR() << "edit session failed hr=" << LogHex(hr)
                           << " session=" << LogHex(sessionResult);
    }
    session->Release();
    return SUCCEEDED(hr) && SUCCEEDED(sessionResult);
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

std::string KeyEventRequest(const WebKeyEvent &event) {
    std::string json;
    json.reserve(256);
    json += R"({"method":"keyEvent","event":)";
    AppendWebKeyEventJson(json, event);
    json += '}';
    return json;
}

std::string ToggleAlphanumericRequest(bool active, HWND callback) {
    std::string json = R"({"method":"toggleAlphanumeric","active":)";
    json += active ? "true" : "false";
    json += R"(,"callback":)";
    json += std::to_string(HwndToWire(callback));
    json += '}';
    return json;
}

std::string CycleEngineRequest(bool active, const std::string &engineId,
                               HWND callback) {
    std::string json = R"({"method":"cycleEngine","active":)";
    json += active ? "true" : "false";
    json += R"(,"engine":")";
    AppendJsonEscaped(json, engineId);
    json += R"(","callback":)";
    json += std::to_string(HwndToWire(callback));
    json += '}';
    return json;
}

// The last chinese-engine badge label this process has seen: a fresh
// per-thread activation that inherits an open compartment needs a badge
// before its first backend contact.
SRWLOCK g_chineseLabelLock = SRWLOCK_INIT;
std::wstring g_chineseLabel;

void StoreChineseLabel(const std::wstring &label) {
    AcquireSRWLockExclusive(&g_chineseLabelLock);
    g_chineseLabel = label;
    ReleaseSRWLockExclusive(&g_chineseLabelLock);
}

std::wstring LoadChineseLabel() {
    AcquireSRWLockShared(&g_chineseLabelLock);
    std::wstring label = g_chineseLabel;
    ReleaseSRWLockShared(&g_chineseLabelLock);
    return label;
}

// The chord never needs to know which of the two arrived: held state
// comes from GetKeyState.
bool IsChordModifier(WPARAM wparam) {
    return wparam == VK_CONTROL || wparam == VK_LCONTROL ||
           wparam == VK_RCONTROL || wparam == VK_SHIFT ||
           wparam == VK_LSHIFT || wparam == VK_RSHIFT;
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

// Modifier-only presses never reach engines (contract parity: the
// macOS/fcitx5 hosts filter them before the engine), so the RPC — and its
// autorepeat while held — is skippable without behavior change.
bool IsModifierOnlyKey(WPARAM wparam) {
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
        return true;
    default:
        return false;
    }
}

// Scan code and extended flag: the bits hosts preserve between a press's
// test and down even when they re-dispatch the event.
LPARAM KeyIdentity(LPARAM lparam) { return lparam & 0x01FF0000; }

// A host that only ever tests would grow the verdict list without bound.
constexpr size_t c_MaxPendingVerdicts = 8;

constexpr wchar_t c_CallbackWindowClass[] = L"MacishTypeTipCallback";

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
            service->OnRenderPending();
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
        // The host runs at medium integrity; without this an elevated
        // app's UIPI silently filters the doorbell.
        ChangeWindowMessageFilterEx(window, DoorbellMessage(), MSGFLT_ALLOW,
                                    nullptr);
    }
    return window;
}

} // namespace

TextService::TextService() { InterlockedIncrement(&g_moduleRefCount); }

TextService::~TextService() { InterlockedDecrement(&g_moduleRefCount); }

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
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *object = static_cast<ITfKeyEventSink *>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *object = static_cast<ITfCompositionSink *>(this);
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
    MACISHTYPE_INFO() << "ActivateEx flags=" << LogHex(flags);
    _threadMgr = threadMgr;
    _threadMgr->AddRef();
    _clientId = clientId;
    _messageWindow = CreateCallbackWindow(this);

    _threadMgrSinkCookie =
        AdviseSinkOn(_threadMgr, IID_ITfThreadMgrEventSink,
                     static_cast<ITfThreadMgrEventSink *>(this));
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
    SeedMode();
    if (!_alphanumeric) {
        _engineLabel = LoadChineseLabel();
    }
    ResetChord();
    _lightTheme = TaskbarUsesLightTheme();
    ITfLangBarItemMgr *langBarMgr = nullptr;
    if (SUCCEEDED(_threadMgr->QueryInterface(
            IID_ITfLangBarItemMgr,
            reinterpret_cast<void **>(&langBarMgr)))) {
        _button = new (std::nothrow) InputModeButton(
            this, DisplayedAlphanumeric(), _lightTheme, DisplayedLabel());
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
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    MACISHTYPE_INFO() << "Deactivate";
    // Cut the window's path back in first: teardown must not re-enter
    // through a broadcast or a queued doorbell.
    if (_messageWindow != nullptr) {
        SetWindowLongPtrW(_messageWindow, GWLP_USERDATA, 0);
    }
    TrackContext(nullptr);
    ResetChord();
    // The compartment sink goes first so teardown cannot re-enter a
    // half-dismantled service.
    if (_openCloseCompartment != nullptr) {
        UnadviseSinkOn(_openCloseCompartment, &_compartmentSinkCookie);
        _openCloseCompartment->Release();
        _openCloseCompartment = nullptr;
    }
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
    if (_sessionActive) {
        CallBackend(R"({"method":"deactivate","callback":)" +
                   std::to_string(HwndToWire(_messageWindow)) + "}");
        _sessionActive = false;
    }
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
        UnadviseSinkOn(_threadMgr, &_threadMgrSinkCookie);
        _threadMgr->Release();
        _threadMgr = nullptr;
    }
    if (_composition != nullptr) {
        _composition->Release();
        _composition = nullptr;
    }
    // The same instance can be activated again: nothing from this
    // activation may leak into the next one.
    DiscardPressCaches();
    _pulledRender.clear();
    _backendReachable = true;
    _engineId.clear();
    _engineLabel.clear();
    _clientId = TF_CLIENTID_NULL;
    return S_OK;
}

// ITfThreadMgrEventSink ---------------------------------------------------------

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr *) { return S_OK; }
STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr *) { return S_OK; }

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr *focus,
                                     ITfDocumentMgr *previousFocus) {
    (void)previousFocus;
    // Presses answered under the old focus must not answer presses in the
    // new one, and their key-ups may never reach this thread.
    DiscardPressCaches();
    // A document focus change invalidates the backend session; re-activate
    // lazily on the next key (transient focus events are not trustworthy).
    if (focus != nullptr) {
        _sessionActive = false;
        // Ops pulled for the old focus must not land in the new one, and
        // the stale context must not receive mode ops either.
        _pulledRender.clear();
        TrackContext(nullptr);
    }
    ResetChord();
    return S_OK;
}

STDMETHODIMP TextService::OnPushContext(ITfContext *) { return S_OK; }
STDMETHODIMP TextService::OnPopContext(ITfContext *) { return S_OK; }

// Keys ---------------------------------------------------------------------------

std::optional<std::string>
TextService::CallBackend(const std::string &request) {
    auto reply = _pipe.Call(request);
    if (_pipe.ConsumeReconnected()) {
        // The fresh backend holds no session no matter what it replied.
        _sessionActive = false;
    }
    bool reachable = reply.has_value();
    if (reachable != _backendReachable) {
        _backendReachable = reachable;
        UpdateModeButton();
    }
    return reply;
}

void TextService::EnsureSessionActive() {
    if (_sessionActive) {
        return;
    }
    auto reply = CallBackend(R"({"method":"activate","pid":)" +
                             std::to_string(GetCurrentProcessId()) +
                             R"(,"callback":)" +
                             std::to_string(HwndToWire(_messageWindow)) +
                             R"(,"alphanumeric":)" +
                             (_alphanumeric ? "true" : "false") + "}");
    JsonValue parsed;
    _sessionActive =
        reply && ParseJson(*reply, &parsed) && parsed.BoolField("ok");
    if (_sessionActive) {
        SyncModeFromReply(parsed, "activate");
        UpdateModeButton();
    }
}

void TextService::SyncModeFromReply(const JsonValue &reply,
                                    const char *source) {
    // The mode itself is this thread's to own; the reply only names the
    // engine actually serving the session.
    const std::string &engine = reply.StringField("engine");
    if (!engine.empty() && engine != _engineId) {
        _engineId = engine;
        MACISHTYPE_DEBUG() << "engine -> " << engine << " (source="
                           << source << ")";
    }
    // Only a chinese engine's echo names the badge: a background thread
    // can flip to chinese with no RPC to fetch the label back, so the
    // alphanumeric echo must not overwrite it.
    const std::string &label = reply.StringField("label");
    if (!label.empty() &&
        !reply.BoolField("alphanumeric", _alphanumeric)) {
        _engineLabel = Widen(label);
        StoreChineseLabel(_engineLabel);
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

void TextService::DropVerdict(WPARAM wparam) {
    std::erase_if(_pendingVerdicts, [wparam](const KeyVerdict &pending) {
        return pending.wparam == wparam;
    });
}

std::optional<TextService::KeyVerdict>
TextService::QueryBackend(WPARAM wparam, LPARAM lparam) {
    if (IsModifierOnlyKey(wparam)) {
        return std::nullopt;
    }
    // The key handlers already ran EnsureSessionActive; a still-inactive
    // session means the backend is out of reach for this press.
    if (!_sessionActive) {
        return std::nullopt;
    }
    WebKeyEvent event = TranslateKeyEvent(wparam, lparam);
    auto reply = CallBackend(KeyEventRequest(event));
    if (!reply) {
        _sessionActive = false;
        return std::nullopt;
    }
    KeyVerdict verdict;
    verdict.wparam = wparam;
    verdict.identity = KeyIdentity(lparam);
    if (!ParseJson(*reply, &verdict.reply) || !verdict.reply.IsObject()) {
        MACISHTYPE_ERROR() << "bad key reply";
        return std::nullopt;
    }
    verdict.handled = verdict.reply.BoolField("handled");
    return verdict;
}

STDMETHODIMP TextService::OnSetFocus(BOOL foreground) {
    (void)foreground;
    // A chord's remaining key-up may never arrive after a focus change.
    ResetChord();
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext *context, WPARAM wparam,
                                        LPARAM lparam, BOOL *eaten) {
    ChordKeyDown(wparam);
    // Modifier presses are never queried; they must not disturb the
    // verdicts of keys still waiting for their down phase.
    if (IsModifierOnlyKey(wparam)) {
        *eaten = FALSE;
        return S_OK;
    }
    EnsureSessionActive();
    BackfillEndOp();
    if (DirectInputIdle()) {
        // Direct input: no per-key RPC.
        *eaten = FALSE;
        return S_OK;
    }
    if (_sessionActive && _alphanumeric) {
        // The test phase must not write the document: nudge the async
        // apply and let this key take the ordinary route (the engine
        // declines it, so the key still passes).
        RequestApplyPulled(context);
    }
    // An initial press may be tested more than once and the engine must
    // see it only once, so an already-answered press reuses its verdict.
    // Autorepeat is the opposite: each repeat is a fresh event the
    // engine is entitled to (an unhandled key's repeats never reach the
    // down phase, so only a fresh query delivers them). A released
    // verdict never answers a test: that press is over, this is a new one.
    const bool isRepeat = (lparam & (1 << 30)) != 0;
    if (KeyVerdict *pending = FindVerdict(wparam, lparam);
        pending != nullptr && !isRepeat && !pending->released) {
        *eaten = pending->handled ? TRUE : FALSE;
        return S_OK;
    }
    DropVerdict(wparam);
    if (auto verdict = QueryBackend(wparam, lparam)) {
        *eaten = verdict->handled ? TRUE : FALSE;
        if (!verdict->handled) {
            // An unhandled test often never reaches the down phase (the
            // app takes the key itself), so ops riding the reply -- a
            // dismissal flushing its held text before the key falls
            // through -- must land here, ahead of the app's own handling.
            ApplyVerdictRender(context, *verdict);
        }
        StoreVerdict(std::move(*verdict));
    } else {
        *eaten = FALSE;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext *, WPARAM wparam, LPARAM,
                                      BOOL *eaten) {
    if (ChordKeyUp(wparam)) {
        FireChord("TU");
    }
    for (KeyVerdict &pending : _pendingVerdicts) {
        if (pending.wparam == wparam) {
            pending.released = true;
        }
    }
    *eaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext *context, WPARAM wparam,
                                    LPARAM lparam, BOOL *eaten) {
    TrackContext(context);
    ChordKeyDown(wparam);
    if (IsModifierOnlyKey(wparam)) {
        *eaten = FALSE;
        return S_OK;
    }
    EnsureSessionActive();
    BackfillEndOp();
    if (!_pulledRender.empty()) {
        // Pending ops (a mode switch's end op included) must land before
        // this key reaches the app; the key stack may take a synchronous
        // session, with the async path as the fallback.
        std::vector<std::string> forwards;
        bool applied = WithWriteSession(
            context, _clientId, [this, context, &forwards](
                                    TfEditCookie cookie) {
                DrainPulled(context, cookie, &forwards);
            });
        for (const std::string &request : forwards) {
            CallBackend(request);
        }
        if (!applied) {
            MACISHTYPE_DEBUG() << "pre-key drain fell back to async";
            RequestApplyPulled(context);
        }
    }
    if (DirectInputIdle()) {
        *eaten = FALSE;
        return S_OK;
    }
    std::optional<KeyVerdict> verdict;
    if (KeyVerdict *pending = FindVerdict(wparam, lparam)) {
        verdict = std::move(*pending);
        DropVerdict(wparam);
    } else {
        // Some hosts skip the test phase; pay the RPC here instead.
        verdict = QueryBackend(wparam, lparam);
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

STDMETHODIMP TextService::OnKeyUp(ITfContext *, WPARAM wparam, LPARAM,
                                  BOOL *eaten) {
    if (ChordKeyUp(wparam)) {
        FireChord("KU");
    }
    for (KeyVerdict &pending : _pendingVerdicts) {
        if (pending.wparam == wparam) {
            pending.released = true;
        }
    }
    *eaten = FALSE;
    return S_OK;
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
        bool ctrlHeld = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shiftHeld = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrlHeld && shiftHeld) {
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
    if (((GetKeyState(VK_MENU) & 0x8000) != 0) ||
        (((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0)) {
        return false;
    }
    return true;
}

void TextService::ResetChord() { _chordArmed = false; }

void TextService::BackfillEndOp() {
    if (_sessionActive && _alphanumeric && _composition != nullptr &&
        _pulledRender.empty()) {
        MACISHTYPE_DEBUG() << "local end op synthesized";
        _pulledRender.push_back({RenderOp::Kind::End});
    }
}

bool TextService::DirectInputIdle() const {
    return _sessionActive && _alphanumeric && _composition == nullptr &&
           _pulledRender.empty();
}

void TextService::DiscardPressCaches() {
    _pendingVerdicts.clear();
    _candidatesVisible = false;
    _anchorForwardPending = false;
}

void TextService::ApplyPulledToBestContext() {
    if (_currentContext != nullptr) {
        RequestApplyPulled(_currentContext);
        return;
    }
    if (_threadMgr == nullptr) {
        return;
    }
    ITfDocumentMgr *focusDocMgr = nullptr;
    if (FAILED(_threadMgr->GetFocus(&focusDocMgr)) ||
        focusDocMgr == nullptr) {
        return;
    }
    ITfContext *context = nullptr;
    focusDocMgr->GetTop(&context);
    focusDocMgr->Release();
    if (context != nullptr) {
        RequestApplyPulled(context);
        context->Release();
    }
}

void TextService::UpdateModeButton() {
    if (_button == nullptr) {
        return;
    }
    _button->UpdateState(DisplayedAlphanumeric(), _lightTheme,
                         DisplayedLabel());
}

void TextService::RequestModeToggle(bool active, const char *source) {
    ApplyModeReply(
        CallBackend(ToggleAlphanumericRequest(active, _messageWindow)),
        source);
}

void TextService::RequestEngineCycle(const char *source) {
    ApplyModeReply(CallBackend(CycleEngineRequest(_alphanumeric, _engineId,
                                                  _messageWindow)),
                   source);
}

void TextService::OnModeButtonClicked() {
    RequestModeToggle(!_alphanumeric, "click");
}

void TextService::OnThemeChanged() {
    _lightTheme = TaskbarUsesLightTheme();
    UpdateModeButton();
}

void TextService::OnDisplayChanged() {
    if (_button != nullptr) {
        _button->Refresh();
    }
}

void TextService::FireChord(const char *phase) {
    MACISHTYPE_INFO() << "chord fired (phase=" << phase << ")";
    RequestEngineCycle("chord");
}

long TextService::ReadOpenCloseValue() {
    if (_openCloseCompartment == nullptr) {
        return -1;
    }
    VARIANT value;
    VariantInit(&value);
    long result = -1;
    if (SUCCEEDED(_openCloseCompartment->GetValue(&value)) &&
        value.vt == VT_I4) {
        result = value.lVal;
    }
    VariantClear(&value);
    return result;
}

void TextService::WriteOpenCloseValue(long value) {
    if (_openCloseCompartment == nullptr) {
        return;
    }
    VARIANT variant;
    VariantInit(&variant);
    variant.vt = VT_I4;
    variant.lVal = value;
    _openCloseCompartment->SetValue(_clientId, &variant);
}

// A never-written compartment is a fresh window: default to direct input,
// and write the value back so the system's first Ctrl+Space toggles away
// from the state on display (it treats an empty compartment as open).
void TextService::SeedMode() {
    long value = ReadOpenCloseValue();
    if (value < 0) {
        _alphanumeric = true;
        WriteOpenCloseValue(0);
    } else {
        _alphanumeric = value == 0;
    }
    MACISHTYPE_INFO() << "mode seed " << ModeName(_alphanumeric)
                      << " (compartment=" << value << ")";
}

// The system's Ctrl+Space handler never reaches the key sink: it toggles
// the thread's open/close compartment instead, and this sink is where the
// press actually arrives.
STDMETHODIMP TextService::OnChange(REFGUID rguid) {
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
    // An external value change is the earliest sign the system hotkey
    // just consumed a key mid-chord.
    ResetChord();
    BOOL threadFocus = FALSE;
    if (_threadMgr != nullptr) {
        _threadMgr->IsThreadFocus(&threadFocus);
    }
    MACISHTYPE_DEBUG() << "openclose value=" << value << " threadFocus="
                       << (threadFocus != FALSE ? 1 : 0);
    _alphanumeric = alphanumeric;
    if (threadFocus) {
        RequestModeToggle(_alphanumeric, "compartment");
    } else {
        // A background thread only keeps its own state current; the next
        // activate realigns the session.
        MACISHTYPE_DEBUG() << "mode -> " << ModeName(_alphanumeric)
                           << " (source=compartment, background)";
        UpdateModeButton();
    }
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
    _alphanumeric = parsed.BoolField("alphanumeric", _alphanumeric);
    if (!parsed.BoolField("rebuilt")) {
        // The host does not know this caller: routine before the thread's
        // first key, since activate runs from the key sink and the mode
        // hotkey bypasses it. The echo is fine, the session is not.
        _sessionActive = false;
        MACISHTYPE_DEBUG() << "mode reply without rebuild (source="
                           << source << ")";
    }
    // The previous engine's per-press caches must not answer for the new
    // one, and the window visibility flag is stale (the host hid the
    // window in the session rebuild, with no renderId handshake).
    DiscardPressCaches();
    if (const JsonValue *render = parsed.Field("render");
        render != nullptr) {
        std::vector<RenderOp> ops = ParseRenderOps(*render);
        _pulledRender.insert(_pulledRender.end(),
                             std::make_move_iterator(ops.begin()),
                             std::make_move_iterator(ops.end()));
    }
    if (!_pulledRender.empty()) {
        ApplyPulledToBestContext();
    }
    long desired = _alphanumeric ? 0 : 1;
    if (ReadOpenCloseValue() != desired) {
        WriteOpenCloseValue(desired);
    }
    UpdateModeButton();
    MACISHTYPE_DEBUG() << "mode -> " << ModeName(_alphanumeric)
                       << " (source=" << source << ")";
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
    LONG staged = std::clamp(static_cast<LONG>(op.staged), 0L, length);
    LONG emphasisStart =
        std::clamp(static_cast<LONG>(op.emphasisStart), 0L, length);
    LONG emphasisEnd =
        std::clamp(static_cast<LONG>(op.emphasisEnd), 0L, length);
    if (emphasisEnd <= emphasisStart) {
        emphasisStart = 0;
        emphasisEnd = 0;
    }
    LONG cuts[] = {0, staged, emphasisStart, emphasisEnd, length};
    std::sort(std::begin(cuts), std::end(cuts));
    for (size_t i = 0; i + 1 < std::size(cuts); ++i) {
        LONG from = cuts[i];
        LONG to = cuts[i + 1];
        if (from >= to) {
            continue;
        }
        size_t attribute = c_ComposingAttribute;
        if (from >= emphasisStart && from < emphasisEnd) {
            attribute = c_EmphasisAttribute;
        } else if (from < staged) {
            attribute = c_StagedAttribute;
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
    range->SetText(cookie, 0, text.c_str(), static_cast<LONG>(text.size()));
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
                                 std::vector<std::string> *forwards) {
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
            _anchorForwardPending = false;
            std::optional<RECT> anchor;
            if (op.visible) {
                anchor = MeasureAnchor(context, cookie, op.anchorAt);
                if (!anchor) {
                    // The app has not laid the text out yet: defer the
                    // show to OnLayoutChange rather than guess a position.
                    _anchorForwardPending = true;
                    break;
                }
                _forwardedAnchor = *anchor;
            }
            std::string request;
            AppendCandidatesForwardJson(request, op.renderId, op.visible,
                                        anchor ? &*anchor : nullptr);
            forwards->push_back(std::move(request));
            break;
        }
        }
    }
}

void TextService::DrainPulled(ITfContext *context, TfEditCookie cookie,
                              std::vector<std::string> *forwards) {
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
    ApplyRender(context, verdict.reply);
}

void TextService::ApplyRender(ITfContext *context, const JsonValue &reply) {
    const JsonValue *render = reply.Field("render");
    if (render == nullptr) {
        return;
    }
    std::vector<RenderOp> ops = ParseRenderOps(*render);
    if (ops.empty() && _pulledRender.empty()) {
        return;
    }
    std::vector<std::string> forwards;
    WithWriteSession(context, _clientId,
                     [this, context, &ops, &forwards](TfEditCookie cookie) {
                         DrainPulled(context, cookie, &forwards);
                         ApplyRenderOps(context, cookie, ops, &forwards);
                     });
    for (const std::string &request : forwards) {
        CallBackend(request);
    }
}

void TextService::OnRenderPending() {
    auto reply = CallBackend(R"({"method":"pullRender"})");
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed)) {
        return;
    }
    const JsonValue *render = parsed.Field("render");
    if (render == nullptr) {
        return;
    }
    std::vector<RenderOp> ops = ParseRenderOps(*render);
    for (RenderOp &op : ops) {
        _pulledRender.push_back(std::move(op));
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
    context->AddRef();
    AddRef();
    auto *session = new EditSession([this, context](TfEditCookie cookie) {
        std::vector<std::string> forwards;
        DrainPulled(context, cookie, &forwards);
        for (const std::string &request : forwards) {
            CallBackend(request);
        }
        context->Release();
        Release();
    });
    HRESULT sessionResult = S_OK;
    HRESULT hr = context->RequestEditSession(
        _clientId, session, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
        &sessionResult);
    session->Release();
    if (FAILED(hr)) {
        MACISHTYPE_ERROR() << "pulled edit session failed hr="
                           << LogHex(hr);
        context->Release();
        Release();
    }
}

namespace {

// The line rect of a one-code-unit range at anchorAt (collapsed ranges
// measure unreliably in some apps; the shift clamps anchorAt naturally),
// converted to physical pixels.
bool CompositionAnchorExtent(ITfComposition *composition, ITfContext *context,
                             TfEditCookie cookie, int anchorAt,
                             RECT *extent) {
    ITfRange *range = nullptr;
    if (FAILED(composition->GetRange(&range)) || range == nullptr) {
        return false;
    }
    wchar_t text[256] = L"";
    ULONG length = 0;
    range->GetText(cookie, 0, text, 255, &length);
    if (length == 0) {
        range->Release();
        return false;
    }
    bool pastEnd = anchorAt >= static_cast<int>(length);
    int clamped = std::clamp(anchorAt, 0, static_cast<int>(length) - 1);
    ITfRange *anchor = CloneSubRange(cookie, range, clamped, clamped + 1);
    range->Release();
    if (anchor == nullptr) {
        return false;
    }
    ITfContextView *view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || view == nullptr) {
        anchor->Release();
        return false;
    }
    BOOL clipped = FALSE;
    // Apps that answer before their layout is current hand back a
    // degenerate box (screen corner, zero height); the line height is
    // what places the panel, so require it.
    bool got = SUCCEEDED(view->GetTextExt(cookie, anchor, extent, &clipped)) &&
               extent->bottom > extent->top;
    if (got) {
        if (pastEnd) {
            // The contract allows anchoring past the last character; the
            // measured cell is that character, so its right edge is the
            // anchor position (macOS parity).
            extent->left = extent->right;
        }
        HWND reference = nullptr;
        view->GetWnd(&reference);
        ToPhysical(reference, extent);
    }
    view->Release();
    anchor->Release();
    return got;
}

} // namespace

std::optional<RECT> TextService::MeasureAnchor(ITfContext *context,
                                               TfEditCookie cookie,
                                               int anchorAt) {
    RECT extent = {};
    if (_composition != nullptr && context != nullptr &&
        CompositionAnchorExtent(_composition, context, cookie, anchorAt,
                                &extent)) {
        return extent;
    }
    GUITHREADINFO info = {sizeof(info)};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &info) &&
        info.hwndCaret != nullptr) {
        extent = info.rcCaret;
        MapWindowPoints(info.hwndCaret, nullptr,
                        reinterpret_cast<POINT *>(&extent), 2);
        ToPhysical(info.hwndCaret, &extent);
        return extent;
    }
    return std::nullopt;
}

void TextService::TrackContext(ITfContext *context) {
    if (_currentContext == context) {
        return;
    }
    if (_currentContext != nullptr) {
        UnadviseLayoutSink();
        _currentContext->Release();
    }
    _currentContext = context;
    if (_currentContext != nullptr) {
        _currentContext->AddRef();
        AdviseLayoutSink();
    }
}

void TextService::AdviseLayoutSink() {
    _layoutSinkCookie =
        AdviseSinkOn(_currentContext, IID_ITfTextLayoutSink,
                     static_cast<ITfTextLayoutSink *>(this));
}

void TextService::UnadviseLayoutSink() {
    UnadviseSinkOn(_currentContext, &_layoutSinkCookie);
}

// ITfTextLayoutSink ----------------------------------------------------------

STDMETHODIMP TextService::OnLayoutChange(ITfContext *context,
                                         TfLayoutCode lcode,
                                         ITfContextView *view) {
    (void)view;
    if (lcode != TF_LC_CHANGE || context != _currentContext ||
        !_candidatesVisible) {
        return S_OK;
    }
    // Re-measure in a read-only session: reposition when the anchor
    // moved (this is what makes the panel follow scrolling) and deliver
    // a show that was deferred for lack of layout.
    context->AddRef();
    AddRef();
    auto *session = new EditSession([this, context](TfEditCookie cookie) {
        if (_candidatesVisible) {
            if (auto anchor =
                    MeasureAnchor(context, cookie, _candidatesAnchorAt)) {
                if (_anchorForwardPending ||
                    !EqualRect(&*anchor, &_forwardedAnchor)) {
                    _anchorForwardPending = false;
                    _forwardedAnchor = *anchor;
                    std::string request;
                    AppendCandidatesForwardJson(
                        request, _candidatesRenderId, true, &*anchor);
                    CallBackend(request);
                }
            }
        }
        context->Release();
        Release();
    });
    HRESULT sessionResult = S_OK;
    HRESULT hr = context->RequestEditSession(
        _clientId, session, TF_ES_ASYNCDONTCARE | TF_ES_READ,
        &sessionResult);
    session->Release();
    if (FAILED(hr)) {
        context->Release();
        Release();
    }
    return S_OK;
}

// Composition termination ----------------------------------------------------------

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie ecWrite,
                                                  ITfComposition *composition) {
    std::string staged;
    if (auto reply = CallBackend(R"({"method":"focusOut"})")) {
        JsonValue parsed;
        if (ParseJson(*reply, &parsed)) {
            staged = parsed.StringField("staged");
        }
    }
    MACISHTYPE_DEBUG() << "composition terminated, staged length="
                       << staged.size();
    // The backend hid the window in focusOut; stop layout tracking.
    _candidatesVisible = false;
    _anchorForwardPending = false;
    ITfRange *range = nullptr;
    if (composition != nullptr && SUCCEEDED(composition->GetRange(&range)) &&
        range != nullptr) {
        std::wstring stagedWide = Widen(staged);
        range->SetText(ecWrite, 0, stagedWide.c_str(),
                       static_cast<LONG>(stagedWide.size()));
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
