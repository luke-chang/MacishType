#pragma once

#include <msctf.h>
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

#include "../Common/JsonReader.h"
#include "../Common/PipeProtocol.h"
#include "../Common/WebKeyEvent.h"
#include "PipeClient.h"

namespace MacishType::Windows {

// The MacishType text service. Thin by design: every keystroke is
// translated to the web event shape and answered by the backend in one
// synchronous pipe call from OnTestKeyDown; OnKeyDown applies the cached
// reply inside an edit session. Candidate rendering lives in the backend:
// the TIP measures the anchor and forwards the candidates op, and a
// message-only window receives the backend's doorbell for mouse-initiated
// ops (pulled via pullRender, applied in an async edit session). When the
// backend is unreachable the TIP degrades to passthrough.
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

    // The backend rang the doorbell (message-only window, TSF thread):
    // pull the queued ops and apply them.
    void OnRenderPending();

private:
    ~TextService();

    // One physical press's backend verdict, produced by the first query
    // (usually OnTestKeyDown) and consumed by the matching OnKeyDown.
    // One slot per key, so concurrent presses (rollover) keep theirs.
    struct KeyVerdict {
        WPARAM wparam = 0;
        // Scan code and extended flag only: hosts vary the repeat count
        // and transition bits between the test and the real call.
        LPARAM identity = 0;
        // The key-up arrived before the down (hosts that re-dispatch can
        // reorder them): the down may still consume this verdict, but a
        // later press of the key must query fresh.
        bool released = false;
        bool handled = false;
        JsonValue reply;
    };

    KeyVerdict *FindVerdict(WPARAM wparam, LPARAM lparam);
    void StoreVerdict(KeyVerdict verdict);
    void DropVerdict(WPARAM wparam);
    // nullopt = backend unreachable; the key passes through.
    std::optional<KeyVerdict> QueryBackend(WPARAM wparam, LPARAM lparam);
    void EnsureSessionActive();

    void ApplyRender(ITfContext *context, const JsonValue &reply);
    // Applies ops under one edit cookie; candidates ops become forward
    // requests (measured anchor included) collected into `forwards` and
    // sent after the ops landed.
    void ApplyRenderOps(ITfContext *context, TfEditCookie cookie,
                        const std::vector<RenderOp> &ops,
                        std::vector<std::string> *forwards);
    // Absorbs _pulledRender under the given cookie (both the key path's
    // sync session and the pull path's async session drain first —
    // whichever wins the document lock applies the mouse ops).
    void DrainPulled(ITfContext *context, TfEditCookie cookie,
                     std::vector<std::string> *forwards);
    void RequestApplyPulled(ITfContext *context);

    void SetCompositionText(ITfContext *context, TfEditCookie cookie,
                            const std::wstring &text);
    void CommitText(ITfContext *context, TfEditCookie cookie,
                    const std::wstring &text);
    void EndCompositionEmpty(TfEditCookie cookie);
    // Ends and drops the live composition; callers hold the write cookie.
    void EndComposition(TfEditCookie cookie);
    void ApplyDisplayAttribute(ITfContext *context, TfEditCookie cookie,
                               ITfRange *range, bool apply);

    // The line rectangle of the anchorAt position (UTF-16 units into the
    // composition) in physical screen pixels: GetTextExt over a one-unit
    // range, falling back to the caret, falling back to the last anchor
    // that worked.
    RECT MeasureAnchor(ITfContext *context, TfEditCookie cookie,
                       int anchorAt);
    void TrackContext(ITfContext *context);

    LONG _refCount = 1;
    ITfThreadMgr *_threadMgr = nullptr;
    TfClientId _clientId = TF_CLIENTID_NULL;
    DWORD _threadMgrSinkCookie = TF_INVALID_COOKIE;
    TfGuidAtom _displayAttributeAtom = TF_INVALID_GUIDATOM;
    ITfComposition *_composition = nullptr;
    // The context the last key event targeted; pulled ops apply here.
    ITfContext *_currentContext = nullptr;
    // Doorbell receiver; its handle travels to the backend in activate.
    HWND _messageWindow = nullptr;

    PipeClient _pipe;
    bool _sessionActive = false;
    std::vector<KeyVerdict> _pendingVerdicts;
    std::vector<RenderOp> _pulledRender;
    RECT _lastAnchor = {};
};

} // namespace MacishType::Windows
