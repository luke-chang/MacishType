#pragma once

#include <msctf.h>
#include <windows.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "../Common/JsonReader.h"
#include "../Common/PipeProtocol.h"
#include "../Common/TextServiceSettings.h"
#include "../Common/WebKeyEvent.h"
#include "CapsLockRestore.h"
#include "DisplayAttribute.h"
#include "KeyTap.h"
#include "PipeClient.h"

namespace MacishType::Windows {

class InputModeButton;

// The badge alphanumeric mode draws. TIP-owned, so it renders with no
// backend at all.
inline constexpr wchar_t c_AlphanumericLabel[] = L"A";

// The MacishType text service. Thin by design: every keystroke is
// translated to the web event shape and answered by the backend in one
// synchronous pipe call from OnTestKeyDown; OnKeyDown applies the cached
// reply inside an edit session. Candidate rendering lives in the backend:
// the TIP measures the anchor and forwards the candidates op, re-measuring
// on the app's layout notifications so the panel tracks late layout and
// scrolling. A hidden top-level window receives the backend's doorbell
// for mouse-initiated ops (pulled via pullRender, applied in an async
// edit session) and for the switcher flyout's events (pulled via
// pullMenu). When the backend is unreachable the TIP degrades to
// passthrough.
class TextService : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfThreadFocusSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfTextEditSink,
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

    // ITfThreadFocusSink (the OS-level keyboard focus, as opposed to the
    // logical document focus ITfThreadMgrEventSink reports: candidates
    // left showing when the thread loses the keyboard have nothing to
    // attach to)
    STDMETHODIMP OnSetThreadFocus() override;
    STDMETHODIMP OnKillThreadFocus() override;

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

    // ITfTextEditSink (a host emptying the composition's range in an edit
    // of its own is the one trace of a text field taken away)
    STDMETHODIMP OnEndEdit(ITfContext *context, TfEditCookie cookie,
                           ITfEditRecord *record) override;

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext *context, TfLayoutCode lcode,
                                ITfContextView *view) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP
    EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **enumerator) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid,
                                         ITfDisplayAttributeInfo **info) override;

    // ITfCompartmentEventSink (the thread's keyboard open/close
    // compartment: the per-thread input mode of record; and while the user
    // has every application share the mode, the global compartment it is
    // shared through)
    STDMETHODIMP OnChange(REFGUID rguid) override;

    // The backend rang the doorbell (TSF thread): pull the queued ops
    // and apply them.
    void OnRenderPending();
    // The switcher or the menu has events for this thread (TSF thread):
    // pull them and act on them.
    void OnMenuEvent();
    // A mouse button went down in one of this thread's windows while the
    // chord's HUD was up (TSF thread): the HUD goes, the click stays.
    void OnMenuClick();
    // The host had no engine to activate (TSF thread): the thread types
    // alphanumeric, unless a later activate found one.
    void OnNoEngine();

    // The taskbar button's click: asks the host to open the switcher
    // flyout by the point, ending this thread's composition ahead of it.
    void ShowSwitcher(POINT point);
    // The taskbar button's right click: asks the host for the input
    // method's menu over the button, `area` being the button's rectangle
    // when the tray gives one, ending this thread's composition ahead of it
    // as the switcher does.
    void ShowContextMenu(POINT point, const RECT *area);
    // A completed chord with no flyout up: asks the host for the chrome-less
    // one, which waits a moment before showing; the composition stays.
    // Where the keyboard is off it does nothing.
    void ShowChordHud();

    // ImmersiveColorSet reached the callback window; the taskbar never
    // re-pulls the mode icon on its own.
    void OnThemeChanged();

    // A display change (resolution or scale) invalidates the tray's
    // drawn copy of the icon; re-pull at the new metrics.
    void OnDisplayChanged();

    void OnTextServiceSettingsChanged();

    void OnAnchorRetryTimer(UINT_PTR id);

    void ReleaseBadgeHold();

    // Sends the hide an abandoned session posted for itself, off the
    // callback that abandoned it.
    void OnHideForward(uint32_t renderId);

    // Why the anchor is re-measured outside the edit session the first
    // measurement was taken in; decides what an unusable answer means.
    enum class AnchorPass {
        // Posted after the session, or a retry with more behind it.
        Settle,
        // The ladder's end: a show still owed takes the host's answer
        // unchecked, so a host that never settles gets a window rather
        // than none.
        LastRetry,
        // The host's own layout notification.
        Layout,
    };
    // Re-measures in a read session of its own and forwards what it finds.
    void RemeasureAnchor(AnchorPass pass);

