import SwiftUI
import UIKit

/// The Spaces sidebar as a drawer that slides over the page, for a window with room for a page but not for a sidebar beside it (`AdaptiveLayout.hasDrawer`:
/// an iPad mini upright, the unfolded iPhone Duo upright, an iPad's two-thirds window). The page keeps its full width; the drawer is the same sidebar an
/// iPad keeps open beside the page, so it has the tabs of the day, not only the Spaces.
///
/// One drawer is one opening: it is made when the sidebar is asked for and goes when it has closed. It closes on a tap outside it, a swipe towards the edge
/// it came from, Esc, the sidebar button or ⌘⇧L again, "Done" in its bar, VoiceOver's escape gesture, and when a tab is chosen.
@MainActor
final class SidebarDrawer {
    static let width = AdaptiveLayout.sidebarWidth
    private static let cornerRadius: CGFloat = 22

    /// True from `open` until the drawer begins to close.
    private(set) var isOpen = false
    /// Called once the drawer has gone (not when it begins to close).
    var onClosed: ((SidebarDrawer) -> Void)?

    private weak var parent: UIViewController?
    private let shell = DrawerShell()
    private let scrim = UIControl()
    private let panel = DrawerPanel()
    private var host: UIHostingController<SidebarView>?
    private var panelLeading: NSLayoutConstraint?
    private var focusObserver: NSObjectProtocol?

    init(parent: UIViewController) {
        self.parent = parent
    }

    /// Slides the drawer in over the parent's view. `sidebar` is given the closure that closes it (the sidebar's "Done").
    func open(sidebar: (@escaping () -> Void) -> SidebarView) {
        guard !isOpen, let parent, let container = parent.view else { return }
        isOpen = true
        let host = UIHostingController(rootView: sidebar { [weak self] in self?.close() })
        self.host = host
        let rtl = container.effectiveUserInterfaceLayoutDirection == .rightToLeft

        shell.translatesAutoresizingMaskIntoConstraints = false
        shell.accessibilityIdentifier = "sidebarDrawerShell"
        shell.accessibilityViewIsModal = true                 // VoiceOver keeps to the veil and the drawer while they are up: the page, the bar and the toasts are not reached
        shell.onEscape = { [weak self] in self?.close() }
        container.addSubview(shell)
        NSLayoutConstraint.activate([
            shell.topAnchor.constraint(equalTo: container.topAnchor), shell.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            shell.leadingAnchor.constraint(equalTo: container.leadingAnchor), shell.trailingAnchor.constraint(equalTo: container.trailingAnchor),
        ])

        // what is left of the page: a veil that closes the drawer
        scrim.translatesAutoresizingMaskIntoConstraints = false
        scrim.backgroundColor = UIColor.black.withAlphaComponent(0.38)
        scrim.alpha = 0
        scrim.isAccessibilityElement = true
        scrim.accessibilityLabel = "Close Sidebar"
        scrim.accessibilityTraits = .button
        scrim.accessibilityIdentifier = "drawerScrim"
        scrim.addAction(UIAction { [weak self] _ in self?.close() }, for: .touchUpInside)
        shell.addSubview(scrim)
        NSLayoutConstraint.activate([
            scrim.topAnchor.constraint(equalTo: shell.topAnchor), scrim.bottomAnchor.constraint(equalTo: shell.bottomAnchor),
            scrim.leadingAnchor.constraint(equalTo: shell.leadingAnchor), scrim.trailingAnchor.constraint(equalTo: shell.trailingAnchor),
        ])

        // the sidebar itself, on the page's own ground (as the iPad's column is), its far corners rounded and a shadow on the page
        panel.translatesAutoresizingMaskIntoConstraints = false
        panel.accessibilityIdentifier = "sidebarDrawer"
        panel.shadowToTheTrailingSide = !rtl
        shell.addSubview(panel)
        parent.addChild(host)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        host.view.backgroundColor = TabSnapshots.pageGround
        host.view.layer.cornerRadius = Self.cornerRadius
        host.view.layer.cornerCurve = .continuous
        host.view.layer.maskedCorners = rtl ? [.layerMinXMinYCorner, .layerMinXMaxYCorner] : [.layerMaxXMinYCorner, .layerMaxXMaxYCorner]
        host.view.clipsToBounds = true
        panel.addSubview(host.view)
        NSLayoutConstraint.activate([
            host.view.topAnchor.constraint(equalTo: panel.topAnchor), host.view.bottomAnchor.constraint(equalTo: panel.bottomAnchor),
            host.view.leadingAnchor.constraint(equalTo: panel.leadingAnchor), host.view.trailingAnchor.constraint(equalTo: panel.trailingAnchor),
        ])
        host.didMove(toParent: parent)

        let reduceMotion = UIAccessibility.isReduceMotionEnabled
        let leading = panel.leadingAnchor.constraint(equalTo: shell.leadingAnchor, constant: reduceMotion ? 0 : -Self.width - 40)
        panelLeading = leading
        NSLayoutConstraint.activate([
            panel.topAnchor.constraint(equalTo: shell.topAnchor), panel.bottomAnchor.constraint(equalTo: shell.bottomAnchor),
            panel.widthAnchor.constraint(equalToConstant: Self.width), leading,
        ])
        panel.alpha = reduceMotion ? 0 : 1
        shell.layoutIfNeeded()

        leading.constant = 0
        UIView.animate(withDuration: reduceMotion ? 0.2 : 0.32, delay: 0, usingSpringWithDamping: 0.92, initialSpringVelocity: 0, options: [.allowUserInteraction]) {
            self.scrim.alpha = 1
            self.panel.alpha = 1
            self.shell.layoutIfNeeded()
        }
        // (the keyboard's Esc comes to the drawer, not to the page that had the focus; that page takes it back when it is tapped. A sheet over the drawer, or
        // the app coming back from the background, can take the focus away: the drawer claims it again when it is active.)
        shell.becomeFirstResponder()
        // (only when this drawer's scene is the active one and nothing is presented over it: a sheet's own text field keeps the keyboard it asked for)
        focusObserver = NotificationCenter.default.addObserver(forName: UIApplication.didBecomeActiveNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.isOpen, self.shell.window?.windowScene?.activationState == .foregroundActive,
                      self.parent?.presentedViewController == nil else { return }
                self.shell.becomeFirstResponder()
            }
        }
        UIAccessibility.post(notification: .screenChanged, argument: panel)
    }

    /// Slides the drawer out and removes it.
    func close(animated: Bool = true) {
        guard isOpen else { return }
        isOpen = false
        shell.resignFirstResponder()
        if let focusObserver { NotificationCenter.default.removeObserver(focusObserver) }
        focusObserver = nil
        // The window changed shape under the drawer (no animation): a sheet that the sidebar opened (the Space editor, the archive, a rename) belongs to it and goes
        // with it. (A drawer that is closed by a choice has opened nothing that stays: a Settings sheet is presented after it, not before.)
        // (not one with a page's own dialog above it: dismissing that would leave the page waiting for an answer that can no longer be given)
        if !animated, let presented = parent?.presentedViewController, !presented.isBeingDismissed, !PresentedDialogs.hold(presented) { presented.dismiss(animated: false) }
        let finish = { [self] in
            host?.willMove(toParent: nil)
            host?.view.removeFromSuperview()
            host?.removeFromParent()
            host = nil
            shell.removeFromSuperview()
            onClosed?(self)
        }
        guard animated, shell.window != nil else { finish(); return }
        let reduceMotion = UIAccessibility.isReduceMotionEnabled
        panelLeading?.constant = reduceMotion ? 0 : -Self.width - 40
        UIView.animate(withDuration: reduceMotion ? 0.15 : 0.24, delay: 0, options: [.curveEaseIn]) {
            self.scrim.alpha = 0
            self.panel.alpha = reduceMotion ? 0 : 1
            self.shell.layoutIfNeeded()
        } completion: { _ in finish() }
        UIAccessibility.post(notification: .screenChanged, argument: parent?.view)
    }

}

