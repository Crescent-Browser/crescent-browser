import SwiftUI
import UIKit

/// The system's side column on the folding iPhone Duo, measured in a view's own coordinates: which side it is on, how wide, and the span of it that is free of the
/// camera's reserved area (the clock and the Dynamic Island, at one end of the column, which end depending on how the phone is turned) and of the home indicator.
/// The browser's rail and the screens that cover it (the tab switcher, onboarding) stand their controls in that span.
struct SideColumn: Equatable {
    /// Leading or trailing (the constraints are too, so a right-to-left layout mirrors them).
    var edge: AdaptiveLayout.BarEdge
    /// The column's physical side.
    var onLeft: Bool
    var width: CGFloat
    /// Where controls may stand, top to bottom, in the view's coordinates.
    var top: CGFloat
    var bottom: CGFloat
    /// The camera's reserved area is at the top of the column (otherwise at its bottom): controls gather at the other end, away from the Dynamic Island, which
    /// grows with a Live Activity, and nearest the thumb when the phone is held upright.
    var cameraAtTop: Bool

    var height: CGFloat { max(0, bottom - top) }

    /// The column as the browser last measured it: the screens that cover the browser start from it, so a button that belongs in the column is never drawn for
    /// one frame where it would be without one.
    @MainActor static var lastKnown: SideColumn?

    /// The controls stand together, `margin` clear of the end of the column away from the camera. This is the top of a group `height` tall, in the column's own
    /// coordinates (the same as `top` and `bottom`, which the caller subtracts any safe-area offset from).
    func groupTop(height: CGFloat, margin: CGFloat = 24) -> CGFloat {
        cameraAtTop ? bottom - 8 - margin - height : top + 8 + margin
    }

    /// The column in `view`, or nil where there is none (`edge` is the system's `verticalBarEdge`).
    @MainActor static func measure(in view: UIView, edge: AdaptiveLayout.BarEdge) -> SideColumn? {
        guard edge != .none else { return nil }
        let leftToRight = view.effectiveUserInterfaceLayoutDirection == .leftToRight
        let onLeft = (edge == .leading) == leftToRight
        let inset = onLeft ? view.safeAreaInsets.left : view.safeAreaInsets.right
        let width = inset >= 40 ? inset : AdaptiveLayout.railWidth
        var top = view.safeAreaInsets.top
        var bottom = view.bounds.height - view.safeAreaInsets.bottom
        var cameraFound = false
        var cameraAtTop = true
        if #available(iOS 27.1, *) {
            let edgeX = onLeft ? 0 : view.bounds.width
            let region = view.reservedRegions(kind: .occlusion)
                .filter { $0.isActive && $0.frame.width >= 40 && (abs($0.frame.minX - edgeX) < 2 || abs($0.frame.maxX - edgeX) < 2) }
                .max { $0.frame.height < $1.frame.height }
            if let region {
                cameraFound = true
                if region.frame.midY < view.bounds.midY { top = max(top, region.frame.maxY) } else { bottom = min(bottom, region.frame.minY); cameraAtTop = false }
            }
        }
        if !cameraFound { top += 12 }            // (no area reported: a little room under whatever the system keeps at the top)
        return SideColumn(edge: edge, onLeft: onLeft, width: width, top: top, bottom: bottom, cameraAtTop: cameraAtTop)
    }

    /// The edge the system keeps its toolbars on in this trait collection (nothing anywhere else, and on every system before iOS 27.1).
    static func barEdge(of traits: UITraitCollection) -> AdaptiveLayout.BarEdge {
        if #available(iOS 27.1, *) {
            switch traits.verticalBarEdge {
            case .leading: return .leading
            case .trailing: return .trailing
            default: return .none
            }
        }
        return .none
    }
}

