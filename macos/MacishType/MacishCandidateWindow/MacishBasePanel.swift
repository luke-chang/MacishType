import Cocoa

class FlippedView: NSView {
    override var isFlipped: Bool { true }
}

// MARK: -

class MacishBasePanel: NSPanel, CandidateItemClickable {

    var impl: CandidateWindowImpl!
    let style: CandidateWindow.Style

    static let separatorHeight: CGFloat = 1
    static let defaultCornerRadius: CGFloat = 6

    private(set) var highlightColor: NSColor = .selectedContentBackgroundColor
    private(set) var didDrag = false
    private(set) var configuration = CandidateWindowConfiguration()
    var animationDuration: TimeInterval { configuration.animationDuration }
    var candidates: [Candidate] { impl.candidates }
    var selectedIndex: Int { impl.selectedIndex }
    var hasSelection: Bool { impl.hasSelection }
    var indexLabels: String { configuration.indexLabels }
    var pageSize: Int { configuration.pageSize }

    /// Display label for a 0-based page position, or `""` when the position
    /// is beyond `indexLabels.count` (candidate still shows but no label).
    func label(for position: Int) -> String {
        guard position < indexLabels.count else { return "" }
        return String(indexLabels[indexLabels.index(indexLabels.startIndex, offsetBy: position)])
    }
    let maxDisplayCandidates = 200
    var isAnimating: Bool { frameDisplayLink != nil || activeMove != nil }
    private(set) var itemHeight: CGFloat = 0
    private(set) var baseColumnWidth: CGFloat = 0

    // MARK: - View Hierarchy

    private(set) var backdrop: MacishBackdrop!
    var scrollView: NSScrollView!
    var candidateContainer: FlippedView!
    var rowHighlightView: MacishHighlightView?
    var separatorViews: [MacishSeparatorView] = []

    private enum WindowPlacement {
        case below, above, left, right
    }

    private var themeObserver: (any NSObjectProtocol)?
    private var scrollerStyleObserver: (any NSObjectProtocol)?
    private var previousPlacement: WindowPlacement?
    /// Where the window was last placed; `setContentSize` keeps the
    /// bottom-left corner instead.
    private var previousTopLeft: NSPoint = .zero
    private var dragOffset: NSPoint = .zero
    private var dragStartScreen: NSPoint = .zero

    // MARK: - Computed

    var displayCount: Int { min(candidates.count, maxDisplayCandidates) }
    var lastShowNearRect: NSRect { impl.lastShowNearRect }

    // MARK: - Init

