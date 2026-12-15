import SwiftUI
import UIKit
import Observation

/// What a window's cover shows now.
@MainActor
@Observable
final class ShieldModel {
    enum Phase: Equatable {
        /// Nothing: the window is as it is.
        case hidden
        /// The app is not in front (the app switcher, Control Center, the Face ID sheet) with private pages on screen: a plain cover, nothing to tap.
        case covering
        /// Locked: "Private Browsing is Locked", with the button.
        case locked
    }
    var phase: Phase = .hidden

    static func phase(privatePage: Bool, privateDraft: Bool, locked: Bool, inactive: Bool,
                      coversWhenInactive: Bool, protectsDraft: Bool) -> Phase {
        if privatePage && locked { return .locked }
        if inactive && ((privatePage && coversWhenInactive) || (privateDraft && protectsDraft)) { return .covering }
        return .hidden
    }
}

/// A window over a window (`PrivateLock`'s other half): while the lock is closed and the window is showing private tabs, it covers everything, the sheets over the page and
/// the tab switcher too, and the picture iOS takes of the app for the app switcher. It is a window of its own, not a view in the browser, because the browser puts sheets over
/// itself.
@MainActor
final class PrivateShield {
    private let window: UIWindow
    /// The window it covers (it is given the keys back when the cover goes).
    private weak var main: UIWindow?
    private let model = ShieldModel()
    private let lock: PrivateLock
    private let state: WindowState
    /// The scene is not active (about to leave, or iOS is showing its own sheet over it).
    private var inactive = false
    private var coveredDraft = false

    init(scene: UIWindowScene, main: UIWindow?, lock: PrivateLock, state: WindowState, onLeave: @escaping () -> Void) {
        self.lock = lock
        self.state = state
        self.main = main
        window = UIWindow(windowScene: scene)
        window.windowLevel = .alert + 1
        let host = UIHostingController(rootView: PrivateShieldView(model: model, lock: lock, onLeave: onLeave))
        host.view.backgroundColor = .clear
        window.rootViewController = host
        window.isHidden = true
        watch()
        refresh()
    }

    /// Before the app leaves the front (the picture for the app switcher is taken after this).
    func willResignActive(privateDraft: Bool) -> Bool {
        inactive = true
        coveredDraft = privateDraft
        refresh()
        return privateDraft && model.phase != .hidden
    }

    func didBecomeActive() {
        inactive = false
        coveredDraft = false
        lock.refreshMethod()
        refresh()
        if model.phase == .locked {
            claimKey()
            askSoon()
        }
    }

    /// A hardware keyboard sends its shortcuts to the key window: while locked that is this one, which has none (⌘W would otherwise close a locked private tab). Only from a
    /// scene that is in front: another window's lock screen does not take the keys from the window the person is using.
    private func claimKey() {
        if window.windowScene?.activationState == .foregroundActive { window.makeKey() }
    }

    func didEnterBackground() { refresh() }

    private func watch() {
        withObservationTracking {
            _ = state.isPrivate
            _ = lock.isLocked
        } onChange: { [weak self] in
            Task { @MainActor in
                self?.refresh()
                self?.watch()
            }
        }
    }

    private func refresh() {
        let phase = ShieldModel.phase(privatePage: state.isPrivate, privateDraft: coveredDraft, locked: lock.isLocked,
                                      inactive: inactive, coversWhenInactive: lock.coversWhenInactive, protectsDraft: lock.isOn)
        guard phase != model.phase else { return }
        let wasLocked = model.phase == .locked
        let wasKey = window.isKeyWindow
        model.phase = phase
        // (the ground is drawn by UIKit at once; the emblem and the words come with SwiftUI's next pass, which may be after the app switcher's picture)
        window.backgroundColor = phase == .hidden ? .clear : Self.ground
        window.isHidden = phase == .hidden
        // Nothing under the cover is read out: the window itself, so the switcher and the sheets in it too (VoiceOver would still reach a window below).
        main?.accessibilityElementsHidden = phase != .hidden
        if phase == .covering, coveredDraft { main?.endEditing(true) }
        if phase == .locked {
            // A keyboard is above every window: whatever was being typed stops (before this window is the key one: "whoever is typing" would be nobody then).
            main?.endEditing(true)
            UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
            claimKey()
            UIAccessibility.post(notification: .screenChanged, argument: window.rootViewController?.view)
        } else if wasLocked, wasKey {
            main?.makeKey()
        }
        guard phase != .hidden else { return }
        window.layoutIfNeeded()
        if phase == .locked, !inactive { askSoon() }
    }

    private static let ground = UIColor(red: 0x16 / 255, green: 0x10 / 255, blue: 0x2E / 255, alpha: 1)

    /// With the lock screen up and the app in front the question comes at once (as Safari's does); the button is there for a person who backed out.
    private func askSoon() {
        Task {
            try? await Task.sleep(for: .milliseconds(250))
            guard model.phase == .locked, !inactive else { return }
            await lock.unlockOnce()
        }
    }
}
