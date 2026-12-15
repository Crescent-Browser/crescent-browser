import UIKit
import WebKit

/// Lays out one page, or on a wide window up to four pages side by side (a
/// split). Web views are only added and removed from the hierarchy, never
/// recreated, so showing a page again does not reload it.
final class PaneContainerView: UIView {
    private var webViews: [WKWebView] = []
    private var ratios: [Double] = [1]
    private var focusIndex = 0
    private var onFocus: ((Int) -> Void)?
    private let dividers = (0..<3).map { _ in UIView() }
    private let focusRing = UIView()

    override init(frame: CGRect) {
        super.init(frame: frame)
        accessibilityIdentifier = "paneContainer"
        clipsToBounds = true
        for divider in dividers {
            divider.backgroundColor = UIColor.separator
            addSubview(divider)
        }
        focusRing.isUserInteractionEnabled = false
        focusRing.layer.borderWidth = 2
        focusRing.layer.cornerRadius = 6
        focusRing.layer.borderColor = UIColor.tintColor.withAlphaComponent(0.6).cgColor
        addSubview(focusRing)
        let tap = UITapGestureRecognizer(target: self, action: #selector(tapped(_:)))
        tap.cancelsTouchesInView = false
        tap.delegate = self
        addGestureRecognizer(tap)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func show(webViews newViews: [WKWebView], ratios newRatios: [Double], focusIndex: Int, onFocus: @escaping (Int) -> Void) {
        for view in webViews where !newViews.contains(where: { $0 === view }) { view.removeFromSuperview() }
        for view in newViews where view.superview !== self {
            view.removeFromSuperview()
            insertSubview(view, at: 0)
        }
        webViews = newViews
        ratios = newRatios.isEmpty ? [1] : newRatios
        self.focusIndex = focusIndex
        self.onFocus = onFocus
        setNeedsLayout()
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let count = max(webViews.count, 1)
        let gap: CGFloat = webViews.count > 1 ? 1 : 0
        let usable = bounds.width - gap * CGFloat(count - 1)
        var x: CGFloat = 0
        var focusFrame = CGRect.zero
        for (index, view) in webViews.enumerated() {
            let ratio = index < ratios.count ? ratios[index] : 1 / Double(count)
            let width = (usable * CGFloat(ratio)).rounded()
            let frame = CGRect(x: x, y: 0, width: index == webViews.count - 1 ? bounds.width - x : width, height: bounds.height)
            view.frame = frame
            if index == focusIndex { focusFrame = frame }
            if index < dividers.count {
                dividers[index].frame = CGRect(x: frame.maxX, y: 0, width: gap, height: bounds.height)
                dividers[index].isHidden = index >= webViews.count - 1
            }
            x = frame.maxX + gap
        }
        for index in max(webViews.count - 1, 0)..<dividers.count { dividers[index].isHidden = true }
        focusRing.isHidden = webViews.count < 2
        focusRing.frame = focusFrame.insetBy(dx: 1, dy: 1)
        bringSubviewToFront(focusRing)
    }

    @objc private func tapped(_ gesture: UITapGestureRecognizer) {
        guard webViews.count > 1 else { return }
        let point = gesture.location(in: self)
        if let index = webViews.firstIndex(where: { $0.frame.contains(point) }), index != focusIndex {
            focusIndex = index          // keep the ring and later taps in step with the window
            setNeedsLayout()
            onFocus?(index)
        }
    }
}

extension PaneContainerView: UIGestureRecognizerDelegate {
    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
}

/// A thin line above the bar that fills as a page loads.
final class ProgressLineView: UIView {
    private let fill = CAGradientLayer()
    private var progress = 1.0

    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        accessibilityIdentifier = "progressLine"
        fill.startPoint = CGPoint(x: 0, y: 0.5)
        fill.endPoint = CGPoint(x: 1, y: 0.5)
        layer.addSublayer(fill)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func set(progress: Double, theme: SpaceTheme) {
        self.progress = progress
        fill.colors = [UIColor(hex: theme.a).cgColor, UIColor(hex: theme.b).cgColor]
        alpha = progress >= 1 ? 0 : 1
        setNeedsLayout()
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        fill.frame = CGRect(x: 0, y: 0, width: bounds.width * progress, height: bounds.height)
    }
}