    init(style: CandidateWindow.Style) {
        self.style = style
        super.init(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        self.level = .floating
        // Shows over other apps while the user types. As a hideable window,
        // ordering it front would unhide the whole app and bring back the
        // windows the user hid.
        self.canHide = false
        self.isOpaque = false
        self.backgroundColor = .clear
        self.hasShadow = true
        setupUI()
        themeObserver = NotificationCenter.default.addObserver(
            forName: ThemeManager.systemAppearanceDidChange,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.syncTheme()
        }
        scrollerStyleObserver = NotificationCenter.default.addObserver(
            forName: NSScroller.preferredScrollerStyleDidChangeNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.handleScrollerStyleChange()
        }
    }

    @MainActor deinit {
        if let observer = themeObserver {
            NotificationCenter.default.removeObserver(observer)
        }
        if let observer = scrollerStyleObserver {
            NotificationCenter.default.removeObserver(observer)
        }
    }

    private func setupUI() {
        backdrop = .make()
        self.contentView = backdrop.view

        scrollView = NSScrollView()
        scrollView.translatesAutoresizingMaskIntoConstraints = false
        scrollView.drawsBackground = false
        scrollView.hasVerticalScroller = true
        scrollView.hasHorizontalScroller = false
        scrollView.autohidesScrollers = true
        scrollView.scrollerStyle = NSScroller.preferredScrollerStyle
        let contentArea = backdrop.contentArea
        contentArea.addSubview(scrollView)
        NSLayoutConstraint.activate([
            scrollView.topAnchor.constraint(equalTo: contentArea.topAnchor),
            scrollView.leadingAnchor.constraint(equalTo: contentArea.leadingAnchor),
            scrollView.trailingAnchor.constraint(equalTo: contentArea.trailingAnchor),
            scrollView.bottomAnchor.constraint(equalTo: contentArea.bottomAnchor),
        ])

        candidateContainer = FlippedView()
        scrollView.documentView = candidateContainer

        if style == .sequoia {
            let hv = MacishHighlightView()
            candidateContainer.addSubview(hv)
            rowHighlightView = hv
        }
    }

    // MARK: - Theme / Highlight Color

    private static func adjustedAccentColor(_ color: NSColor) -> NSColor {
        guard let srgb = color.usingColorSpace(.sRGB) else { return color }
        return NSColor(
            srgbRed: max(0, srgb.redComponent * 0.9417 - 0.0594),
            green: max(0, srgb.greenComponent * 0.9417 - 0.0594),
            blue: max(0, srgb.blueComponent * 0.9417 - 0.0594),
            alpha: srgb.alphaComponent
        )
    }

    @available(macOS 26, *)
    private func tahoeAdjustedColor(_ color: NSColor) -> NSColor {
        var resolved: NSColor?
        effectiveAppearance.performAsCurrentDrawingAppearance {
            guard let srgb = color.usingColorSpace(.sRGB),
                  let gray = color.usingColorSpace(.genericGamma22Gray) else { return }
            let L = gray.whiteComponent
            guard L > 0.599 else { resolved = srgb; return }
            let ratio = max(0.4726, 1 - 7.2 * pow(L - 0.599, 2.3))
            resolved = NSColor(
                srgbRed: srgb.redComponent * ratio,
                green: srgb.greenComponent * ratio,
                blue: srgb.blueComponent * ratio,
                alpha: srgb.alphaComponent
            )
        }
        return resolved ?? color
    }

    /// `color` as the panel's appearance resolves it. Item views hand the
    /// highlight to a layer as a `CGColor`, which would otherwise resolve a
    /// dynamic color under the system appearance rather than the client's.
    private func resolvedForPanel(_ color: NSColor) -> NSColor {
        var resolved = color
        effectiveAppearance.performAsCurrentDrawingAppearance {
            resolved = color.usingColorSpace(.sRGB) ?? color
        }
        return resolved
    }

    func syncTheme() {
        self.appearance = impl.clientAppearance

        if ThemeManager.shared.isMulticolor,
           let bundleID = impl.bundleIdentifier,
           let color = ThemeManager.shared.bundleAccentColor(bundleIdentifier: bundleID) {
            if #available(macOS 26, *) {
                highlightColor = tahoeAdjustedColor(color)
            } else {
                let resolved = resolvedForPanel(color)
                highlightColor = style == .sequoia ? Self.adjustedAccentColor(resolved) : resolved
            }
        } else {
            if #available(macOS 26, *) {
                highlightColor = tahoeAdjustedColor(.controlAccentColor)
            } else {
                highlightColor = resolvedForPanel(.selectedContentBackgroundColor)
            }
        }
        for item in allItemViews { syncPanelState(item) }
    }

    // MARK: - Positioning

    func show(near rect: NSRect) {
        self.level = NSWindow.Level(rawValue: Int(impl.clientWindowLevel) + 1)
        let concealed = impl.isConcealed
        let (topLeft, placement) = topLeftPoint(forWindowSize: frame.size, near: rect)
        let newOrigin = NSPoint(x: topLeft.x, y: topLeft.y - frame.height)
        let dx = newOrigin.x - frame.origin.x
        let dy = newOrigin.y - frame.origin.y
        let distanceSq = dx * dx + dy * dy

        let placementChanged = previousPlacement != nil && placement != previousPlacement

        let shouldAnimate: Bool
        if !isVisible || alphaValue == 0 || concealed {
            shouldAnimate = false
        } else if placementChanged {
            shouldAnimate = false
        } else {
            shouldAnimate = !isAnimating && distanceSq > 400
        }

        if shouldAnimate {
            // Snap to previous top-left before animating
            // (setContentSize keeps the origin, which shifts the top-left)
            if previousTopLeft != .zero {
                setFrameTopLeftPoint(previousTopLeft)
            }
            previousPlacement = placement
            previousTopLeft = topLeft
            let newFrame = NSRect(origin: newOrigin, size: frame.size)
            let move = FrameMove(target: newFrame)
            activeMove = move
            NSAnimationContext.runAnimationGroup({ context in
                context.duration = self.animationDuration
                context.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
                self.animator().setFrame(newFrame, display: true)
            }, completionHandler: { [weak self] in
                guard let self, self.activeMove === move else { return }
                self.activeMove = nil
            })
        } else {
            // A new anchor supersedes any in-flight frame animation. Ending
            // one can resize the window, so the anchor is placed for the size
            // it ends at.
            cancelFrameAnimation()
            let (finalTopLeft, finalPlacement) = topLeftPoint(forWindowSize: frame.size, near: rect)
            previousPlacement = finalPlacement
            previousTopLeft = finalTopLeft
            setFrameTopLeftPoint(finalTopLeft)
        }
        // Fully transparent, a concealed panel lets clicks through.
        alphaValue = concealed ? 0 : 1
        orderFrontRegardless()
    }

    func screen(containing rect: NSRect) -> NSScreen? {
        NSScreen.screens.first { $0.frame.contains(rect.origin) }
            ?? NSScreen.screens.max(by: { a, b in
                let aRect = a.frame.intersection(rect)
                let bRect = b.frame.intersection(rect)
                let aArea = aRect.isNull ? 0 : aRect.width * aRect.height
                let bArea = bRect.isNull ? 0 : bRect.width * bRect.height
                return aArea < bArea
            })
    }

    private func topLeftPoint(forWindowSize windowSize: NSSize, near rect: NSRect) -> (point: NSPoint, placement: WindowPlacement) {
        let screenRect = screen(containing: rect)?.visibleFrame ?? NSScreen.main?.visibleFrame ?? .zero
        let margin: CGFloat = 4.0
        var point = NSPoint(x: rect.minX, y: rect.minY - margin)
        var placement: WindowPlacement = .below

        if point.y - windowSize.height < screenRect.minY {
            let aboveY = rect.maxY + windowSize.height + margin
            if aboveY <= screenRect.maxY {
                point.y = aboveY
                placement = .above
            } else {
                // Can't fit below or above — position beside the composition area
                point.y = rect.maxY
                if point.y - windowSize.height < screenRect.minY {
                    point.y = screenRect.minY + windowSize.height
                }

                let leftX = impl.compositionStartX - windowSize.width - margin
                if leftX >= screenRect.minX {
                    point.x = leftX
                    placement = .left
                } else {
                    point.x = impl.compositionEndX + margin
                    placement = .right
                }
            }
        }

        if point.x + windowSize.width >= screenRect.maxX {
            point.x = screenRect.maxX - windowSize.width
        }
        if point.x < screenRect.minX {
            point.x = screenRect.minX
        }
        if point.y > screenRect.maxY {
            point.y = screenRect.maxY
        }

        return (point, placement)
    }

    func windowFrame(for contentSize: NSSize, reposition: Bool) -> NSRect {
        if reposition, lastShowNearRect != .zero {
            let (topLeft, _) = topLeftPoint(forWindowSize: contentSize, near: lastShowNearRect)
            return NSRect(
                x: topLeft.x,
                y: topLeft.y - contentSize.height,
                width: contentSize.width,
                height: contentSize.height
            )
        }
        // Mid-move, the window belongs where the move is headed.
        let currentFrame = activeMove?.target ?? frame
        let screenRect = screen(containing: lastShowNearRect)?.visibleFrame
            ?? NSScreen.main?.visibleFrame ?? .zero
        var newOrigin = NSPoint(
            x: currentFrame.origin.x,
            y: currentFrame.maxY - contentSize.height
        )
        if newOrigin.y < screenRect.minY {
            if lastShowNearRect != .zero {
                newOrigin.y = lastShowNearRect.maxY
            } else {
                newOrigin.y = screenRect.minY
            }
        }
        if newOrigin.x + contentSize.width > screenRect.maxX {
            newOrigin.x = screenRect.maxX - contentSize.width
        }
        return NSRect(origin: newOrigin, size: contentSize)
    }

    // MARK: - Frame Animation

    /// An animator-driven move from `show(near:)`. Its completion handler
    /// still runs after a cancel, so it checks it is still the active move
    /// before clearing anything.
    private final class FrameMove {
        let target: NSRect
        init(target: NSRect) { self.target = target }
    }

    private var activeMove: FrameMove?

    private var frameDisplayLink: CADisplayLink?
    private var frameAnimStart: CFTimeInterval = 0
    private var frameAnimFrom: NSRect = .zero
    private var frameAnimTo: NSRect = .zero

    func animateFrame(to targetFrame: NSRect) {
        stopFrameAnimation()
        cancelMove()
        previousTopLeft = NSPoint(x: targetFrame.minX, y: targetFrame.maxY)
        guard targetFrame != frame else {
            frameAnimationDidTick(t: 1)
            frameAnimationDidFinish()
            return
        }
        frameAnimFrom = frame
        frameAnimTo = targetFrame
        frameAnimStart = CACurrentMediaTime()
        let link = self.displayLink(target: self, selector: #selector(frameAnimTick))
        link.add(to: .main, forMode: .common)
        frameDisplayLink = link
    }

    func stopFrameAnimation() {
        frameDisplayLink?.invalidate()
        frameDisplayLink = nil
    }

    /// Ends whichever frame animation is running: a display-link one at its
    /// end state, so a transition is never left half done, and an animator
    /// move where it stands.
    func cancelFrameAnimation() {
        finishFrameAnimation()
        cancelMove()
    }

    /// Places the window outside an animation.
    func place(_ frame: NSRect) {
        setFrame(frame, display: true)
        previousTopLeft = NSPoint(x: frame.minX, y: frame.maxY)
    }

    /// An animator move keeps driving the frame past a plain `setFrame`;
    /// only a newer animation of the frame, here a zero-length one,
    /// replaces it. The window stays where the move left it, which is where
    /// the next animated `show(near:)` starts from.
    private func cancelMove() {
        guard activeMove != nil else { return }
        activeMove = nil
        previousTopLeft = NSPoint(x: frame.minX, y: frame.maxY)
        NSAnimationContext.runAnimationGroup { context in
            context.duration = 0
            self.animator().setFrame(self.frame, display: false)
        }
    }

    /// Evaluate the ease-in-out cubic bezier (0.42, 0, 0.58, 1) to match
    /// CAMediaTimingFunction(.easeInEaseOut) used by CABasicAnimation.
    private static func easeInOut(_ x: CGFloat) -> CGFloat {
        let x1: CGFloat = 0.42, x2: CGFloat = 0.58
        var t = x
        for _ in 0..<8 {
            let mt = 1 - t
            let xErr = 3 * mt * mt * t * x1 + 3 * mt * t * t * x2 + t * t * t - x
            if abs(xErr) < 1e-7 { break }
            let dx = 3 * mt * mt * x1 + 6 * mt * t * (x2 - x1) + 3 * t * t * (1 - x2)
            if abs(dx) < 1e-7 { break }
            t -= xErr / dx
        }
        return 3 * t * t - 2 * t * t * t
    }

    @objc private func frameAnimTick() {
        let elapsed = CACurrentMediaTime() - frameAnimStart
        advanceFrameAnimation(to: min(elapsed / animationDuration, 1.0))
    }

    /// Runs a display-link animation's last step now, end state and
    /// `frameAnimationDidFinish` included.
    private func finishFrameAnimation() {
        guard frameDisplayLink != nil else { return }
        advanceFrameAnimation(to: 1)
    }

    private func advanceFrameAnimation(to progress: CGFloat) {
        let t = Self.easeInOut(progress)

        let currentFrame = Self.interpolateRect(frameAnimFrom, frameAnimTo, t)
        setFrame(currentFrame, display: true)
        frameAnimationDidTick(t: t)

        if progress >= 1.0 {
            stopFrameAnimation()
            frameAnimationDidFinish()
        }
    }

    func frameAnimationDidTick(t: CGFloat) {}
    func frameAnimationDidFinish() {}

    static func interpolateRect(_ from: NSRect, _ to: NSRect, _ t: CGFloat) -> NSRect {
        NSRect(
            x: from.origin.x + (to.origin.x - from.origin.x) * t,
            y: from.origin.y + (to.origin.y - from.origin.y) * t,
            width: from.width + (to.width - from.width) * t,
            height: from.height + (to.height - from.height) * t
        )
    }

    // MARK: - Hide

    func hide() {
        cancelFrameAnimation()
        orderOut(nil)
    }

    // MARK: - Dragging

    override func mouseDown(with event: NSEvent) {
        dragOffset = event.locationInWindow
        dragStartScreen = NSEvent.mouseLocation
        didDrag = false
    }

    override func mouseDragged(with event: NSEvent) {
        let screenPoint = NSEvent.mouseLocation
        if !didDrag {
            let dx = screenPoint.x - dragStartScreen.x
            let dy = screenPoint.y - dragStartScreen.y
            guard dx * dx + dy * dy > 9 else { return }
            didDrag = true
        }
        let origin = NSPoint(x: screenPoint.x - dragOffset.x, y: screenPoint.y - dragOffset.y)
        place(NSRect(origin: origin, size: frame.size))
    }

    // MARK: - Commit

    func itemClicked(at index: Int, doubleClick: Bool) {
        // A press can outlive the panel's candidates: the panel was hidden
        // or swapped out before the release, and `impl.candidates` moved on.
        guard isVisible, index < displayCount, !isAnimating else { return }
        guard impl.rowsSelectable else { return }
        if doubleClick {
            confirm(candidateAt: index)
        } else {
            moveSelection(to: index)
        }
    }

    func commitSelectedCandidate() {
        guard hasSelection, selectedIndex < displayCount else { return }
        confirm(candidateAt: selectedIndex)
    }

    /// Commits the candidate under a page-relative index. False when that slot
    /// holds none — past the last candidate on a short page, or past
    /// `pageSize` — which leaves the keystroke for the engine.
    final func commitCandidate(at index: Int) -> Bool {
        guard let candidateIndex = pageRange.absoluteIndex(forPageIndex: index) else { return false }
        confirm(candidateAt: candidateIndex)
        return true
    }

    private func confirm(candidateAt index: Int) {
        let chosen = candidates[index]
        impl.candidateDelegate?.candidateConfirmed(chosen.text, absoluteIndex: index, raw: chosen)
    }

    func updateCandidates(_ candidates: [Candidate], initialIndex: Int = 0) {
        impl.candidates = candidates
        // Reset so the suspend case (initialIndex < 0) dedups in moveSelection
        // — a stale non-negative selectedIndex would make -1 fire spurious notify.
        impl.selectedIndex = -1
        buildCandidateLayout()
        let target = initialIndex < 0 ? -1
            : max(0, min(initialIndex, max(displayCount - 1, 0)))
        moveSelection(to: target, animated: false)
    }

    // MARK: - Selection

    // Order: state → visible → highlight → notify. ensureSelectionVisible
    // may switch page / expand / scroll, which moves which item views are
    // showable. updateItemHighlights must run after that so highlights
    // paint on the settled item set. notify dedups when index is unchanged
    // (transition / apply rebuild paths reuse this — they still want the
    // visual rerun but no spurious callback).
    func moveSelection(to newIndex: Int, animated: Bool = true) {
        let changed = (newIndex != impl.selectedIndex)
        impl.selectedIndex = newIndex
        ensureSelectionVisible(animated: animated)
        updateItemHighlights()
        if changed {
            impl.notifySelectionChanged()
        }
    }

    func updateItemHighlights() {
        for item in allItemViews {
            item.isHighlighted = item.absoluteIndex == selectedIndex
        }
    }

    // MARK: - Helpers

    func computeBaseMetrics() {
        baseColumnWidth = MacishCandidateItemView.baseWidth
        itemHeight = MacishCandidateItemView.itemHeight
    }

    func yForRow(_ rowIndex: Int) -> CGFloat {
        CGFloat(rowIndex) * (itemHeight + Self.separatorHeight)
    }

    /// The only way a panel builds its `pageRange`: a layout mid-rebuild can
    /// hand in anything, and the result must still index `candidates` safely.
    nonisolated static func clampedPageRange(start: Int, count: Int, displayCount: Int) -> Range<Int> {
        let lower = min(max(0, start), displayCount)
        return lower ..< min(lower + max(0, count), displayCount)
    }

    /// AppKit keeps inherited-property dependencies on `candidateContainer`
    /// for every subview it has ever hosted, deallocated ones included, so a
    /// fresh view per rebuild grows that table for the panel's lifetime.
    /// Reusing views bounds it by the most ever shown at once. Pooled views
    /// stay attached, hidden.
    private var reusableItemViews: [MacishCandidateItemView] = []

    /// A pooled or new item view, attached to `candidateContainer`.
    func dequeueItemView() -> MacishCandidateItemView {
        let item: MacishCandidateItemView
        if let recycled = reusableItemViews.popLast() {
            recycled.prepareForReuse()
            item = recycled
        } else {
            item = MacishCandidateItemView(style: style, isHorizontal: self is MacishHorizontalBasePanel)
            candidateContainer.addSubview(item, positioned: .above, relativeTo: rowHighlightView)
        }
        syncPanelState(item)
        return item
    }

    /// A rebuild's item views: the first `count` of `views` are reset where
    /// they stand, the rest go back to the pool, and the shortfall is
    /// dequeued.
    func reconcileItemViews(_ views: inout [MacishCandidateItemView], count: Int) {
        if views.count > count {
            recycleItemViews(views[count...])
            views.removeSubrange(count...)
        }
        for view in views { view.prepareForReuse() }
        while views.count < count { views.append(dequeueItemView()) }
    }

    func recycleItemViews(_ items: some Collection<MacishCandidateItemView>) {
        for item in items { item.isHidden = true }
        reusableItemViews.append(contentsOf: items)
    }

    private func syncPanelState(_ item: MacishCandidateItemView) {
        item.highlightColor = highlightColor
        item.digitLabelsShiftGated = configuration.indexLabelDigitsRequireShift
        item.shiftHeld = impl.shiftHeld
    }

    /// Separators outlive a rebuild for the same reason item views are reused.
    func hideSeparators(from index: Int = 0) {
        for separator in separatorViews.dropFirst(index) { separator.isHidden = true }
    }

    func ensureSeparators(count: Int, width: CGFloat) {
        while separatorViews.count < count {
            let sep = MacishSeparatorView()
            candidateContainer.addSubview(sep, positioned: .above, relativeTo: rowHighlightView)
            separatorViews.append(sep)
        }
        for i in 0..<count {
            separatorViews[i].frame = NSRect(
                x: 0, y: yForRow(i) + itemHeight,
                width: width, height: Self.separatorHeight)
            separatorViews[i].isHidden = false
            separatorViews[i].needsDisplay = true
        }
        hideSeparators(from: count)
    }

    func updateCorners() {
        let size = frame.size
        guard size.width > 0, size.height > 0 else { return }
        let radius: CGFloat = switch style {
        case .sequoia: Self.defaultCornerRadius
        case .tahoe: itemHeight / 2
        }
        backdrop.applyUniformCorners(size: size, radius: radius)
    }

    // MARK: - Subclass Override Points

    var allItemViews: [MacishCandidateItemView] { [] }
    func updateFontSize(_ fontSize: CGFloat) {
        MacishCandidateItemView.updateFontSize(fontSize)
    }
    /// `deferRender = true` skips the "rebuild on visible" branches in
    /// subclass overrides — used by combined `updateCandidates` to merge
    /// chrome change + candidate render into a single rebuild.
    func apply(_ configuration: CandidateWindowConfiguration, deferRender: Bool = false) {
        updateFontSize(configuration.fontSize)
        if deferRender {
            // deferRender skips buildCandidateLayout which would otherwise
            // recompute these — pre-set so the upcoming render sees fresh metrics.
            computeBaseMetrics()
        }
        self.configuration = configuration
        for item in allItemViews { syncPanelState(item) }
    }

    func refreshShiftHeld() {
        for item in allItemViews { syncPanelState(item) }
    }
    /// Shared tail for subclass `apply` overrides. `reposition` re-anchors
    /// the window for panels whose `buildCandidateLayout` doesn't do it
    /// internally.
    func rebuildOnConfigChange(reposition: Bool) {
        guard isVisible, !candidates.isEmpty else { return }
        buildCandidateLayout()
        moveSelection(to: impl?.selectedIndex ?? -1, animated: false)
        if reposition, lastShowNearRect != .zero {
            show(near: lastShowNearRect)
        }
    }
    func buildCandidateLayout() {}
    func handleNavigation(direction: NavigationDirection, wrapping: Bool) {}
    /// Which candidates the index labels address right now; see
    /// `CandidateWindow.pageRange`. Built through `clampedPageRange`.
    var pageRange: Range<Int> { 0..<0 }
    func ensureSelectionVisible(animated: Bool) {}
    func handleScrollerStyleChange() {}
}