/// The drawer's shell (the veil and the drawer): VoiceOver's escape gesture (a two-finger Z) and a hardware keyboard's Esc close it. (Esc is read here, with the
/// drawer holding the keyboard's focus, and not as a shortcut of the browser: a shortcut would take Esc from every web page, and pages use it.)
private final class DrawerShell: UIView {
    var onEscape: (() -> Void)?
    override var canBecomeFirstResponder: Bool { true }
    override func accessibilityPerformEscape() -> Bool { onEscape?(); return true }
    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if presses.contains(where: { $0.key?.keyCode == .keyboardEscape }) { onEscape?() } else { super.pressesBegan(presses, with: event) }
    }
}

/// The drawer itself: a shadow on the page, drawn from a path (a shadow without one is worked out from the pixels on every frame of the slide).
private final class DrawerPanel: UIView {
    /// On the side the drawer faces the page (the right in a left-to-right layout).
    var shadowToTheTrailingSide = true
    override init(frame: CGRect) {
        super.init(frame: frame)
        layer.shadowColor = UIColor.black.cgColor
        layer.shadowOpacity = 0.32
        layer.shadowRadius = 26
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }
    override func layoutSubviews() {
        super.layoutSubviews()
        layer.shadowOffset = CGSize(width: shadowToTheTrailingSide ? 6 : -6, height: 0)
        layer.shadowPath = UIBezierPath(roundedRect: bounds, cornerRadius: 22).cgPath
    }
}
