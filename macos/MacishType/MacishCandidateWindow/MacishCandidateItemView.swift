import Cocoa

class MacishCandidateItemView: NSView {
    /// Reference values at candidateFontSize=16; runtime metrics scale linearly.
    private struct Base16Metrics {
        static let candidateFontSize: CGFloat = 16
        static let indexFontSize: CGFloat = 8
        static let annotationFontSize: CGFloat = 12
        static let leadingPadding: CGFloat = 4
        static let indexCandidateGap: CGFloat = 2
        static let candidateAnnotationGap: CGFloat = 11
        static let horizontalAnnotationGap: CGFloat = 9
        static let defaultTrailingPadding: CGFloat = 9
        static let horizontalAnnotationTrailingPadding: CGFloat = 8
        static let verticalPadding: CGFloat = 12
    }

    static private(set) var candidateFontSize: CGFloat = Base16Metrics.candidateFontSize
    private static var indexFontSize: CGFloat = Base16Metrics.indexFontSize
    private static var annotationFontSize: CGFloat = Base16Metrics.annotationFontSize
    private static var indexColumnEnabled: Bool = true
    static var indexWidth: CGFloat {
        indexColumnEnabled ? indexFontSize + 2 : 0
    }
    // Tied to the indexWidth-slot center math — raising this without
    // re-checking digit positions across fontSizes will shift the column.
    static private(set) var leadingPadding: CGFloat = Base16Metrics.leadingPadding
    private static var indexCandidateGap: CGFloat = Base16Metrics.indexCandidateGap
    static private(set) var candidateAnnotationGap: CGFloat = Base16Metrics.candidateAnnotationGap
    static private(set) var defaultTrailingPadding: CGFloat = Base16Metrics.defaultTrailingPadding
    private static var horizontalAnnotationGap: CGFloat = Base16Metrics.horizontalAnnotationGap
    private static var horizontalAnnotationTrailingPadding: CGFloat = Base16Metrics.horizontalAnnotationTrailingPadding
    private static var verticalPadding: CGFloat = Base16Metrics.verticalPadding

    static func updateFontSize(_ size: CGFloat) {
        guard size != candidateFontSize else { return }
        let scale = size / Base16Metrics.candidateFontSize
        candidateFontSize = size
        indexFontSize = round(Base16Metrics.indexFontSize * scale)
        annotationFontSize = round(Base16Metrics.annotationFontSize * scale)
        leadingPadding = round(Base16Metrics.leadingPadding * scale)
        indexCandidateGap = round(Base16Metrics.indexCandidateGap * scale)
        candidateAnnotationGap = round(Base16Metrics.candidateAnnotationGap * scale)
        defaultTrailingPadding = round(Base16Metrics.defaultTrailingPadding * scale)
        horizontalAnnotationGap = round(Base16Metrics.horizontalAnnotationGap * scale)
        horizontalAnnotationTrailingPadding = round(Base16Metrics.horizontalAnnotationTrailingPadding * scale)
        verticalPadding = round(Base16Metrics.verticalPadding * scale)
        templateView = nil
        cachedBaseCandidateColumnWidth = nil
    }

    /// Toggle the index-column slot. Per-position label content is
    /// rendered independently — pass a blank label to keep the slot empty.
    static func configureIndexColumn(enabled: Bool) {
        guard enabled != indexColumnEnabled else { return }
        indexColumnEnabled = enabled
        templateView = nil
    }

    let style: CandidateWindow.Style
    private let isHorizontal: Bool
    private var contentInset: CGFloat { style == .tahoe ? 2 : 0 }
    private var highlightView: NSView?

    let indexLabel = NSTextField(labelWithString: "")
    let candidateLabel = NSTextField(labelWithString: "")
    let annotationLabel = NSTextField(labelWithString: "")
    var absoluteIndex: Int = 0

    var isHighlighted: Bool = false {
        didSet {
            guard isHighlighted != oldValue else { return }
            updateAppearance()
        }
    }

    var highlightColor: NSColor = .selectedContentBackgroundColor {
        didSet {
            guard highlightColor != oldValue else { return }
            updateAppearance()
        }
    }