// MARK: - MacishBackdrop

/// Type-erased wrapper for the candidate window background view.
/// Encapsulates the version-branching between NSVisualEffectView (macOS 14+)
/// and NSGlassEffectView (macOS 26+) so callers never see `if #available`.
struct MacishBackdrop {

    let view: NSView
    let contentArea: NSView

    fileprivate let uniformCorners: (NSSize, CGFloat) -> Void
    fileprivate let asymmetricCorners: (NSSize, CGFloat, CGFloat) -> Void

    func applyUniformCorners(size: NSSize, radius: CGFloat) {
        uniformCorners(size, radius)
    }

    func applyAsymmetricCorners(size: NSSize, leftRadius: CGFloat, rightRadius: CGFloat) {
        asymmetricCorners(size, leftRadius, rightRadius)
    }
}

extension MacishBackdrop {

    static func make() -> MacishBackdrop {
        if #available(macOS 26, *) {
            return makeGlass()
        }
        return makeVibrancy()
    }

    private static func makeVibrancy() -> MacishBackdrop {
        let v = VibrancyBackgroundView()
        return MacishBackdrop(
            view: v,
            contentArea: v,
            uniformCorners: { v.applyUniformCorners(size: $0, radius: $1) },
            asymmetricCorners: { v.applyAsymmetricCorners(size: $0, leftRadius: $1, rightRadius: $2) }
        )
    }

    @available(macOS 26, *)
    private static func makeGlass() -> MacishBackdrop {
        let v = GlassBackgroundView()
        return MacishBackdrop(
            view: v,
            contentArea: v.container,
            uniformCorners: { v.applyUniformCorners(size: $0, radius: $1) },
            asymmetricCorners: { v.applyAsymmetricCorners(size: $0, leftRadius: $1, rightRadius: $2) }
        )
    }
}

