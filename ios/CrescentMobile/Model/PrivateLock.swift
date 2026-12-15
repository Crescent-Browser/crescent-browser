import Foundation
import LocalAuthentication
import Observation

/// How the phone can ask the person to prove it is them: Face ID, Touch ID or Optic ID where one is set up, the passcode where not (and always as the
/// way round a face that is not recognised).
enum UnlockMethod: Equatable, Sendable {
    case faceID, touchID, opticID, passcode
    /// The phone has no passcode, so nothing can be asked (and nothing is locked: anyone could pick the phone up).
    case none

    /// As iOS calls it ("Require Face ID to Unlock Private Browsing").
    var name: String {
        switch self {
        case .faceID: "Face ID"
        case .touchID: "Touch ID"
        case .opticID: "Optic ID"
        case .passcode, .none: "Passcode"
        }
    }

    var symbol: String {
        switch self {
        case .faceID: "faceid"
        case .touchID: "touchid"
        case .opticID: "opticid"
        case .passcode, .none: "lock.fill"
        }
    }
}

/// What asking came to.
enum UnlockOutcome: Equatable, Sendable {
    /// The person is who they say.
    case unlocked
    /// They backed out (or iOS did, the app having gone away): nothing changes.
    case cancelled
    /// Not recognised, and the passcode not entered.
    case failed
    /// This phone has no passcode, so it cannot be asked.
    case unavailable
}

/// Asks iOS whether the person holding the phone is its owner. The real one is `LocalAuthenticator`; tests and UI tests script their own.
@MainActor
protocol DeviceOwnerAuthenticating: AnyObject {
    var method: UnlockMethod { get }
    func authenticate(reason: String) async -> UnlockOutcome
}

/// LocalAuthentication: Face ID (or Touch ID, or Optic ID) with the passcode as the way round, so a person whose face is not recognised, or whose
/// biometrics are locked out, can always get in. The app never sees a face or a fingerprint: iOS answers yes or no.
@MainActor
final class LocalAuthenticator: DeviceOwnerAuthenticating {
    var method: UnlockMethod {
        let context = LAContext()
        var error: NSError?
        // (only asks whether: nothing is shown.) No passcode: nothing can be asked. Any other reason it cannot be (biometrics locked out, Stolen Device Protection away from
        // the places the phone knows) is not "nothing": the lock stays, and nobody is let in unasked.
        guard context.canEvaluatePolicy(.deviceOwnerAuthentication, error: &error) else {
            return error?.code == LAError.passcodeNotSet.rawValue ? .none : .passcode
        }
        guard context.canEvaluatePolicy(.deviceOwnerAuthenticationWithBiometrics, error: &error) else { return .passcode }
        switch context.biometryType {
        case .faceID: return .faceID
        case .touchID: return .touchID
        case .opticID: return .opticID
        default: return .passcode
        }
    }

    func authenticate(reason: String) async -> UnlockOutcome {
        let context = LAContext()
        var error: NSError?
        guard context.canEvaluatePolicy(.deviceOwnerAuthentication, error: &error) else {
            return error?.code == LAError.passcodeNotSet.rawValue ? .unavailable : .failed
        }
        return await withCheckedContinuation { continuation in
            context.evaluatePolicy(.deviceOwnerAuthentication, localizedReason: reason) { success, error in
                if success { return continuation.resume(returning: .unlocked) }
                switch (error as NSError?)?.code {
                case LAError.userCancel.rawValue, LAError.appCancel.rawValue, LAError.systemCancel.rawValue: continuation.resume(returning: .cancelled)
                default: continuation.resume(returning: .failed)
                }
            }
        }
    }
}

/// Locked Private Browsing, as Safari has it (iOS 17): with the switch on, the private tabs stay open but are hidden behind Face ID (or the passcode) whenever
/// they are not in use. They lock when the app is left, when the person leaves private browsing, and when the phone locks (it leaves the app too); the lock
/// is not on a timer, and nothing locks that has no page in it. One lock for the whole app: unlocking in one window unlocks the others.
///
/// What it hides is decided here; what hides it is `PrivateShield` (a window over the window, so it covers sheets and the app switcher's picture too).
@MainActor
@Observable
final class PrivateLock {
    @ObservationIgnored private let settings: AppSettings
    @ObservationIgnored private let authenticator: DeviceOwnerAuthenticating
    @ObservationIgnored private let hasPrivatePages: () -> Bool
    @ObservationIgnored private var asking: Task<UnlockOutcome, Never>?
    @ObservationIgnored private var askingReason: String?
    /// iOS was asked to unlock since the lock last closed (a person who backed out is not asked again until the next time).
    @ObservationIgnored private var askedSinceLocking = false

    /// The private tabs are hidden now.
    private(set) var isLocked = false
    /// How this phone can ask (read again each time the app comes to the front: the person may set a passcode or Face ID meanwhile).
    private(set) var method: UnlockMethod

