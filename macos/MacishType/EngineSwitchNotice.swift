import Carbon.HIToolbox
import Cocoa
import OSLog

/// Shows an external engine's icon at the caret for a moment once the user
/// switches to it. The system's own indicator names only the slot the engine is
/// loaded in; the bundled engines it already tells apart.
///
/// A focus change sets a session's mode just as a switch does, so the mode only
/// counts together with the system's word that the selected input source
/// changed; the two come in no promised order. The focus can change the source
/// as well, between apps or around a password field: that is no switch.
final class EngineSwitchNotice: NSObject {
    static let shared = EngineSwitchNotice()

    static let enabledKey = "showsEngineIconOnSwitch"
    static let defaultEnabled = true

    private static var isEnabled: Bool {
        UserDefaults.standard.object(forKey: enabledKey) as? Bool ?? defaultEnabled
    }

    struct Target {
        let icon: NSImage
        let caret: NSRect
        let windowLevel: CGWindowLevel
        let bundleIdentifier: String?
    }

    private struct Session {
        weak var owner: AnyObject?
        let modeID: String
        let setAt: ContinuousClock.Instant
        let target: () -> Target?
    }

    /// How long before the system's word another event of the switch can come.
    /// After it, `displayEnd` is the limit: loading the engine can take a while.
    private static let pairingInterval = Duration.milliseconds(500)
    /// Lets the client settle before it is asked for its caret, outside the
    /// IMK callback it may be waiting on.
    private static let settleDelay = DispatchTimeInterval.milliseconds(80)
    /// Measured from the switch, when the system's own indicator goes.
    private static let displayEnd = Duration.milliseconds(1505)

    private var selectedSourceID: String?
    /// Secure input was on once the selected source had settled. A change after
    /// it goes off is a password field putting back the source it replaced.
    private var cameWithSecureInput = false
    private var switchedAt: ContinuousClock.Instant?
    private var appActivatedAt: ContinuousClock.Instant?
    /// Every session with a mode, the newest last: a short-lived system
    /// service can start one right after the client the user is in.
    private var sessions: [Session] = []
    private weak var shownOwner: AnyObject?
    private var pendingShow: DispatchWorkItem? {
        didSet { oldValue?.cancel() }
    }
    private var hideTimer: DispatchSourceTimer? {
        didSet { oldValue?.cancel() }
    }
    private lazy var panel = EngineSwitchNoticePanel()

    // MARK: - Events

    func startObserving() {
        selectedSourceID = Self.currentSourceID()
        // The default behavior holds notifications back while the app is
        // inactive, which an input method always is.
        DistributedNotificationCenter.default().addObserver(
            self, selector: #selector(selectedSourceChanged(_:)),
            name: .init(kTISNotifySelectedKeyboardInputSourceChanged as String),
            object: nil, suspensionBehavior: .deliverImmediately)
        NSWorkspace.shared.notificationCenter.addObserver(
            self, selector: #selector(appActivated(_:)),
            name: NSWorkspace.didActivateApplicationNotification, object: nil)
    }

    @objc private func selectedSourceChanged(_ notification: Notification) {
        // The new source reads back only once the notification is through.
        DispatchQueue.main.async { [self] in
            let sourceID = Self.currentSourceID()
            log("source \(selectedSourceID ?? "nil") -> \(sourceID ?? "nil")")
            guard sourceID != selectedSourceID else { return }
            selectedSourceID = sourceID
            dismiss()
            if cameWithSecureInput, !IsSecureEventInputEnabled() {
                cameWithSecureInput = false
                log("skipped: put back after a password field")
                return
            }
            // Secure input can go on after the source has changed.
            DispatchQueue.main.asyncAfter(deadline: .now() + Self.settleDelay) { [self] in
                cameWithSecureInput = IsSecureEventInputEnabled()
            }
            // With a source remembered per document, changing apps changes the
            // source too.
            if let appActivatedAt, appActivatedAt.duration(to: .now) < Self.pairingInterval {
                log("skipped: came with an app change")
                return
            }
            switchedAt = .now
            scheduleShow()
        }
    }

    @objc private func appActivated(_ notification: Notification) {
        log("app activated")
        appActivatedAt = .now
        dismiss()
    }

    /// `target` is asked later, and only for a switch; nil leaves the notice to
    /// an older session.
    func sessionModeSet(_ modeID: String, owner: AnyObject, target: @escaping () -> Target?) {
        log("mode \(modeID)")
        sessions.removeAll { $0.owner == nil || $0.owner === owner }
        sessions.append(Session(owner: owner, modeID: modeID, setAt: .now, target: target))
        scheduleShow()
    }