// MARK: - Corner Path

private func asymmetricCornerPath(
    size: NSSize, leftRadius: CGFloat, rightRadius: CGFloat
) -> CGPath {
    let rect = CGRect(origin: .zero, size: size)
    let lr = min(leftRadius, rect.height / 2)
    let rr = min(rightRadius, rect.height / 2)
    let path = CGMutablePath()
    path.move(to: CGPoint(x: lr, y: rect.maxY))
    path.addLine(to: CGPoint(x: rect.maxX - rr, y: rect.maxY))
    path.addArc(center: CGPoint(x: rect.maxX - rr, y: rect.maxY - rr),
                 radius: rr, startAngle: .pi / 2, endAngle: 0, clockwise: true)
    path.addLine(to: CGPoint(x: rect.maxX, y: rr))
    path.addArc(center: CGPoint(x: rect.maxX - rr, y: rr),
                 radius: rr, startAngle: 0, endAngle: -.pi / 2, clockwise: true)
    path.addLine(to: CGPoint(x: lr, y: 0))
    path.addArc(center: CGPoint(x: lr, y: lr),
                 radius: lr, startAngle: -.pi / 2, endAngle: -.pi, clockwise: true)
    path.addLine(to: CGPoint(x: 0, y: rect.maxY - lr))
    path.addArc(center: CGPoint(x: lr, y: rect.maxY - lr),
                 radius: lr, startAngle: .pi, endAngle: .pi / 2, clockwise: true)
    path.closeSubpath()
    return path
}