/// The band along the top of a window whose system keeps its clock and sensors in one corner (the unfolded iPhone Duo upright: an 82 pt band, of which only a
/// 144 x 82 pt corner is reserved). The page runs up into the band as it scrolls, under a soft blur that keeps the clock readable, and begins below it at rest, so that
/// nothing of the page's own is under the sensor.
enum TopBand {
    /// The band's height, or 0 where there is none: the reserved region must touch the top edge and one side (a corner: not the middle, which is a Dynamic Island, nor a
    /// region floating in the window), be tall enough to be more than a status bar, take no more than half the width (a side column is the rail's), and be a band and not a
    /// side: no taller than a fifth of the window and 150 pt. (An iPad turned on its side reports its status bar as a strip down the left edge, as tall as the window: that
    /// is the system's own safe area, not a band, and taking it for one left the page no room at all.)
    static func height(occlusions: [CGRect], safeTop: CGFloat, width: CGFloat, windowHeight: CGFloat) -> CGFloat {
        let tallest = min(150, windowHeight / 5)
        let corner = occlusions.filter {
            $0.minY < 2 && $0.height >= 30 && $0.height <= tallest && $0.width < width / 2
                && ($0.minX >= width / 2 || $0.maxX <= width / 2) && ($0.minX < 2 || $0.maxX > width - 2)
        }
        guard let band = corner.max(by: { $0.height < $1.height }) else { return 0 }
        return max(safeTop, band.maxY)
    }

    /// The band of `view` (a window with no side column), or 0.
    @MainActor static func measure(in view: UIView) -> CGFloat {
        guard #available(iOS 27.1, *) else { return 0 }
        let regions = view.reservedRegions(kind: .occlusion).filter(\.isActive).map(\.frame)
        return height(occlusions: regions, safeTop: view.safeAreaInsets.top, width: view.bounds.width, windowHeight: view.bounds.height)
    }
}

/// A soft blur over the top band: strongest at the screen's edge, gone where the page begins. The page scrolls up under it.
final class TopBandBlur: UIVisualEffectView {
    private let fade = CAGradientLayer()

    init() {
        super.init(effect: UIBlurEffect(style: .systemChromeMaterial))
        isUserInteractionEnabled = false
        accessibilityIdentifier = "topBandBlur"
        fade.colors = [UIColor.black.cgColor, UIColor.black.withAlphaComponent(0.85).cgColor, UIColor.clear.cgColor]
        fade.locations = [0, 0.55, 1]
        layer.mask = fade
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func layoutSubviews() {
        super.layoutSubviews()
        fade.frame = bounds
    }
}

/// Tells a SwiftUI screen about the side column under it: put it in a `.background` of a view that covers the whole window. A screen that covers the browser
/// (the tab switcher, onboarding) is laid out by SwiftUI, which does not know the system's column; this asks UIKit.
struct SideColumnReader: UIViewRepresentable {
    @Binding var column: SideColumn?

    func makeUIView(context: Context) -> Reader {
        let view = Reader()
        view.onChange = { new in if new != column { column = new } }
        return view
    }

    func updateUIView(_ view: Reader, context: Context) {
        view.onChange = { new in if new != column { column = new } }
        view.report()
    }

    final class Reader: UIView {
        var onChange: ((SideColumn?) -> Void)?
        private var last: SideColumn?
        private var reported = false

        override init(frame: CGRect) {
            super.init(frame: frame)
            isUserInteractionEnabled = false
            isAccessibilityElement = false
            if #available(iOS 27.1, *) {
                registerForTraitChanges(UITraitCollection.systemTraitsAffectingVerticalBarEdge) { (view: Reader, _) in view.report() }
            }
        }
        required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

        override func didMoveToWindow() { super.didMoveToWindow(); report() }
        override func layoutSubviews() { super.layoutSubviews(); report() }
        override func safeAreaInsetsDidChange() { super.safeAreaInsetsDidChange(); report() }

        func report() {
            guard window != nil, bounds.width > 0 else { return }
            let now = SideColumn.measure(in: self, edge: SideColumn.barEdge(of: traitCollection))
            guard !reported || now != last else { return }
            reported = true
            last = now
            DispatchQueue.main.async { [onChange] in onChange?(now) }
        }
    }
}