    func sessionEnded(owner: AnyObject) {
        log("session ended")
        sessions.removeAll { $0.owner === owner }
        if shownOwner === owner { hidePanel() }
    }

    /// The user has moved on: the switch is no longer news.
    func dismiss() {
        switchedAt = nil
        pendingShow = nil
        hidePanel()
    }

    // MARK: - Showing

    /// `awaitsIndicator`: with no indicator up, look once more, `settleDelay`
    /// later, before taking its place. In a busy app it comes up late.
    private func scheduleShow(awaitsIndicator: Bool = true) {
        guard let switchedAt, switchedAt.duration(to: .now) < Self.displayEnd,
              Self.isEnabled else { return }
        let show = DispatchWorkItem { [weak self] in self?.showNow(awaitsIndicator: awaitsIndicator) }
        pendingShow = show
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.settleDelay, execute: show)
    }

    private func showNow(awaitsIndicator: Bool) {
        guard let switchedAt else { return }
        for session in sessions.reversed()
        where session.modeID == selectedSourceID && session.setAt > switchedAt - Self.pairingInterval {
            let target = session.target()
            // Asking the client can let a key or a focus change in.
            guard self.switchedAt == switchedAt else { return }
            guard let target, sessions.contains(where: { $0.owner === session.owner }),
                  let screen = NSScreen.screens.first(where: { $0.frame.contains(target.caret.origin) })
            else { continue }
            let hasIndicator = EngineSwitchNoticePlacement.hasIndicator(
                among: OnScreenWindows.frames(), caret: target.caret, in: screen.visibleFrame)
            if awaitsIndicator, !hasIndicator {
                scheduleShow(awaitsIndicator: false)
                return
            }
            let remaining = Self.displayEnd - switchedAt.duration(to: .now)
            guard remaining > .zero else { break }
            log("shown at \(NSStringFromRect(target.caret))")
            self.switchedAt = nil
            shownOwner = session.owner
            hidePanel(after: remaining)
            panel.show(target, in: screen.visibleFrame, hasIndicator: hasIndicator)
            return
        }
        log("skipped: no session, no icon, no caret, or too late")
    }

    private func hidePanel(after delay: Duration) {
        // Strict: a coalesced timer runs late enough to outlast the system's
        // indicator visibly.
        let timer = DispatchSource.makeTimerSource(flags: .strict, queue: .main)
        timer.schedule(deadline: .now() + delay / .seconds(1), leeway: .milliseconds(1))
        timer.setEventHandler { [weak self] in self?.hidePanel() }
        timer.resume()
        hideTimer = timer
    }

    private func hidePanel() {
        guard hideTimer != nil else { return }
        hideTimer = nil
        panel.orderOut(nil)
    }

    // MARK: - Helpers

    private static func currentSourceID() -> String? {
        TISCopyCurrentKeyboardInputSource()?.takeRetainedValue().string(kTISPropertyInputSourceID)
    }

    private func log(_ message: @autoclosure () -> String) {
        #if DEBUG
        let text = message()
        Logger.engineSwitchNotice.info("\(text, privacy: .public)")
        #endif
    }
}

// MARK: - Placement

/// Keeps the notice clear of the system's own input source indicator, which
/// goes under the caret, or above it when it would come too close to the
/// bottom of the screen. With no indicator up, the notice takes its place.
enum EngineSwitchNoticePlacement {
    /// Between the caret, the indicator and the notice.
    private static let gap: CGFloat = 4
    static let indicatorHeight: CGFloat = 23
    /// What the indicator keeps from the screen's edges, and the notice too.
    private static let edgeMargin: CGFloat = 2
    /// The indicator's window is never higher than this, the room around the
    /// capsule included. It can be any width: while the switching shortcut is
    /// held, it lists every input source.
    private static let indicatorWindowMaxHeight: CGFloat = 120

    /// Next to the caret, or to both it and the indicator when that is up.
    static func origin(for size: NSSize, caret: NSRect, in visibleFrame: NSRect,
                       hasIndicator: Bool) -> NSPoint {
        let bounds = visibleFrame.insetBy(dx: edgeMargin, dy: edgeMargin)
        let taken = hasIndicator ? caret.union(spot(nextTo: caret, in: bounds)) : caret
        return NSPoint(
            x: max(bounds.minX, min(caret.minX - size.width / 2, bounds.maxX - size.width)),
            y: min(spot(nextTo: taken, in: bounds).minY, bounds.maxY - size.height))
    }

    /// Whether one of `windows` is the indicator's: a short one around the spot
    /// the indicator takes.
    static func hasIndicator(among windows: [NSRect], caret: NSRect, in visibleFrame: NSRect) -> Bool {
        let indicator = spot(nextTo: caret, in: visibleFrame.insetBy(dx: edgeMargin, dy: edgeMargin))
        return windows.contains {
            $0.height <= indicatorWindowMaxHeight
                && $0.contains(NSPoint(x: indicator.midX, y: indicator.midY))
        }
    }