// MARK: - NSVisualEffectView (macOS 14+)

private class VibrancyBackgroundView: NSVisualEffectView {

    private var cachedSize: NSSize = .zero
    private var cachedLeft: CGFloat = -1
    private var cachedRight: CGFloat = -1

    override init(frame: NSRect) {
        super.init(frame: frame)
        material = .hudWindow
        state = .active
        blendingMode = .behindWindow
        wantsLayer = true
        layer?.masksToBounds = true
    }

    required init?(coder: NSCoder) { fatalError() }

    func applyUniformCorners(size: NSSize, radius: CGFloat) {
        applyAsymmetricCorners(size: size, leftRadius: radius, rightRadius: radius)
    }

    func applyAsymmetricCorners(size: NSSize, leftRadius: CGFloat, rightRadius: CGFloat) {
        guard size.width > 0, size.height > 0 else { return }
        if size == cachedSize, leftRadius == cachedLeft, rightRadius == cachedRight { return }
        cachedSize = size
        cachedLeft = leftRadius
        cachedRight = rightRadius
        let cgPath = asymmetricCornerPath(size: size, leftRadius: leftRadius, rightRadius: rightRadius)
        maskImage = NSImage(size: size, flipped: false) { rect in
            NSBezierPath(cgPath: cgPath).fill()
            return true
        }
    }
}

