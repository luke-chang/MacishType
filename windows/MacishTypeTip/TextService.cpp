#include "TextService.h"

#include <algorithm>
#include <functional>

#include "../Common/StringConvert.h"
#include "DisplayAttribute.h"
#include "Guids.h"
#include "Trace.h"
#include "WebKeymap.h"

extern LONG g_moduleRefCount; // DllMain.cpp
extern HMODULE g_module;      // DllMain.cpp

namespace MacishType::Windows {

namespace {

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

void WithWriteSession(ITfContext *context, TfClientId clientId,
                      std::function<void(TfEditCookie)> body) {
    auto *session = new EditSession(std::move(body));
    HRESULT sessionResult = S_OK;
    HRESULT hr = context->RequestEditSession(
        clientId, session, TF_ES_SYNC | TF_ES_READWRITE, &sessionResult);
    if (FAILED(hr) || FAILED(sessionResult)) {
        Trace(L"edit session failed hr=0x%08x session=0x%08x", hr,
              sessionResult);
    }
    session->Release();
}

std::string KeyEventRequest(const WebKeyEvent &event) {
    std::string json;
    json.reserve(256);
    json += R"({"method":"keyEvent","event":)";
    AppendWebKeyEventJson(json, event);
    json += '}';
    return json;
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

// Moves the selection to a collapsed caret at the range's end; without
// this the selection stays at the composition start.
void CollapseSelectionToEnd(ITfContext *context, TfEditCookie cookie,
                            ITfRange *range) {
    ITfRange *caret = nullptr;
    if (SUCCEEDED(range->Clone(&caret)) && caret != nullptr) {
        caret->Collapse(cookie, TF_ANCHOR_END);
        TF_SELECTION selection;
        selection.range = caret;
        selection.style.ase = TF_AE_NONE;
        selection.style.fInterimChar = FALSE;
        context->SetSelection(cookie, 1, &selection);
        caret->Release();
    }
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

// Doorbell receiver: a message-only window on the TSF thread.
constexpr wchar_t c_CallbackWindowClass[] = L"MacishTypeTipCallback";

LRESULT CALLBACK CallbackWindowProc(HWND window, UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    auto *service = reinterpret_cast<TextService *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (service != nullptr && message == DoorbellMessage()) {
        service->OnRenderPending();
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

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
    HWND window =
        CreateWindowExW(0, c_CallbackWindowClass, L"", 0, 0, 0, 0, 0,
                        HWND_MESSAGE, nullptr, g_module, nullptr);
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
    Trace(L"ActivateEx flags=0x%08x", flags);
    _threadMgr = threadMgr;
    _threadMgr->AddRef();
    _clientId = clientId;
    _messageWindow = CreateCallbackWindow(this);

    ITfSource *source = nullptr;
    if (SUCCEEDED(_threadMgr->QueryInterface(
            IID_ITfSource, reinterpret_cast<void **>(&source)))) {
        source->AdviseSink(IID_ITfThreadMgrEventSink,
                           static_cast<ITfThreadMgrEventSink *>(this),
                           &_threadMgrSinkCookie);
        source->Release();
    }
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
        categoryMgr->RegisterGUID(c_DisplayAttributeGuid,
                                  &_displayAttributeAtom);
        categoryMgr->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    Trace(L"Deactivate");
    TrackContext(nullptr);
    if (_sessionActive) {
        _pipe.Call(R"({"method":"deactivate","callback":)" +
                   std::to_string(HwndToWire(_messageWindow)) + "}");
        _sessionActive = false;
    }
    if (_messageWindow != nullptr) {
        SetWindowLongPtrW(_messageWindow, GWLP_USERDATA, 0);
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
        if (_threadMgrSinkCookie != TF_INVALID_COOKIE) {
            ITfSource *source = nullptr;
            if (SUCCEEDED(_threadMgr->QueryInterface(
                    IID_ITfSource, reinterpret_cast<void **>(&source)))) {
                source->UnadviseSink(_threadMgrSinkCookie);
                source->Release();
            }
            _threadMgrSinkCookie = TF_INVALID_COOKIE;
        }
        _threadMgr->Release();
        _threadMgr = nullptr;
    }
    if (_composition != nullptr) {
        _composition->Release();
        _composition = nullptr;
    }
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
    _pendingVerdicts.clear();
    _candidatesVisible = false;
    _anchorForwardPending = false;
    // A document focus change invalidates the backend session; re-activate
    // lazily on the next key (transient focus events are not trustworthy).
    if (focus != nullptr) {
        _sessionActive = false;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnPushContext(ITfContext *) { return S_OK; }
STDMETHODIMP TextService::OnPopContext(ITfContext *) { return S_OK; }

// Keys ---------------------------------------------------------------------------

void TextService::EnsureSessionActive() {
    if (_sessionActive) {
        return;
    }
    auto reply = _pipe.Call(R"({"method":"activate","pid":)" +
                            std::to_string(GetCurrentProcessId()) +
                            R"(,"callback":)" +
                            std::to_string(HwndToWire(_messageWindow)) + "}");
    JsonValue parsed;
    _sessionActive =
        reply && ParseJson(*reply, &parsed) && parsed.BoolField("ok");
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
    EnsureSessionActive();
    if (!_sessionActive) {
        return std::nullopt;
    }
    WebKeyEvent event = TranslateKeyEvent(wparam, lparam);
    auto reply = _pipe.Call(KeyEventRequest(event));
    if (!reply) {
        _sessionActive = false;
        return std::nullopt;
    }
    KeyVerdict verdict;
    verdict.wparam = wparam;
    verdict.identity = KeyIdentity(lparam);
    if (!ParseJson(*reply, &verdict.reply) || !verdict.reply.IsObject()) {
        Trace(L"bad key reply");
        return std::nullopt;
    }
    verdict.handled = verdict.reply.BoolField("handled");
    return verdict;
}

STDMETHODIMP TextService::OnSetFocus(BOOL foreground) {
    (void)foreground;
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext *, WPARAM wparam,
                                        LPARAM lparam, BOOL *eaten) {
    // Modifier presses are never queried; they must not disturb the
    // verdicts of keys still waiting for their down phase.
    if (IsModifierOnlyKey(wparam)) {
        *eaten = FALSE;
        return S_OK;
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
        StoreVerdict(std::move(*verdict));
    } else {
        *eaten = FALSE;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext *, WPARAM wparam, LPARAM,
                                      BOOL *eaten) {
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
    if (IsModifierOnlyKey(wparam)) {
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
        *eaten = FALSE;
        return S_OK;
    }
    *eaten = TRUE;
    ApplyRender(context, verdict->reply);
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext *, WPARAM wparam, LPARAM,
                                  BOOL *eaten) {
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

// Render application -------------------------------------------------------------

void TextService::ApplyDisplayAttribute(ITfContext *context,
                                        TfEditCookie cookie, ITfRange *range,
                                        bool apply) {
    if (_displayAttributeAtom == TF_INVALID_GUIDATOM) {
        return;
    }
    ITfProperty *property = nullptr;
    if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &property)) ||
        property == nullptr) {
        return;
    }
    if (apply) {
        VARIANT value;
        value.vt = VT_I4;
        value.lVal = static_cast<LONG>(_displayAttributeAtom);
        property->SetValue(cookie, range, &value);
    } else {
        property->Clear(cookie, range);
    }
    property->Release();
}

void TextService::SetCompositionText(ITfContext *context, TfEditCookie cookie,
                                     const std::wstring &text) {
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
            Trace(L"StartComposition failed hr=0x%08x", hr);
            return;
        }
    }
    ITfRange *range = nullptr;
    if (FAILED(_composition->GetRange(&range)) || range == nullptr) {
        return;
    }
    range->SetText(cookie, 0, text.c_str(), static_cast<LONG>(text.size()));
    ApplyDisplayAttribute(context, cookie, range, true);
    CollapseSelectionToEnd(context, cookie, range);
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
        ApplyDisplayAttribute(context, cookie, range, false);
        CollapseSelectionToEnd(context, cookie, range);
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
            SetCompositionText(context, cookie, Widen(op.text));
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
        _pipe.Call(request);
    }
}

void TextService::OnRenderPending() {
    auto reply = _pipe.Call(R"({"method":"pullRender"})");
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
    context->AddRef();
    AddRef();
    auto *session = new EditSession([this, context](TfEditCookie cookie) {
        std::vector<std::string> forwards;
        DrainPulled(context, cookie, &forwards);
        for (const std::string &request : forwards) {
            _pipe.Call(request);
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
        Trace(L"pulled edit session failed hr=0x%08x", hr);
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
    int clamped = std::clamp(anchorAt, 0, static_cast<int>(length) - 1);
    ITfRange *anchor = nullptr;
    HRESULT hr = range->Clone(&anchor);
    range->Release();
    if (FAILED(hr) || anchor == nullptr) {
        return false;
    }
    anchor->Collapse(cookie, TF_ANCHOR_START);
    LONG moved = 0;
    anchor->ShiftEnd(cookie, clamped + 1, &moved, nullptr);
    if (clamped > 0) {
        anchor->ShiftStart(cookie, clamped, &moved, nullptr);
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
    ITfSource *source = nullptr;
    if (SUCCEEDED(_currentContext->QueryInterface(
            IID_ITfSource, reinterpret_cast<void **>(&source)))) {
        source->AdviseSink(IID_ITfTextLayoutSink,
                           static_cast<ITfTextLayoutSink *>(this),
                           &_layoutSinkCookie);
        source->Release();
    }
}

void TextService::UnadviseLayoutSink() {
    if (_layoutSinkCookie == TF_INVALID_COOKIE) {
        return;
    }
    ITfSource *source = nullptr;
    if (SUCCEEDED(_currentContext->QueryInterface(
            IID_ITfSource, reinterpret_cast<void **>(&source)))) {
        source->UnadviseSink(_layoutSinkCookie);
        source->Release();
    }
    _layoutSinkCookie = TF_INVALID_COOKIE;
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
                    _pipe.Call(request);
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
    if (auto reply = _pipe.Call(R"({"method":"focusOut"})")) {
        JsonValue parsed;
        if (ParseJson(*reply, &parsed)) {
            staged = parsed.StringField("staged");
        }
    }
    Trace(L"composition terminated, staged length=%zu", staged.size());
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
    if (!IsEqualGUID(guid, c_DisplayAttributeGuid)) {
        *info = nullptr;
        return E_INVALIDARG;
    }
    auto *result = new (std::nothrow)
        MacishType::Windows::DisplayAttributeInfo();
    if (result == nullptr) {
        return E_OUTOFMEMORY;
    }
    *info = result;
    return S_OK;
}

} // namespace MacishType::Windows
