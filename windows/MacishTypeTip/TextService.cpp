#include "TextService.h"

#include <functional>

#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "DisplayAttribute.h"
#include "Guids.h"
#include "Trace.h"
#include "WebKeymap.h"

extern LONG g_moduleRefCount; // DllMain.cpp

namespace MacishType::Windows {

namespace {

// Wraps a lambda as an ITfEditSession; edits from key handlers run
// synchronously (TF_ES_SYNC is legal there).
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
    _candidateWindow.reset();
    TrackContext(nullptr);
    if (_sessionActive) {
        _pipe.Call(R"({"method":"deactivate"})");
        _sessionActive = false;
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
    auto reply = _pipe.Call(R"({"method":"activate"})");
    JsonValue parsed;
    _sessionActive =
        reply && ParseJson(*reply, &parsed) && parsed.BoolField("ok");
}

std::optional<TextService::KeyVerdict>
TextService::QueryBackend(WPARAM wparam, LPARAM lparam) {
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
    verdict.lparam = lparam;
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
    _pendingVerdict = QueryBackend(wparam, lparam);
    *eaten = _pendingVerdict && _pendingVerdict->handled ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext *, WPARAM, LPARAM,
                                      BOOL *eaten) {
    *eaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext *context, WPARAM wparam,
                                    LPARAM lparam, BOOL *eaten) {
    TrackContext(context);
    std::optional<KeyVerdict> verdict;
    if (_pendingVerdict && _pendingVerdict->wparam == wparam &&
        _pendingVerdict->lparam == lparam) {
        verdict = std::move(_pendingVerdict);
        _pendingVerdict.reset();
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

STDMETHODIMP TextService::OnKeyUp(ITfContext *, WPARAM, LPARAM, BOOL *eaten) {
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

void TextService::SetCompositionText(ITfContext *context,
                                     const std::wstring &text) {
    WithWriteSession(context, _clientId, [this, context,
                                          &text](TfEditCookie cookie) {
        if (_composition == nullptr) {
            ITfInsertAtSelection *insert = nullptr;
            if (FAILED(context->QueryInterface(
                    IID_ITfInsertAtSelection,
                    reinterpret_cast<void **>(&insert)))) {
                return;
            }
            ITfRange *range = nullptr;
            HRESULT hr = insert->InsertTextAtSelection(
                cookie, TF_IAS_QUERYONLY, nullptr, 0, &range);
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
        range->SetText(cookie, 0, text.c_str(),
                       static_cast<LONG>(text.size()));
        ApplyDisplayAttribute(context, cookie, range, true);
        CollapseSelectionToEnd(context, cookie, range);
        range->Release();
    });
}

void TextService::CommitText(ITfContext *context, const std::wstring &text) {
    WithWriteSession(context, _clientId, [this, context,
                                          &text](TfEditCookie cookie) {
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
    });
}

void TextService::EndCompositionEmpty(ITfContext *context) {
    WithWriteSession(context, _clientId, [this](TfEditCookie cookie) {
        if (_composition == nullptr) {
            return;
        }
        ITfRange *range = nullptr;
        if (SUCCEEDED(_composition->GetRange(&range)) && range != nullptr) {
            range->SetText(cookie, 0, L"", 0);
            range->Release();
        }
        EndComposition(cookie);
    });
}

void TextService::EndComposition(TfEditCookie cookie) {
    _composition->EndComposition(cookie);
    _composition->Release();
    _composition = nullptr;
}

void TextService::HideCandidates() {
    if (_candidateWindow != nullptr) {
        _candidateWindow->Hide();
    }
}

void TextService::ApplyRender(ITfContext *context, const JsonValue &reply) {
    const JsonValue *render = reply.Field("render");
    if (render == nullptr) {
        return;
    }
    for (const RenderOp &op : ParseRenderOps(*render)) {
        switch (op.kind) {
        case RenderOp::Kind::Composition:
            SetCompositionText(context, Widen(op.text));
            break;
        case RenderOp::Kind::Commit:
            // Commit/end imply the candidates go away.
            CommitText(context, Widen(op.text));
            HideCandidates();
            break;
        case RenderOp::Kind::End:
            EndCompositionEmpty(context);
            HideCandidates();
            break;
        case RenderOp::Kind::Candidates: {
            if (!op.visible) {
                HideCandidates();
                break;
            }
            if (_candidateWindow == nullptr) {
                _candidateWindow = std::make_unique<CandidateWindow>(
                    [this](int index) { OnCandidateClicked(index); });
            }
            std::vector<CandidateWindow::Item> items;
            for (const RenderOp::Item &raw : op.items) {
                CandidateWindow::Item item;
                item.text = Widen(raw.text);
                item.label = Widen(raw.label);
                item.annotation = Widen(raw.annotation);
                items.push_back(std::move(item));
            }
            _candidateWindow->Show(items, op.highlight, op.hasPrev,
                                   op.hasNext, CompositionAnchor(context));
            break;
        }
        }
    }
}

RECT TextService::CompositionAnchor(ITfContext *context) {
    bool gotExtent = false;
    RECT extent = {};
    if (_composition != nullptr && context != nullptr) {
        WithWriteSession(context, _clientId, [&](TfEditCookie cookie) {
            ITfRange *range = nullptr;
            if (FAILED(_composition->GetRange(&range)) || range == nullptr) {
                return;
            }
            ITfContextView *view = nullptr;
            if (SUCCEEDED(context->GetActiveView(&view)) && view != nullptr) {
                BOOL clipped = FALSE;
                if (SUCCEEDED(view->GetTextExt(cookie, range, &extent,
                                               &clipped)) &&
                    (extent.right > extent.left ||
                     extent.bottom > extent.top)) {
                    gotExtent = true;
                }
                view->Release();
            }
            range->Release();
        });
    }
    if (!gotExtent) {
        GUITHREADINFO info = {sizeof(info)};
        if (GetGUIThreadInfo(GetCurrentThreadId(), &info) &&
            info.hwndCaret != nullptr) {
            extent = info.rcCaret;
            MapWindowPoints(info.hwndCaret, nullptr,
                            reinterpret_cast<POINT *>(&extent), 2);
            gotExtent = true;
        }
    }
    if (gotExtent) {
        _lastAnchor = extent;
    }
    return _lastAnchor;
}

void TextService::OnCandidateClicked(int index) {
    if (_currentContext == nullptr) {
        return;
    }
    auto reply = _pipe.Call(R"({"method":"confirm","index":)" +
                            std::to_string(index) + "}");
    JsonValue parsed;
    if (reply && ParseJson(*reply, &parsed)) {
        ApplyRender(_currentContext, parsed);
    }
}

void TextService::TrackContext(ITfContext *context) {
    if (_currentContext == context) {
        return;
    }
    if (_currentContext != nullptr) {
        _currentContext->Release();
    }
    _currentContext = context;
    if (_currentContext != nullptr) {
        _currentContext->AddRef();
    }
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
    HideCandidates();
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