    var digitLabelsShiftGated = false {
        didSet {
            guard digitLabelsShiftGated != oldValue else { return }
            updateAppearance()
        }
    }

    var shiftHeld = false {
        didSet {
            guard shiftHeld != oldValue else { return }
            updateAppearance()
        }
    }

    var showIndex: Bool = true {
        didSet {
            guard showIndex != oldValue else { return }
            indexLabel.alphaValue = showIndex ? 1 : 0
        }
    }

    var trailingInset: CGFloat = defaultTrailingPadding {
        didSet {
            guard trailingInset != oldValue else { return }
            trailingConstraint.constant = -trailingInset
        }
    }

    private var trailingConstraint: NSLayoutConstraint!
    private var leadingConstraint: NSLayoutConstraint!
    private var minHeightConstraint: NSLayoutConstraint!
    private var indexLabelWidthConstraint: NSLayoutConstraint!
    private var indexCandidateGapConstraint: NSLayoutConstraint!
    private var candidateAnnotationGapConstraint: NSLayoutConstraint!
    /// candidate label minimum width. constant = max(candidateFontSize, columnWidth).
    /// columnWidth = 0 falls back to candidateFontSize (pre-annotation behavior).
    /// columnWidth > 0 enforces vertical mode column alignment across rows.
    private var candidateMinWidthConstraint: NSLayoutConstraint!
    /// Active when annotation is empty — forces annotation slot to zero
    /// width so any baseline padding NSTextField reserves doesn't leak
    /// into the row layout (would shift trailing edge a few pt right).
    private var annotationZeroWidthConstraint: NSLayoutConstraint!

    /// When the index column is disabled, gap collapses to keep left/right
    /// padding symmetric within the highlight.
    static var effectiveGap: CGFloat {
        indexColumnEnabled ? indexCandidateGap : max(0, defaultTrailingPadding - leadingPadding)
    }

    init(style: CandidateWindow.Style = .sequoia, isHorizontal: Bool) {
        self.style = style
        self.isHorizontal = isHorizontal
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = true
        wantsLayer = true

        if style == .tahoe {
            let v = NSView()
            v.wantsLayer = true
            addSubview(v)
            highlightView = v
        }

        indexLabel.translatesAutoresizingMaskIntoConstraints = false
        indexLabel.alignment = .center

        candidateLabel.lineBreakMode = .byTruncatingTail
        candidateLabel.translatesAutoresizingMaskIntoConstraints = false
        candidateLabel.setContentHuggingPriority(.required, for: .horizontal)

        annotationLabel.lineBreakMode = .byTruncatingTail
        annotationLabel.translatesAutoresizingMaskIntoConstraints = false

        addSubview(indexLabel)
        addSubview(candidateLabel)
        addSubview(annotationLabel)

        trailingConstraint = annotationLabel.trailingAnchor.constraint(
            lessThanOrEqualTo: trailingAnchor, constant: -Self.defaultTrailingPadding)
        leadingConstraint = indexLabel.leadingAnchor.constraint(equalTo: leadingAnchor)
        minHeightConstraint = heightAnchor.constraint(greaterThanOrEqualToConstant: 0)
        indexLabelWidthConstraint = indexLabel.widthAnchor.constraint(equalToConstant: 0)
        indexCandidateGapConstraint = candidateLabel.leadingAnchor.constraint(equalTo: indexLabel.trailingAnchor)
        candidateAnnotationGapConstraint = annotationLabel.leadingAnchor.constraint(
            equalTo: candidateLabel.trailingAnchor, constant: 0)
        annotationZeroWidthConstraint = annotationLabel.widthAnchor.constraint(equalToConstant: 0)
        annotationZeroWidthConstraint.priority = .defaultHigh
        annotationZeroWidthConstraint.isActive = true
        candidateMinWidthConstraint = candidateLabel.widthAnchor.constraint(
            greaterThanOrEqualToConstant: Self.candidateFontSize)

        NSLayoutConstraint.activate([
            leadingConstraint,
            indexLabel.centerYAnchor.constraint(equalTo: centerYAnchor),
            indexLabelWidthConstraint,
            indexCandidateGapConstraint,
            candidateLabel.centerYAnchor.constraint(equalTo: centerYAnchor),
            candidateAnnotationGapConstraint,
            annotationLabel.centerYAnchor.constraint(equalTo: candidateLabel.centerYAnchor),
            trailingConstraint,
            candidateMinWidthConstraint,
            minHeightConstraint,
        ])
        syncStaticMetrics()
        updateAppearance()
    }