private:
    struct CandidateGeometry {
        RECT anchor = {};
        std::optional<CompositionExtent> composition;

        bool operator==(const CandidateGeometry &other) const {
            return EqualRect(&anchor, &other.anchor) &&
                   composition == other.composition;
        }
    };

    // One backend call collected inside an edit session and sent once it
    // has released the document lock. A show is held back as its measured
    // anchor rather than a request: the sinks that fire during the session
    // may place the panel first, and a stale show sent after theirs would
    // win.
    struct Forward {
        std::string request;
        std::optional<CandidateGeometry> show;
    };
    void SendForwards(const std::vector<Forward> &forwards);
    // Forwards the current candidates op at anchor and records it as the
    // one the host holds; a retry ladder waiting on it is done.
    void ForwardAnchor(const CandidateGeometry &geometry);
    // True when the host holds no anchor for the current op, or one that
    // places the panel elsewhere.
    bool AnchorForwardDue(const CandidateGeometry &measured) const;
    void ReconcileAnchor(ITfContext *context, TfEditCookie cookie,
                         AnchorPass pass);
    void PostSettleAnchor();
    void ScheduleAnchorRetries();
    void CancelAnchorRetries();
    void StopCandidateTracking();
    void AbandonCandidates(const char *source);
    // Runs body in an edit session, keeping the context and this service
    // alive until it has run or been dropped. Returns whether it ran before
    // this returned: a store may answer even a synchronous request by
    // queueing it, so a caller that needs the edit to land ahead of
    // something else has to ask rather than read the HRESULT. A body
    // that runs late must therefore own everything it touches.
    bool RunEditSession(ITfContext *context, DWORD flags,
                        std::function<void(TfEditCookie)> body);

    ~TextService();

    // What a key taken by ClaimPassthrough does to the commit it rides
    // with.
    struct CommitEdit {
        std::string append;
        bool eraseTail = false;
    };

    // One physical press's verdict, the backend's or alphanumeric mode's
    // own, produced by the first query (usually OnTestKeyDown) and consumed
    // by the matching OnKeyDown.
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
        // ClaimPassthrough took a key the engine declined: the ops
        // still belong to the test phase though the verdict now reads
        // handled.
        bool claimed = false;
        CommitEdit commitEdit;
        JsonValue reply;
        // Alphanumeric mode's own press, decided here rather than by the
        // backend: the full-width toggle to turn over (a held key's repeats
        // are taken without it), or the full-width text the key types.
        bool alphanumericToggle = false;
        std::string alphanumericText;
    };

    KeyVerdict *FindVerdict(WPARAM wparam, LPARAM lparam);
    void StoreVerdict(KeyVerdict verdict);
    void DropVerdict(WPARAM wparam);
    // The press's verdict, out of its slot.
    std::optional<KeyVerdict> TakeVerdict(WPARAM wparam, LPARAM lparam);
    void MarkVerdictReleased(WPARAM wparam);
    // The verdict a test phase answers with: this press's own, not a
    // repeat's and not one already released.
    KeyVerdict *ReusableVerdict(WPARAM wparam, LPARAM lparam);
    // nullopt = backend unreachable; the key passes through.
    std::optional<KeyVerdict> QueryBackend(ITfContext *context, WPARAM wparam,
                                           LPARAM lparam);
    // In an IMM32 application CUAS hands a finished composition over on
    // the application's own schedule, which a key left to the application
    // beats. Take the key instead and let it act on the commit it rides
    // with: type its character, or erase the one Backspace would have. A
    // key without either spends itself landing the text. Shortcuts stay
    // with the application rather than be swallowed.
    void ClaimPassthrough(ITfContext *context, const WebKeyEvent &event,
                          KeyVerdict &verdict);
    void EnsureSessionActive();
    // The focus side of the session: a document gaining focus starts a
    // session on the host, losing it ends the session (the context
    // stays); TSF deactivation releases the context.
    void FocusGained(ITfDocumentMgr *document);
    void FocusLost();
    void ReleaseContext();
    // Holds a reference so the pointer cannot be reused by another
    // document while it is the comparison key; returns whether it changed.
    bool TrackFocusedDocument(ITfDocumentMgr *document);
    // Every backend call funnels through here: reachability feeds the
    // mode badge, and a reconnect that lands on a different host instance
    // voids the context and session the previous one held, reply or no
    // reply. handForeground as for PipeClient::Call.
    std::optional<std::string> CallBackend(const std::string &request,
                                           bool handForeground = false);

    // -1 = the compartment is absent or was never written.
    long ReadOpenCloseValue();
    void WriteOpenCloseValue(long value);
    // Writes the compartment to match the mode; returns what it held.
    long AlignOpenCloseValue();
    void SeedMode(const TextServiceSettings &settings);
    // The user's input reaches this thread: it has the document focus, or
    // the thread focus (which trails the document focus by ~100 ms either
    // way), and the keyboard focus has not gone to another thread.
    bool UserIsHere() const;
    bool ThreadFocused() const;
    // A document with the keyboard off (a password field) has the focus,
    // which holds the mode; no document at all does not count.
    bool FocusedDocumentKeyboardOff() const;
    bool Sharing() const { return _sharedCompartment != nullptr; }
    // Opens the global compartment the input mode is shared through, or
    // lets go of it, as `share` says. Only a thread that shares holds it:
    // each one holding it adds to the cost of every write.
    void UpdateSharing(bool share);
    // `clear` empties the shared mode, so sharing turned on again later
    // starts afresh rather than from where this period left it.
    void StopSharing(bool clear);
    // The mode every application shares, true for alphanumeric; nullopt
    // when this thread does not share or none is set yet.
    std::optional<bool> SharedMode() const;
    // Makes this thread's mode the shared one; not where the keyboard is
    // off, whose held mode speaks for no other application.
    void PublishMode(const char *source);
    // Takes the shared mode if one is set and this thread's differs.
    void FollowSharedMode(const char *source);
    // As the focus arrives: takes the shared mode if this thread's differs
    // (it missed a change, or its own application wrote one while the user
    // was elsewhere), or makes this thread's the shared one if none is set.
    void ReconcileSharedMode(const char *source);
    // Takes the shared mode in place of this thread's.
    void FollowMode(bool alphanumeric, const char *source);
    // Ctrl+Shift engine cycling, where CtrlShiftCyclesEngines says so.
    // Bookkeeping runs in both down handlers, firing in both up handlers —
    // hosts deliver either the test series or the real series, never
    // reliably both.
    void ChordKeyDown(WPARAM wparam);
    // True when a completed chord should step the switcher.
    bool ChordKeyUp(WPARAM wparam);
    // The chord and the tap, for both key-down sinks.
    void GestureKeyDown(WPARAM wparam, LPARAM lparam);
    // The alphanumeric mode key: Shift or Caps Lock tapped on its own
    // switches modes the way Ctrl+Space does. Fed from the same sinks as
    // the chord. The same presses and releases keep _shiftUsed.
    void TapKeyDown(WPARAM wparam, LPARAM lparam);
    // `test`: the test sink's phase of the release.
    void TapKeyUp(WPARAM wparam, LPARAM lparam, bool test);
    void ShiftTapPress(LPARAM lparam);
    void ShiftTapRelease();
    bool CapsTapRuledOut();
    void CapsTapPress(LPARAM lparam);
    void CapsTapRelease();
    void CapsReleaseOnly(bool test);
    // Rules out each tap under way but `spare`: any other key's press or
    // release, the mouse, a flyout opening. The mouse hook stays as it is.
    void InterruptTaps(const char *cause, const KeyTap *spare = nullptr);
    // A Caps Lock tap switches modes without leaving Caps Lock toggled.
    void RestoreCapsLock();
    // True for a key RestoreCapsLock sent, which no sink acts on.
    bool HearRestoreKey(WPARAM wparam, LPARAM lparam, bool down);
    // True for a Caps Lock event the system made, which no sink acts on.
    bool TakeShiftLockEcho(WPARAM wparam);
    // For a chord or tap under way whose key-ups may never arrive.
    void ResetKeyGestures();
    // The body both key-up sinks share.
    // `test`: the test sink's phase.
    void KeyUp(ITfContext *context, WPARAM wparam, LPARAM lparam, bool test,
               BOOL *eaten);
    void FireChord(const char *phase);
    // Settles a switch reply: adopt the echoed state, drop the previous
    // engine's per-press caches, queue the finalizing ops; a kept session
    // only has its badge refreshed.
    void ApplyModeReply(std::optional<std::string> reply,
                        const char *source);
    // The lightweight half shared with activate replies (key-path
    // stacks): adopt the engine echo only — no verdict clearing, no ops,
    // no edit sessions.
    void SyncModeFromReply(const JsonValue &reply, const char *source);
    // Switches this thread's mode. Alphanumeric has no backend session:
    // entering it ends the session (the reply carries the ops that
    // finalize the composition), leaving it starts one -- unless the
    // switch is `followed`: a mode this thread did not switch to itself
    // (the shared one, or its own application's write while the user was
    // elsewhere), which starts none and sets no shared mode.
    void SwitchMode(bool alphanumeric, const char *source,
                    bool followed = false);
    // The tail every mode change shares once the bit is set and the
    // session's fate decided: queued ops land, the compartment and badge
    // follow, a focused thread gets its session back, and a shared mode
    // takes this one. A followed change leaves the ops, the session and
    // the shared mode alone.
    void AdoptMode(const char *source, bool followed = false);
    // While sharing: takes the engine every application shares as the host
    // last stored it (lastUsedEngineState), so the badge names it even in
    // a thread the user is away from; the next activate confirms it.
    void AdoptSharedEngine(const char *source);
    // The badge needs a label before an activate reply brings the engine's:
    // a thread that names no engine starts on the one last used, which the
    // host keeps in lastUsedEngineState.
    void EnsureEngineLabel();
    // A live composition with nothing queued means the switch reply that
    // should have ended it was lost; finalize locally.
    void BackfillEndOp();
    // Per-press state that must not survive an engine or focus change.
    void DiscardPressCaches();
    // Drains via _currentContext, borrowing the focus context when no key
    // has passed through yet (without TrackContext: a non-key stack must
    // not move the layout sink).
    void ApplyPulledToBestContext();
    // The top context of the document in focus, for the caller to release;
    // null without one.
    ITfContext *FocusedContext() const;
    // What the application has selected, its first c_MaxSelectedUnits; empty
    // where the keyboard is off, as in a password field, or when the
    // application does not let it be read right now.
    std::wstring SelectedText();
    void QueueRenderOps(const JsonValue &reply);
    // A flyout opened: the host ended this thread's session on the way in,
    // and the reply carries the ops that finalize the composition.
    void AdoptEndedSession(const JsonValue &reply);
    void UpdateModeButton();
    // Reads the full-width modes again and shows the result.
    void RefreshFullwidth();
    // The keyboard state and the mode the badge shows: those in effect,
    // unless the badge holds the mode (_badgeHoldsMode).
    bool BadgeKeyboardOff() const { return _keyboardOff && !_badgeHoldsMode; }
    bool BadgeAlphanumeric() const {
        return _alphanumeric || BadgeKeyboardOff();
    }
    // Whether the badge marks full-width characters as on: where the keyboard
    // is off nothing types them.
    bool FullwidthShown() const {
        if (BadgeKeyboardOff()) {
            return false;
        }
        return _alphanumeric ? _fullwidthState.alphanumeric
                             : _engineFullwidthInput &&
                                   _fullwidthState.EngineOn(_engineId);
    }
    // Alphanumeric mode's verdict on a press, handled when the key is the
    // mode's own: Shift + Space turns its full-width mode over (unless the
    // user turned that key off), and with that mode on a key that has a
    // full-width form types that form. None is where there is no context to
    // write into.
    KeyVerdict AlphanumericVerdict(ITfContext *context, WPARAM wparam,
                                   LPARAM lparam) const;
    // Asks the host to turn alphanumeric mode's full-width mode over;
    // whether it did.
    bool ToggleAlphanumericFullwidth();
    // See _keyboardOff.
    bool AlphanumericInEffect() const {
        return _alphanumeric || _keyboardOff;
    }
    // The letter is TIP-owned, so this renders with no backend at all.
    std::wstring DisplayedLabel() const {
        return BadgeAlphanumeric() ? std::wstring(c_AlphanumericLabel)
                                   : _engineLabel;
    }
    // Whether the keyboard is off where the focus is, no focused document
    // counting as off (`noDocument` tells which). `leaving` is a context
    // being popped.
    bool FocusKeyboardOff(ITfContext *leaving = nullptr,
                          bool *noDocument = nullptr) const;
    // `source` names what reported the change, for the log.
    void SetKeyboardOff(bool off, const char *source);
    // Judged again from the focus.
    void SettleKeyboardOff(const char *source, ITfContext *leaving = nullptr);
    bool LeavesKeyAlone(ITfContext *context, WPARAM wparam, LPARAM lparam,
                        bool down);

    // The switcher or the menu that is up for this thread.
    enum class Flyout { None, Switcher, ContextMenu };
    bool MenuOpen() const { return _openFlyout != Flyout::None; }
    // Asks the host for a flyout and takes this thread's keys on success;
    // the parsed reply comes back for the caller's own follow-up.
    std::optional<JsonValue> RequestFlyout(Flyout flyout, const char *method,
                                           const std::string &request);
    std::optional<JsonValue> OpenSwitcher(POINT anchor, bool hud);
    // Forwards a navigation key the switcher answers; the rest are
    // dropped.
    void MenuKeyDown(WPARAM wparam);
    void MenuKey(const char *key);
    // The pick that ends a chord's selection pass, once both modifiers
    // are up.
    void MenuChordReleaseCheck();
    // Takes the flyout down from this side; a closed event that still
    // arrives finds nothing to clear.
    void DismissMenu(const char *source);
    // The flyout is no longer this thread's: clears the flags and the click
    // watch together, whichever way it went.
    void MenuClosed();
    // Hooks this thread's mouse messages while the HUD is up (the full
    // flyout's shield does that job for it) or a tap is under way, and
    // unhooks once neither is.
    void UpdateClickWatch();
    static LRESULT CALLBACK ClickHookProc(int code, WPARAM wparam,
                                          LPARAM lparam);

    void ApplyRender(ITfContext *context, const JsonValue &reply,
                     const CommitEdit &edit);
    // Applies ops under one edit cookie; candidates ops become forwards
    // collected into `forwards` and sent after the ops landed.
    void ApplyRenderOps(ITfContext *context, TfEditCookie cookie,
                        const std::vector<RenderOp> &ops,
                        std::vector<Forward> *forwards);
    // Absorbs _pulledRender under the given cookie.
    void DrainPulled(ITfContext *context, TfEditCookie cookie,
                     std::vector<Forward> *forwards);
    void RequestApplyPulled(ITfContext *context);
    // Lands _pulledRender before the key goes on: in a synchronous session
    // when the store grants one, through the async path otherwise, late
    // but in order. Whichever session drains first leaves the other
    // nothing to do.
    void DrainPulledBeforeKey(ITfContext *context);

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

    // Why there is no anchor decides what the caller does: a layout that
    // is merely not ready yet is worth waiting for, an emptied
    // composition never will be.
    struct AnchorMeasurement {
        std::optional<CandidateGeometry> geometry;
        bool fieldGone = false;
    };

    // The line rectangle of the anchorAt position (UTF-16 units into the
    // composition) in physical screen pixels; no rectangle when the app
    // has no usable layout yet (a later re-measure owes the forward).
    // strict rejects a rectangle that cannot belong to the focused view.
    AnchorMeasurement MeasureAnchor(ITfContext *context, TfEditCookie cookie,
                                    int anchorAt, bool strict);
    // True when the composition is live and its range is empty: the host
    // took the field away without ending the composition. Nothing
    // composing means nothing to anchor a candidate window to either.
    bool CompositionEmptied(TfEditCookie cookie);
    void TrackContext(ITfContext *context);
    // Both context sinks follow _currentContext.
    void AdviseContextSinks();
    void UnadviseContextSinks();

    LONG _refCount = 1;
    ITfThreadMgr *_threadMgr = nullptr;
    TfClientId _clientId = TF_CLIENTID_NULL;
    DWORD _threadMgrSinkCookie = TF_INVALID_COOKIE;
    DWORD _threadFocusSinkCookie = TF_INVALID_COOKIE;
    // Indexed like the DisplayAttribute.h descriptor table.
    TfGuidAtom _displayAttributeAtoms[c_DisplayAttributeCount] = {};
    ITfComposition *_composition = nullptr;
    // The context the last key event targeted; pulled ops apply here.
    ITfContext *_currentContext = nullptr;
    // Doorbell receiver; its handle travels to the backend in activate.
    HWND _messageWindow = nullptr;

    PipeClient _pipe;
    bool _sessionActive = false;
    // The last activate found no engine to run on.
    bool _noEngine = false;
    // The host's name for this thread's session, 0 until the first
    // activate; survives focus changes and reconnects to the same host.
    uint32_t _context = 0;
    // The host instance _context was issued by.
    uint32_t _hostInstance = 0;
    // The document whose focus the session follows; hosts report the
    // same one more than once per focus change (Edge: five times).
    ITfDocumentMgr *_focusedDocument = nullptr;
    // No document has the focus, or the application turned the keyboard
    // off in it (a password field): the thread is alphanumeric until a text
    // focus returns, and _alphanumeric holds the mode to return to. Keys
    // are judged by the context each one arrives in.
    bool _keyboardOff = false;
    // The focus left for another application with the keyboard on: the
    // badge goes on showing the mode rather than the keyboard off
    // (FocusLost). Ends when the keyboard or the thread focus comes back,
    // or on a timer where the thread focus never left.
    bool _badgeHoldsMode = false;
    std::vector<KeyVerdict> _pendingVerdicts;
    std::vector<RenderOp> _pulledRender;

    // This thread's input mode and the authority for it: the shared
    // open/close compartment is written to match, never read back as
    // state. While the keyboard is off the compartment may disagree with
    // it; a text focus returning rewrites it from this. Survives
    // deactivation, so a window returns to the mode it was left in; a
    // service's first activation starts in the user's default input mode.
    // While every application shares the mode, the shared one rules: this
    // follows it, and a switch made here sets it.
    bool _alphanumeric = true;
    bool _activatedBefore = false;
    ITfCompartment *_openCloseCompartment = nullptr;
    DWORD _compartmentSinkCookie = TF_INVALID_COOKIE;
    // Held only while the user has every application share the mode.
    ITfCompartment *_sharedCompartment = nullptr;
    DWORD _sharedSinkCookie = TF_INVALID_COOKIE;
    // Why the global compartment last failed to open.
    HRESULT _sharingError = S_OK;
    // The active engine's id as echoed by the backend (wire form); rides
    // cycle requests so both ends step from the same position. Survives
    // deactivation as the mode does, with the three below: the host forgets
    // the context then, and the next activate names the engine the window
    // was left on, unless the mode is shared (the host's last used rules).
    std::string _engineId;
    // The active engine's badge text as echoed by the backend; the mode
    // button draws it live.
    std::wstring _engineLabel;
    // The same engine's spelled-out name, which the button's text surface
    // and its tooltip carry.
    std::wstring _engineName;
    // Whether the same engine's full-width mode works here, as the last
    // reply's fullwidthInput said, or lastUsedEngineState's while sharing.
    bool _engineFullwidthInput = false;
    // Whether that came from a reply for a session the host may still hold,
    // which a shared state naming the same engine does not override.
    bool _engineFullwidthFromReply = false;
    // The full-width modes as last read from the text service key: on
    // activation, on every activate or switch reply, whenever the host
    // broadcasts a change, and after this thread turned alphanumeric's over.
    FullwidthState _fullwidthState;
    bool _chordArmed = false;
    // While a flyout is up every key is taken and the navigation ones
    // forwarded, until the host reports it closed. Losing the host clears
    // it too, or the keys would be eaten for good. A chord takes the menu
    // down rather than reaching it.
    Flyout _openFlyout = Flyout::None;
    // A Ctrl+Shift chord completed while the switcher was up moved its
    // selection; releasing both modifiers then picks it.
    bool _menuChordActive = false;
    bool _hudClickWatch = false;
    // Taps under way, each with the keyboard state at its press: a key the
    // sink never heard of (one a system hotkey took) still shows there.
    KeyTap _shiftTap;
    ShiftSide _shiftTapSide = ShiftSide::Unknown;
    BYTE _shiftTapKeyState[256] = {};
    KeyTap _capsTap;
    BYTE _capsTapKeyState[256] = {};
    // The Shift held now has gone with a key other than Space, a modifier or
    // a lock key, so Shift + Space is an ordinary key rather than the
    // full-width toggle.
    bool _shiftUsed = false;
    // A release-only tap's test phase switched modes, which its real phase
    // must not do again.
    bool _capsReleaseOnlyTaken = false;
    CapsLockRestore _capsRestore;
    // Thread-local mouse hook; see UpdateClickWatch.
    HHOOK _clickHook = nullptr;
    InputModeButton *_button = nullptr;
    // The taskbar theme, cached off the key path; ActivateEx seeds it and
    // the ImmersiveColorSet broadcast refreshes it.
    bool _lightTheme = true;

    DWORD _layoutSinkCookie = TF_INVALID_COOKIE;
    DWORD _textEditSinkCookie = TF_INVALID_COOKIE;
    // Set while this service requests a read/write edit session on
    // _currentContext: a store that grants it at once reports it through
    // OnEndEdit inside that call, and a write of this service's own leaves
    // the sink nothing to examine. A session the store defers runs outside
    // the scope and is examined like the application's.
    bool _inOwnEdit = false;
    // The latest candidates op, kept so a later re-measure can re-forward
    // it; the backend treats a repeat of the current renderId as a
    // reposition.
    uint32_t _candidatesRenderId = 0;
    int _candidatesAnchorAt = 0;
    bool _candidatesVisible = false;
    // The anchor the host was last given for the current op; empty while
    // one is owed, whether not measured yet or measured from a layout the
    // host has since replaced.
    std::optional<CandidateGeometry> _sentGeometry;
};

} // namespace MacishType::Windows
