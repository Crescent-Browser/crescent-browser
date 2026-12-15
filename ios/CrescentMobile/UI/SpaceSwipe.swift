import SwiftUI
import UIKit

/// A swipe left or right on the Spaces sheet goes to the next or the previous Space (owner, 2026-11-26).
///
/// It works on the parts of the sheet that are not tab rows: the empty part below the rows, the title and the bar along the bottom. A row
/// keeps its own swipes (Snooze, Unpin, Close), and a bar that scrolls sideways keeps its scroll, so the gesture ignores a touch that begins
/// on either. SwiftUI cannot say where a List's rows end, so this is a UIKit pan recogniser put on the sheet's own view, with a delegate that
/// looks at what was touched.
struct SpaceSwipe: UIViewRepresentable {
    /// `true` for a swipe to the left (the next Space, as the bar reads left to right), `false` for a swipe to the right.
    let onSwipe: (_ forward: Bool) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(onSwipe: onSwipe) }

    func makeUIView(context: Context) -> Probe {
        let probe = Probe()
        probe.isUserInteractionEnabled = false
        probe.coordinator = context.coordinator
        return probe
    }

    func updateUIView(_ probe: Probe, context: Context) { context.coordinator.onSwipe = onSwipe }

    static func dismantleUIView(_ probe: Probe, coordinator: Coordinator) { coordinator.detach() }

    /// Sits in the sheet's view tree only to find the view the recogniser belongs on, once it is in a window.
    final class Probe: UIView {
        weak var coordinator: Coordinator?
        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window != nil { coordinator?.attach(from: self) } else { coordinator?.detach() }
        }
    }

    @MainActor
    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var onSwipe: (Bool) -> Void
        private weak var host: UIView?
        private let pan = UIPanGestureRecognizer()

        /// How far a swipe goes, or how fast it is flicked, to count.
        nonisolated static let distance: CGFloat = 50, speed: CGFloat = 600
        /// How much more sideways than up or down it must go: a scroll or the sheet's own drag down is not a swipe.
        nonisolated static let slope: CGFloat = 1.5

        init(onSwipe: @escaping (Bool) -> Void) {
            self.onSwipe = onSwipe
            super.init()
            pan.addTarget(self, action: #selector(panned(_:)))
            pan.delegate = self
            pan.cancelsTouchesInView = false
        }

        /// The view of the controller that shows the sheet: everything the sheet draws is inside it, and nothing behind it.
        func attach(from probe: UIView) {
            var view: UIView? = probe
            while let current = view, !Self.isRoot(current) { view = current.superview }
            guard let root = view, root !== host else { return }
            detach()
            root.addGestureRecognizer(pan)
            host = root
        }

        /// Whether a view is the one a view controller shows: following what answers for it, a view controller comes before another view
        /// (SwiftUI's hosting view has a responder of its own in between).
        private static func isRoot(_ view: UIView) -> Bool {
            var responder = view.next
            while let current = responder, !(current is UIView) {
                if current is UIViewController { return true }
                responder = current.next
            }
            return false
        }

        func detach() {
            host?.removeGestureRecognizer(pan)
            host = nil
        }

        /// Whether a swipe that ended after moving `translation` (at `velocity`) goes to another Space, and which way: `true` is forward.
        nonisolated static func direction(translation: CGPoint, velocity: CGPoint) -> Bool? {
            guard abs(translation.x) > abs(translation.y) * slope else { return nil }
            guard abs(translation.x) >= distance || abs(velocity.x) >= speed else { return nil }
            return translation.x < 0
        }

        @objc private func panned(_ pan: UIPanGestureRecognizer) {
            guard pan.state == .ended else { return }
            let space = pan.view
            if let forward = Self.direction(translation: pan.translation(in: space), velocity: pan.velocity(in: space)) { onSwipe(forward) }
        }

        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            guard let pan = gestureRecognizer as? UIPanGestureRecognizer else { return true }
            let moved = pan.translation(in: pan.view)
            return abs(moved.x) > abs(moved.y) * Self.slope
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
            Self.accepts(touchOn: touch.view, below: host)
        }

        /// Whether a touch that began on `view` can start a swipe: not when it is on a row (the List is a collection view on iOS 16 and later,
        /// a table view before) or a button, or on something that scrolls sideways (the bar along the bottom once there are more Spaces than
        /// the width holds). `host` is the sheet's own view, where the search up from `view` ends.
        nonisolated static func accepts(touchOn view: UIView?, below host: UIView?) -> Bool {
            var view = view
            while let current = view, current !== host {
                if current is UICollectionViewCell || current is UITableViewCell || current is UIControl { return false }
                if let scroll = current as? UIScrollView, scroll.contentSize.width > scroll.bounds.width + 1 { return false }
                view = current.superview
            }
            return true
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                               shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
    }
}

/// The slide between two Spaces in the Spaces sheet: the Space on screen goes out toward the Space it came from and the next comes in from
/// the other side, which way depending on the swipe or tap that caused it (forward is toward the Space on the right in the bar).
struct SpaceSlide: Transition {
    /// Shared between the view that makes the change and this transition, so the change can set it just before it happens.
    final class Direction { var forward = true }
    let direction: Direction

    func body(content: Content, phase: TransitionPhase) -> some View {
        let forward = direction.forward
        return content
            .visualEffect { view, proxy in
                let width = proxy.size.width
                switch phase {
                case .identity: return view.offset(x: 0)
                case .willAppear: return view.offset(x: forward ? width : -width)
                case .didDisappear: return view.offset(x: forward ? -width : width)
                }
            }
            .opacity(phase.isIdentity ? 1 : 0)
    }
}
