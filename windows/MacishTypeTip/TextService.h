#pragma once

#include <msctf.h>
#include <windows.h>

#include <memory>
#include <optional>
#include <string>

#include "../Common/JsonReader.h"
#include "../Common/WebKeyEvent.h"
#include "CandidateWindow.h"
#include "PipeClient.h"

namespace MacishType::Windows {

// The MacishType text service. Thin by design: every keystroke is
// translated to the web event shape and answered by the backend in one
// synchronous pipe call from OnTestKeyDown; OnKeyDown applies the cached
// reply inside an edit session. When the backend is unreachable the TIP
// degrades to passthrough. Composition termination by the app rewrites
// the text to the backend's staged prefix through the write cookie.
class TextService : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfDisplayAttributeProvider {
public:
    TextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void **object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor / Ex
    STDMETHODIMP Activate(ITfThreadMgr *threadMgr, TfClientId clientId) override;
    STDMETHODIMP ActivateEx(ITfThreadMgr *threadMgr, TfClientId clientId,
                            DWORD flags) override;
    STDMETHODIMP Deactivate() override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr *docMgr) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr *docMgr) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr *focus,
                            ITfDocumentMgr *previousFocus) override;
    STDMETHODIMP OnPushContext(ITfContext *context) override;
    STDMETHODIMP OnPopContext(ITfContext *context) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL foreground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext *context, WPARAM wparam,
                               LPARAM lparam, BOOL *eaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext *context, WPARAM wparam,
                             LPARAM lparam, BOOL *eaten) override;
    STDMETHODIMP OnKeyDown(ITfContext *context, WPARAM wparam, LPARAM lparam,
                           BOOL *eaten) override;
    STDMETHODIMP OnKeyUp(ITfContext *context, WPARAM wparam, LPARAM lparam,
                         BOOL *eaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext *context, REFGUID guid,
                                BOOL *eaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite,
                                         ITfComposition *composition) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP
    EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **enumerator) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid,
                                         ITfDisplayAttributeInfo **info) override;

private:
    ~TextService();

    // One keystroke's backend verdict, produced in OnTestKeyDown and
    // consumed by the matching OnKeyDown (one RPC per key).
    struct KeyVerdict {
        WPARAM wparam = 0;
        LPARAM lparam = 0;
        bool handled = false;
        JsonValue reply;
    };

    // nullopt = backend unreachable; the key passes through.
    std::optional<KeyVerdict> QueryBackend(WPARAM wparam, LPARAM lparam);
    void EnsureSessionActive();

    void ApplyRender(ITfContext *context, const JsonValue &reply);
    void SetCompositionText(ITfContext *context, const std::wstring &text);
    void CommitText(ITfContext *context, const std::wstring &text);
    void EndCompositionEmpty(ITfContext *context);
    // Ends and drops the live composition; callers hold the write cookie.
    void EndComposition(TfEditCookie cookie);
    void HideCandidates();
    void ApplyDisplayAttribute(ITfContext *context, TfEditCookie cookie,
                               ITfRange *range, bool apply);

    // The composition's screen extent for anchoring the candidate panel:
    // GetTextExt, falling back to the caret, falling back to the last
    // anchor that worked.
    RECT CompositionAnchor(ITfContext *context);
    void OnCandidateClicked(int index);
    void TrackContext(ITfContext *context);

    LONG _refCount = 1;
    ITfThreadMgr *_threadMgr = nullptr;
    TfClientId _clientId = TF_CLIENTID_NULL;
    DWORD _threadMgrSinkCookie = TF_INVALID_COOKIE;
    TfGuidAtom _displayAttributeAtom = TF_INVALID_GUIDATOM;
    ITfComposition *_composition = nullptr;
    // The context the last key event targeted; candidate clicks apply
    // their render here.
    ITfContext *_currentContext = nullptr;

    PipeClient _pipe;
    bool _sessionActive = false;
    std::optional<KeyVerdict> _pendingVerdict;
    std::unique_ptr<CandidateWindow> _candidateWindow;
    RECT _lastAnchor = {};
};

} // namespace MacishType::Windows