    /// Under `rect` when there is room, else above it: the center line of a
    /// capsule, the indicator and the notice being as high as each other.
    private static func spot(nextTo rect: NSRect, in bounds: NSRect) -> NSRect {
        let below = rect.minY - gap - indicatorHeight
        return NSRect(x: rect.minX, y: below < bounds.minY ? max(rect.maxY + gap, bounds.minY) : below,
                      width: 0, height: indicatorHeight)
    }
}

// MARK: - EngineSwitchNoticePanel

/// Sized and colored after the system's own input source indicator, which is
/// glass tinted with the client's accent color on macOS 26 and later. Like it,
/// the panel follows the system's appearance, not the client's.
private final class EngineSwitchNoticePanel: NSPanel {
    private static let height = EngineSwitchNoticePlacement.indicatorHeight
    private static let widthRange: ClosedRange<CGFloat> = 30...90
    private static let iconHeight: CGFloat = 15
    private static let horizontalPadding: CGFloat = 7.5

    private let content = NSView()
    private let imageView = NSImageView()

    /// Glass drops its tint in a window that looks inactive, as this one
    /// always would (private API).
    @objc(hasMainAppearance) private var looksMain: Bool { true }

    init() {
        super.init(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel],
                   backing: .buffered, defer: true)
        // As a hideable window, ordering it front would unhide the whole app.
        canHide = false
        isOpaque = false
        backgroundColor = .clear
        hasShadow = false
        ignoresMouseEvents = true
        if #available(macOS 26, *) {
            let glass = NSGlassEffectView()
            glass.cornerRadius = Self.height / 2
            glass.contentView = content
            // The indicator has none of the faint shadow glass casts.
            glass.wantsLayer = true
            glass.layer?.cornerRadius = Self.height / 2
            glass.layer?.masksToBounds = true
            contentView = glass
        } else {
            content.wantsLayer = true
            content.layer?.cornerRadius = Self.height / 2
            contentView = content
        }

        imageView.imageScaling = .scaleProportionallyUpOrDown
        imageView.translatesAutoresizingMaskIntoConstraints = false
        // The image's own size would otherwise stretch the window.
        for orientation in [NSLayoutConstraint.Orientation.horizontal, .vertical] {
            imageView.setContentCompressionResistancePriority(.init(1), for: orientation)
            imageView.setContentHuggingPriority(.init(1), for: orientation)
        }
        content.addSubview(imageView)
        NSLayoutConstraint.activate([
            imageView.centerYAnchor.constraint(equalTo: content.centerYAnchor),
            imageView.heightAnchor.constraint(equalToConstant: Self.iconHeight),
            imageView.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: Self.horizontalPadding),
            imageView.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -Self.horizontalPadding),
        ])
    }

    func show(_ target: EngineSwitchNotice.Target, in visibleFrame: NSRect, hasIndicator: Bool) {
        level = NSWindow.Level(rawValue: Int(target.windowLevel) + 1)
        applyColors(accent: ThemeManager.shared.accentColor(bundleIdentifier: target.bundleIdentifier))

        imageView.image = target.icon
        let aspectRatio = target.icon.size.width / max(1, target.icon.size.height)
        let fitting = ceil(Self.iconHeight * aspectRatio + 2 * Self.horizontalPadding)
        let width = min(max(fitting, Self.widthRange.lowerBound), Self.widthRange.upperBound)
        let size = NSSize(width: width, height: Self.height)
        let origin = EngineSwitchNoticePlacement.origin(
            for: size, caret: target.caret, in: visibleFrame,
            hasIndicator: hasIndicator)
        setFrame(NSRect(origin: origin, size: size), display: true)
        orderFrontRegardless()
    }

    private func applyColors(accent: NSColor) {
        // Resolved here: an app's own accent can differ between light and dark.
        var fill = accent
        effectiveAppearance.performAsCurrentDrawingAppearance {
            fill = accent.usingColorSpace(.sRGB) ?? accent
        }
        if #available(macOS 26, *), let glass = contentView as? NSGlassEffectView {
            glass.tintColor = fill
        } else {
            content.layer?.backgroundColor = fill.cgColor
        }
        // Dark ink goes only on an accent as light as yellow.
        let brightness = fill.usingColorSpace(.genericGamma22Gray)?.whiteComponent ?? 0
        let ink: NSColor = brightness > 0.7
            ? .black.withAlphaComponent(0.7) : .white.withAlphaComponent(0.95)
        imageView.contentTintColor = ink
    }
}