    init(settings: AppSettings, authenticator: DeviceOwnerAuthenticating, hasPrivatePages: @escaping () -> Bool) {
        self.settings = settings
        self.authenticator = authenticator
        self.hasPrivatePages = hasPrivatePages
        method = authenticator.method
    }

    /// The switch is on, and this phone can ask.
    var isOn: Bool { settings.lockPrivateBrowsing && method != .none }

    /// Something is there to be locked: the lock is on and a private tab has a page in it.
    private var isProtecting: Bool { isOn && hasPrivatePages() }

    /// What the window shows over a private page while the app is not in front (the app switcher's picture): the lock is on and there is something to hide.
    var coversWhenInactive: Bool { isProtecting }

    func refreshMethod() { method = authenticator.method }

    // MARK: When it locks

    /// The app starts (or the private tabs are read after the phone was unlocked): locked, if the lock is on and private tabs were kept.
    func appStarted() {
        refreshMethod()
        if isProtecting { engage() }
    }

    /// The app (every window of it) went away, or the phone locked.
    func appLeft() {
        if isProtecting { engage() }
    }

    /// The last window left private browsing.
    func leftPrivateBrowsing() {
        if isProtecting { engage() }
    }

    /// Private tabs came or went: with none left there is nothing to hide (Clear Browsing Data closed them).
    func privateTabsChanged() {
        if isLocked, !hasPrivatePages() { isLocked = false }
    }

    private func engage() {
        if !isLocked { isLocked = true }
        askedSinceLocking = false          // (a person who backed out of the last question is asked again the next time the app comes back)
    }

    // MARK: Unlocking

    /// Asks, and opens the lock if the person is the owner. Calls at the same time share one question.
    @discardableResult
    func unlock() async -> Bool {
        guard isLocked else { return true }
        let opens: @MainActor (UnlockOutcome) -> Void = { outcome in
            if outcome == .unlocked || outcome == .unavailable { self.isLocked = false }
        }
        guard let outcome = await ask("Unlock Private Browsing", stillNeeded: { self.isLocked }, apply: opens) else { return true }          // (another question opened it meanwhile)
        return outcome == .unlocked || outcome == .unavailable
    }

    /// The lock screen came up with the app in front: asked at once, as Safari does, but only once (backing out leaves the button).
    func unlockOnce() async {
        guard isLocked, !askedSinceLocking else { return }
        askedSinceLocking = true
        await unlock()
    }

    /// One question at a time. Two callers asking the same thing (two windows) share one answer; one asking something else waits its turn and asks with its own words on the
    /// sheet, unless by then it is not needed any more (`stillNeeded`): `nil`. `apply` acts on the answer before anyone waiting is told of it (so that what they check is
    /// already true).
    private func ask(_ reason: String, stillNeeded: () -> Bool, apply: @escaping @MainActor (UnlockOutcome) -> Void) async -> UnlockOutcome? {
        while let current = asking {
            let same = askingReason == reason
            let outcome = await current.value
            // (the asker may not have run yet: a finished question must not keep the next one waiting)
            if asking == current { asking = nil; askingReason = nil }
            if same { return outcome }
            guard stillNeeded() else { return nil }
        }
        guard stillNeeded() else { return nil }
        refreshMethod()
        let task = Task { () -> UnlockOutcome in
            let outcome = await authenticator.authenticate(reason: reason)
            apply(outcome)
            return outcome
        }
        asking = task
        askingReason = reason
        let outcome = await task.value
        if asking == task { asking = nil; askingReason = nil }
        return outcome
    }

    // MARK: The switch

    /// Turns the lock on or off, after asking (turning it off, so that nobody holding the unlocked phone can take the lock away; turning it on, so that iOS asks
    /// once for Face ID now, and the person cannot lock themselves out of a phone whose passcode they do not know). `false`: it stayed as it was.
    @discardableResult
    func setOn(_ on: Bool) async -> Bool {
        guard on != settings.lockPrivateBrowsing else { return true }
        refreshMethod()
        if on, method == .none { return false }
        let commit: @MainActor (UnlockOutcome) -> Void = { outcome in
            // (`.unavailable` with no passcode any more: nothing to ask, and nothing locked; it can be turned off, not on)
            guard outcome == .unlocked || (outcome == .unavailable && !on) else { return }
            self.settings.lockPrivateBrowsing = on
            self.isLocked = false          // (the person is here: it does not lock under them, and an open lock is not left closed)
        }
        guard await ask(on ? "Turn On Locked Private Browsing" : "Turn Off Locked Private Browsing",
                        stillNeeded: { self.settings.lockPrivateBrowsing != on }, apply: commit) != nil else { return true }          // (done meanwhile)
        return settings.lockPrivateBrowsing == on
    }

    // MARK: The first time

    /// The first private tab was made on a phone that can ask: offer the lock once (Safari does, "the first time you use Private Browsing after updating"; here it is
    /// the first tab made, not the first look at the empty Private side).
    var shouldOffer: Bool {
        !settings.lockPrivateBrowsingOffered && !settings.lockPrivateBrowsing && method != .none
    }

    func offerShown() { settings.lockPrivateBrowsingOffered = true }
}