    /// Static metrics are taken as they stand now rather than when the view
    /// was built.
    override func prepareForReuse() {
        super.prepareForReuse()
        isHighlighted = false
        showIndex = true
        isPressed = false
        trailingInset = Self.defaultTrailingPadding
        setCandidateColumnWidth(0)
        syncStaticMetrics()
    }

    /// The static metrics follow the font size and the index column. A view
    /// takes them when built and again when recycled; every other path can
    /// assume they are current.
    private func syncStaticMetrics() {
        let constants: [(NSLayoutConstraint, CGFloat)] = [
            (leadingConstraint, Self.leadingPadding),
            (indexLabelWidthConstraint, Self.indexWidth),
            (indexCandidateGapConstraint, Self.effectiveGap),
            (minHeightConstraint, Self.itemHeight),
        ]
        for (constraint, constant) in constants where constraint.constant != constant {
            constraint.constant = constant
        }
        let fonts: [(NSTextField, CGFloat)] = [
            (indexLabel, Self.indexFontSize),
            (candidateLabel, Self.candidateFontSize),
            (annotationLabel, Self.annotationFontSize),
        ]
        for (label, size) in fonts where label.font?.pointSize != size {
            label.font = .systemFont(ofSize: size)
        }
    }

    /// Vertical panel calls this to align all rows' candidate labels to the
    /// same column width (= max candidate intrinsic width across visible
    /// candidates). Width = 0 falls back to the candidateFontSize floor,
    /// matching pre-annotation behavior. State-change guard avoids unnecessary
    /// constraint mutation when called repeatedly with the same value.
    func setCandidateColumnWidth(_ width: CGFloat) {
        let newConstant = max(Self.candidateFontSize, width)
        guard candidateMinWidthConstraint.constant != newConstant else { return }
        candidateMinWidthConstraint.constant = newConstant
        invalidateIntrinsicContentSize()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError() }

    override var intrinsicContentSize: NSSize {
        let candidateWidth = max(
            ceil(candidateLabel.intrinsicContentSize.width),
            candidateMinWidthConstraint.constant
        )
        let hasAnnotation = !annotationLabel.stringValue.isEmpty
        let annotationWidth = hasAnnotation ? ceil(annotationLabel.intrinsicContentSize.width) : 0
        let w = Self.leadingPadding + Self.indexWidth + Self.effectiveGap + candidateWidth
            + candidateAnnotationGapConstraint.constant + annotationWidth + trailingInset
        let h = Self.itemHeight
        return NSSize(width: ceil(w), height: h)
    }

    func configure(label: String, candidate: Candidate) {
        indexLabel.stringValue = label
        candidateLabel.stringValue = candidate.text

        // annotation already normalized by Candidate.init: "" → nil
        let willHaveAnnotation = candidate.annotation != nil
        annotationLabel.stringValue = candidate.annotation ?? ""
        let annotationGap = isHorizontal ? Self.horizontalAnnotationGap : Self.candidateAnnotationGap
        candidateAnnotationGapConstraint.constant = willHaveAnnotation ? annotationGap : 0
        // Vertical rows take theirs from the panel, which knows the scroller.
        if isHorizontal {
            trailingInset = willHaveAnnotation
                ? Self.horizontalAnnotationTrailingPadding : Self.defaultTrailingPadding
        }
        let shouldZeroAnnotation = !willHaveAnnotation
        if annotationZeroWidthConstraint.isActive != shouldZeroAnnotation {
            annotationZeroWidthConstraint.isActive = shouldZeroAnnotation
        }

        // Digit-ness rides the label, so gating must follow a label change.
        if digitLabelsShiftGated { updateAppearance() }

        invalidateIntrinsicContentSize()
    }

    static var itemHeight: CGFloat { candidateFontSize + verticalPadding }
    static var baseWidth: CGFloat { leadingPadding + indexWidth + effectiveGap + baseCandidateColumnWidth + defaultTrailingPadding }

