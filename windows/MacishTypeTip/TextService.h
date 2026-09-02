#pragma once

#include <msctf.h>
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

#include "../Common/JsonReader.h"
#include "../Common/PipeProtocol.h"
#include "../Common/WebKeyEvent.h"
#include "DisplayAttribute.h"
#include "PipeClient.h"

namespace MacishType::Windows {

class InputModeButton;

// The MacishType text service. Thin by design: every keystroke is
// translated to the web event shape and answered by the backend in one
// synchronous pipe call from OnTestKeyDown; OnKeyDown applies the cached
// reply inside an edit session. Candidate rendering lives in the backend:
// the TIP measures the anchor and forwards the candidates op, re-measuring
// on the app's layout notifications so the panel tracks late layout and
// scrolling. A hidden top-level window receives the backend's doorbell
// for mouse-initiated ops (pulled via pullRender, applied in an async
// edit session). When the backend is unreachable the TIP degrades to
// passthrough.
class TextService : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfTextLayoutSink,
                    public ITfDisplayAttributeProvider,
                    public ITfCompartmentEventSink {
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

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext *context, TfLayoutCode lcode,
                                ITfContextView *view) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP
    EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **enumerator) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid,
                                         ITfDisplayAttributeInfo **info) override;

    // ITfCompartmentEventSink (the thread's keyboard open/close
    // compartment: the per-thread input mode of record)
    STDMETHODIMP OnChange(REFGUID rguid) override;

    // The backend rang the doorbell (TSF thread): pull the queued ops
    // and apply them.
    void OnRenderPending();

    // The taskbar mode button's left click, matching Ctrl+Space.
    void OnModeButtonClicked();

    // ImmersiveColorSet reached the callback window; the taskbar never
    // re-pulls the mode icon on its own.
    void OnThemeChanged();

    // A display change (resolution or scale) invalidates the tray's
    // drawn copy of the icon; re-pull at the new metrics.
    void OnDisplayChanged();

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
        // Ops ride unhandled replies too (a dismissal falling through to
        // the app); ApplyVerdictRender applies them exactly once.
        bool renderApplied = false;
        JsonValue reply;
    };

    KeyVerdict *FindVerdict(WPARAM wparam, LPARAM lparam);
    void StoreVerdict(KeyVerdict verdict);
    void DropVerdict(WPARAM wparam);
    // nullopt = backend unreachable; the key passes through.
    std::optional<KeyVerdict> QueryBackend(WPARAM wparam, LPARAM lparam);
    void EnsureSessionActive();
    // Every backend call funnels through here: reachability feeds the
    // mode badge, and a transparent reconnect voids whatever session the
    // previous backend held, reply or no reply.
    std::optional<std::string> CallBackend(const std::string &request);

    // -1 = the compartment is absent or was never written.
    long ReadOpenCloseValue();
    void WriteOpenCloseValue(long value);
    void SeedMode();
    // Ctrl+Shift engine cycling, detectable only while the system's own
    // layout hotkey is unassigned (otherwise the completing key never
    // reaches the sink). Bookkeeping runs in both down handlers, firing
    // in both up handlers — hosts deliver either the test series or the
    // real series, never reliably both.
    void ChordKeyDown(WPARAM wparam);
    // True when a completed chord should cycle engines.
    bool ChordKeyUp(WPARAM wparam);
    void ResetChord();
    void FireChord(const char *phase);
    // Settles a toggle/cycle reply: adopt the echoed state, drop the
    // previous engine's per-press caches, queue the finalizing ops.
    void ApplyModeReply(std::optional<std::string> reply,
                        const char *source);
    // The lightweight half shared with activate replies (key-path
    // stacks): adopt the engine echo only — no verdict clearing, no ops,
    // no edit sessions.
    void SyncModeFromReply(const JsonValue &reply, const char *source);
    // The switch RPC round trip, one wrapper per method.
    void RequestModeToggle(bool active, const char *source);
    void RequestEngineCycle(const char *source);
    // A live composition with nothing queued means the switch reply that
    // should have ended it was lost; finalize locally.
    void BackfillEndOp();
    // Direct input with nothing left to flush: the per-key RPC is
    // skippable.
    bool DirectInputIdle() const;
    // Per-press state that must not survive an engine or focus change.
    void DiscardPressCaches();
    // Drains via _currentContext, borrowing the focus context when no key
    // has passed through yet (without TrackContext: a non-key stack must
    // not move the layout sink).
    void ApplyPulledToBestContext();
    void UpdateModeButton();
    // An unreachable backend is passthrough typing, which is what the
    // alphanumeric badge honestly describes.
    bool DisplayedAlphanumeric() const {
        return _alphanumeric || !_backendReachable;
    }
    // The alphanumeric letter is TIP-owned: the badge must render with
    // the backend unreachable.
    std::wstring DisplayedLabel() const {
        return DisplayedAlphanumeric() ? std::wstring(L"A") : _engineLabel;
    }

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
                            const RenderOp &op);
    void CommitText(ITfContext *context, TfEditCookie cookie,
                    const std::wstring &text);
    void EndCompositionEmpty(TfEditCookie cookie);
    // Ends and drops the live composition; callers hold the write cookie.
    void EndComposition(TfEditCookie cookie);
    // `length` is the composition's UTF-16 length.
    void PaintCompositionAttributes(ITfContext *context, TfEditCookie cookie,
                                    ITfRange *range, LONG length,
                                    const RenderOp &op);
    void ClearDisplayAttribute(ITfContext *context, TfEditCookie cookie,
                               ITfRange *range);
    // Applies the verdict's render ops, exactly once per verdict.
    void ApplyVerdictRender(ITfContext *context, KeyVerdict &verdict);

    // The line rectangle of the anchorAt position (UTF-16 units into the
    // composition) in physical screen pixels; nullopt when the app has
    // no usable layout yet (the caller defers to OnLayoutChange).
    std::optional<RECT> MeasureAnchor(ITfContext *context,
                                      TfEditCookie cookie, int anchorAt);
    void TrackContext(ITfContext *context);
    // The layout sink follows _currentContext.
    void AdviseLayoutSink();
    void UnadviseLayoutSink();

    LONG _refCount = 1;
    ITfThreadMgr *_threadMgr = nullptr;
    TfClientId _clientId = TF_CLIENTID_NULL;
    DWORD _threadMgrSinkCookie = TF_INVALID_COOKIE;
    // Indexed like the DisplayAttribute.h descriptor table.
    TfGuidAtom _displayAttributeAtoms[c_DisplayAttributeCount] = {};
    ITfComposition *_composition = nullptr;
    // The context the last key event targeted; pulled ops apply here.
    ITfContext *_currentContext = nullptr;
    // Doorbell receiver; its handle travels to the backend in activate.
    HWND _messageWindow = nullptr;

    PipeClient _pipe;
    bool _sessionActive = false;
    std::vector<KeyVerdict> _pendingVerdicts;
    std::vector<RenderOp> _pulledRender;

    // Per-thread input mode, mirroring the open/close compartment
    // (1 = engine, 0 = alphanumeric).
    bool _alphanumeric = false;
    // Optimistic until a call fails, so a fresh activation does not
    // flash the degraded (alphanumeric) badge before the first key.
    bool _backendReachable = true;
    ITfCompartment *_openCloseCompartment = nullptr;
    DWORD _compartmentSinkCookie = TF_INVALID_COOKIE;
    // The active engine's id as echoed by the backend (wire form); rides
    // cycle requests so both ends step from the same position.
    std::string _engineId;
    // The active engine's badge text as echoed by the backend; the mode
    // button draws it live.
    std::wstring _engineLabel;
    bool _chordArmed = false;
    InputModeButton *_button = nullptr;
    // The taskbar theme, cached off the key path; ActivateEx seeds it and
    // the ImmersiveColorSet broadcast refreshes it.
    bool _lightTheme = true;

    DWORD _layoutSinkCookie = TF_INVALID_COOKIE;
    // The latest candidates op, kept so OnLayoutChange can re-measure and
    // re-forward it; the backend treats a repeat of the current renderId
    // as a reposition.
    uint32_t _candidatesRenderId = 0;
    int _candidatesAnchorAt = 0;
    bool _candidatesVisible = false;
    // The show could not be measured yet; OnLayoutChange owes a forward.
    bool _anchorForwardPending = false;
    RECT _forwardedAnchor = {};
};

} // namespace MacishType::Windows