// MARK: - NSGlassEffectView (macOS 26+)

@available(macOS 26, *)
private class GlassBackgroundView: NSGlassEffectView {

    fileprivate let container = NSView()
    private var maskLayer: CAShapeLayer?

    override init(frame: NSRect) {
        super.init(frame: frame)
        style = .regular
        contentView = container
        // Prevent small-surface light/dark color scheme flipping (private API).
        if responds(to: Selector(("_adaptiveAppearance"))) {
            setValue(1, forKey: "_adaptiveAppearance")
        }
        wantsLayer = true
        layer?.masksToBounds = true
    }

    required init?(coder: NSCoder) { fatalError() }

    func applyUniformCorners(size: NSSize, radius: CGFloat) {
        layer?.mask = nil
        maskLayer = nil
        cornerRadius = radius
    }

    func applyAsymmetricCorners(size: NSSize, leftRadius: CGFloat, rightRadius: CGFloat) {
        guard size.width > 0, size.height > 0 else { return }
        cornerRadius = 0
        let shape = maskLayer ?? {
            let s = CAShapeLayer()
            layer?.mask = s
            maskLayer = s
            return s
        }()
        shape.frame = CGRect(origin: .zero, size: size)
        shape.path = asymmetricCornerPath(size: size, leftRadius: leftRadius, rightRadius: rightRadius)
    }
}