    /// Measured width of one full-width glyph. A full-width advance can round up
    /// past `candidateFontSize` on some macOS versions; measuring keeps `baseWidth`
    /// aligned with `measureWidth` so the packing budget doesn't drop a column.
    /// Cached; invalidated with the template view on font-size change.
    static var baseCandidateColumnWidth: CGFloat {
        if let cached = cachedBaseCandidateColumnWidth { return cached }
        let measured = max(candidateFontSize, measureCandidateLabelWidth("永"))
        cachedBaseCandidateColumnWidth = measured
        return measured
    }

    private static var cachedBaseCandidateColumnWidth: CGFloat?

    private static var templateView: MacishCandidateItemView?

    private static var sharedTemplateView: MacishCandidateItemView {
        if let view = templateView { return view }
        let view = MacishCandidateItemView(isHorizontal: true)
        templateView = view
        return view
    }

    /// Width of a horizontal cell.
    /// Label is irrelevant to width: `Self.indexWidth` is a hard-equality
    /// constraint that fixes the index slot regardless of label content.
    static func measureWidth(_ candidate: Candidate) -> CGFloat {
        let view = sharedTemplateView
        view.configure(label: "", candidate: candidate)
        return ceil(view.fittingSize.width)
    }

    /// Single-label width measurement via NSTextField intrinsic. Same source
    /// as Auto Layout reads at runtime, ensuring panel-level measurements
    /// align with what the constraint solver will produce. Used by vertical
    /// panel for column alignment instead of full row fittingSize.
    static func measureCandidateLabelWidth(_ text: String) -> CGFloat {
        let view = sharedTemplateView
        view.candidateLabel.stringValue = text
        return ceil(view.candidateLabel.intrinsicContentSize.width)
    }

    static func measureAnnotationLabelWidth(_ text: String) -> CGFloat {
        let view = sharedTemplateView
        view.annotationLabel.stringValue = text
        return ceil(view.annotationLabel.intrinsicContentSize.width)
    }

    /// A press that began on this view before it was rebound must not land
    /// on whatever candidate it shows now; one that ends while the view is
    /// hidden, pooled ones included, lands on nothing.
    private var isPressed = false

    override func mouseDown(with event: NSEvent) {
        isPressed = true
        super.mouseDown(with: event)
    }

    override func mouseUp(with event: NSEvent) {
        defer { isPressed = false }
        guard isPressed, !isHidden,
              let clickable = window as? CandidateItemClickable, !clickable.didDrag else { return }
        clickable.itemClicked(at: absoluteIndex, doubleClick: event.clickCount >= 2)
    }

    override func layout() {
        super.layout()
        if let hv = highlightView, isHighlighted {
            let insetRect = bounds.insetBy(dx: contentInset, dy: contentInset)
            hv.frame = insetRect
            hv.layer?.cornerRadius = insetRect.height / 2
        }
    }

    private func updateAppearance() {
        // In a shift-gated window each label selects under exactly one
        // Shift state — digits with Shift held, other characters without.
        // The half that can't select right now dims.
        let isDigitLabel = indexLabel.stringValue.first?.isDigitIndexLabel == true
        let gatedInactive = digitLabelsShiftGated && isDigitLabel != shiftHeld
        if isHighlighted {
            indexLabel.textColor = gatedInactive ? NSColor.white.withAlphaComponent(0.25) : .white
            candidateLabel.textColor = .white
            annotationLabel.textColor = .white
            if let hv = highlightView {
                layer?.backgroundColor = nil
                hv.layer?.backgroundColor = highlightColor.cgColor
                hv.isHidden = false
                // `layout()` sizes the pill; the frame may not be final yet.
                needsLayout = true
            } else {
                layer?.backgroundColor = highlightColor.cgColor
            }
        } else {
            indexLabel.textColor = gatedInactive
                ? .quaternaryLabelColor
                : (digitLabelsShiftGated && isDigitLabel ? .labelColor : .secondaryLabelColor)
            candidateLabel.textColor = .labelColor
            annotationLabel.textColor = .secondaryLabelColor
            if let hv = highlightView {
                hv.isHidden = true
            } else {
                layer?.backgroundColor = nil
            }
        }
    }
}
