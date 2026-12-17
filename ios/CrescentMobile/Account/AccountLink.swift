import Foundation
import Observation

/// Links this phone to the computer signed in to the **same Crescent account** (by account ID, never only the email), with nothing to
/// approve (owner decision 2026-11-25: the same account is the same person, and their devices sync by default). It is the only way a phone
/// pairs (owner, 2026-12-02: no QR code, no typed code).
///
/// While the phone is signed in, open and not yet paired, it asks the accounts service to be linked (`POST /api/link`). The computer, signed
/// in to the same account with phone sync on, answers with a one-time pairing code from its Hub; the phone pairs with it exactly as if it had
/// been given the code by hand (SPEC 9), over the same Wi-Fi or the person's own tailnet, and the computer approves it without asking and lists the phone.
/// Sync stays end-to-end encrypted on the wire; what the account adds is that whoever controls it (or the accounts service) can add a device.
///
/// An account whose library is on Crescent Cloud needs no computer to link it: each look asks `CloudJoin` first, and while the library is (or may be)
/// there, the computer is not asked.
///
/// A phone signed in before there is any computer simply waits: when Crescent Browser is signed in on a computer later, the phone links the
/// next time it is open. Nothing here runs in the background or for a signed-out phone. A pairing this link did not start (one from a code, left
/// waiting by an older version of the app) is never cancelled or counted as this link's.
///
/// **Paused:** only while a phone that has no account disconnects (or a signed-in phone forgets its old identity to start over): the link stays off
/// (kept across launches) until `resume()`, so that the foreground in between cannot join the computer once more as a new device. A signed-in phone is never left
/// paused (owner, 2026-12-06: the Hub is the single source of truth for an account; a phone leaves it only by signing out): the app resumes it at launch.
@MainActor
@Observable
final class AccountLink {
    enum Status: Equatable {
        /// Signed out, already paired, or not running (the app is in the background).
        case idle
        /// Asked; no computer on this account has answered yet.
        case waitingForComputer
        /// The computer answered: pairing with it.
        case pairing
        /// Paired through the account.
        case linked
        /// The computer's code did not work (usually: not on the same network); trying again shortly.
        case retrying(String)
        /// The accounts service did not answer (offline, or busy); trying again shortly.
        case serviceUnreachable
    }

    struct Hooks {
        var isActive: () -> Bool
        var syncState: () -> SyncEngine.State
        var pairingError: () -> String?
        /// `false` when no attempt was started (another one is under way, or the phone is paired).
        var startPairing: (String) async -> Bool
        var cancelPairing: () async -> Void
        /// This phone's model ("iPhone 12 Pro Max"), never a name the person typed: it is all the account service is told.
        var deviceModel: () -> String
    }

    private(set) var status: Status = .idle
    private let account: AccountModel
    private let cloud: CloudJoin?
    private let hooks: Hooks
    private let sleep: @Sendable (TimeInterval) async -> Void
    private let now: () -> Date
    private var task: Task<Void, Never>?
    /// Which `start()` the running task belongs to: a task that ends after a newer one started must not clear it.
    private var runID = 0
    private var requestID: String?
    /// A pairing this link started is still waiting for the computer (it survives the app going to the background, and a relaunch: the sync engine keeps the attempt, and a
    /// phone signed out after that must still give it up).
    private var ourPairing: Bool {
        get { defaults.bool(forKey: Self.ownsPairingKey) }
        set { if newValue { defaults.set(true, forKey: Self.ownsPairingKey) } else { defaults.removeObject(forKey: Self.ownsPairingKey) } }
    }
    private let defaults: UserDefaults
    private static let ownsPairingKey = "accountLinkOwnsPairing"
    private static let pausedKey = "accountLinkPaused"

    /// The pairing under way is this link's (not one from a code): the screens say "Connecting" for it, and the check number for the other.
    var ownsPairing: Bool { ourPairing }

    /// Off until the person connects again (see the type's comment). Observed: the screens offer "Connect to your computer" while it is set.
    private(set) var isPaused: Bool {
        didSet { if isPaused { defaults.set(true, forKey: Self.pausedKey) } else { defaults.removeObject(forKey: Self.pausedKey) } }
    }

    /// Every 5 seconds for the first two minutes of looking (the person is probably setting up the computer now), then every 30.
    var quickInterval: TimeInterval = 5
    var slowInterval: TimeInterval = 30
    var quickPeriod: TimeInterval = 120

    init(account: AccountModel, hooks: Hooks, cloud: CloudJoin? = nil, now: @escaping () -> Date = Date.init,
         sleep: (@Sendable (TimeInterval) async -> Void)? = nil, defaults: UserDefaults = .standard) {
        self.account = account
        self.cloud = cloud
        self.defaults = defaults
        self.hooks = hooks
        self.now = now
        self.sleep = sleep ?? { seconds in try? await Task.sleep(for: .seconds(seconds)) }
        self.isPaused = defaults.bool(forKey: Self.pausedKey)
    }

    /// Starts looking if there is anything to do (signed in, open, not paired). Called on sign-in and whenever the app comes to the front.
    func start() {
        guard task == nil, !isPaused else { return }
        runID += 1
        let id = runID
        task = Task { [weak self] in
            await self?.run()
            guard let self, self.runID == id else { return }
            self.task = nil
        }
    }

    /// The app went to the background: stop looking. A pairing under way is left to finish (the engine keeps waiting for the desktop), and
    /// the request stays so the next look picks up where this one stopped.
    func stop() {
        runID += 1
        task?.cancel()
        task = nil
        if status != .linked && status != .pairing { status = .idle }
    }

    /// Signed out (or the account was deleted): stop, give up a pairing this link started that the computer has not approved, and forget the
    /// request. The service drops a deleted account's requests itself.
    func signedOut() async {
        stop()
        cloud?.reset()
        if ourPairing, case .pairing = hooks.syncState() { await hooks.cancelPairing() }
        ourPairing = false
        requestID = nil
        status = .idle
    }

    var isRunning: Bool { task != nil }

    /// Disconnect (or starting over): stop, and stay off until `resume()`. Called before the engine forgets the computer, so a foreground in between cannot start a link.
    func pause() {
        stop()
        isPaused = true
        status = .idle
    }

    /// "Reconnect as a new phone", a new sign-in, or a launch that finds a signed-in phone paused by an earlier build: look again.
    func resume() {
        isPaused = false
        start()
    }

    /// "Try again": look now, in a fresh loop (the one waiting between looks is ended, never run beside it), back at the quick pace.
    func tryAgain() {
        guard !isPaused else { return }
        let keep = status
        stop()
        if case .retrying = keep { status = keep }          // the reason stays until a look says otherwise
        start()
    }

    private var shouldRun: Bool { !Task.isCancelled && hooks.isActive() && account.isSignedIn }

    private func run() async {
        let began = now()
        while shouldRun {
            switch hooks.syncState() {
            case .paired:
                if ourPairing { status = .linked }
                ourPairing = false
                await forgetRequest()
                if status != .linked { status = .idle }
                return
            case .revoked, .needsUpdate:
                ourPairing = false
                await forgetRequest()
                status = .idle
                return
            case .pairing:
                break                                  // a pairing (from a code, or ours) is under way: wait for it
            case .unpaired:
                if ourPairing { await pairingFailed() }   // ours ended while the app was away
                if await cloud?.step() == true {
                    // The library is on Crescent Cloud: a request to a computer made before is withdrawn.
                    await forgetRequest()
                    status = .idle
                } else if shouldRun {
                    await step()
                }
            }
            guard shouldRun else { break }
            // (a person waiting for a computer to approve this phone is looking at both screens: look often for as long as the request lasts)
            await sleep(cloud?.isWaiting == true || now().timeIntervalSince(began) < quickPeriod ? quickInterval : slowInterval)
        }
        if !account.isSignedIn { status = .idle }
    }

    /// One look: ask if there is no open request, otherwise see whether the computer answered, and pair if it did.
    private func step() async {
        guard let id = requestID else {
            let asked = await ask()
            guard shouldRun else { return }
            requestID = asked
            if asked == nil { status = .serviceUnreachable; return }
            if status == .idle || status == .linked || status == .serviceUnreachable { status = .waitingForComputer }
            return
        }
        let answer = await account.sendSignedIn(method: "GET", path: "/api/link/\(id)")
        guard shouldRun else { return }
        guard let answer else { status = .serviceUnreachable; return }
        switch answer.status {
        case 404:
            requestID = nil                            // ten minutes passed: ask again on the next look
        case 200:
            if status == .serviceUnreachable { status = .waitingForComputer }
            guard let object = AccountRules.object(answer.body), object["state"] as? String == "ready",
                  let code = object["code"] as? String, code.hasPrefix("crescent-pair://") else { return }
            // The answer took a moment: a pairing from a code may have started meanwhile. Never race it.
            guard hooks.syncState() == .unpaired, await hooks.startPairing(code) else { return }
            ourPairing = true
            // Signed out while the pairing was being started (before it was ours to give up): it ends here.
            guard account.isSignedIn else {
                await hooks.cancelPairing()
                ourPairing = false
                status = .idle
                return
            }
            status = .pairing
            // The computer approves by itself; the engine waits for that in the background. Wait here while it decides, as long as the app is
            // open and signed in; otherwise the next look (or the sign-out) takes over.
            let deadline = now().addingTimeInterval(10 * 60)
            while case .pairing = hooks.syncState(), now() < deadline, shouldRun { await sleep(1) }
            switch hooks.syncState() {
            case .paired:
                ourPairing = false
                status = .linked
                await forgetRequest()                  // the code is spent
            case .unpaired:
                await pairingFailed()
            default:
                break                                  // still waiting (app left, or a slow desktop): the next look sees it through
            }
        default:
            status = .serviceUnreachable               // busy or refusing: look again later
        }
    }

    /// Our pairing ended without a phone in the vault: the code is spent; ask for a new one on the next look.
    private func pairingFailed() async {
        ourPairing = false
        await forgetRequest()
        status = .retrying(hooks.pairingError() ?? "Couldn’t connect to your computer. Are both on the same Wi-Fi, or on your own tailnet?")
    }

    /// What the request to the account service says about this phone: its model (not the name in Settings: that goes only to the person's own computer,
    /// in the pairing request) and platform. The computer shows the model when it approves the phone.
    func requestBody() -> Data? {
        try? JSONSerialization.data(withJSONObject: ["name": DeviceName.forSending(hooks.deviceModel()), "platform": "ios"])
    }

    private func ask() async -> String? {
        let body = requestBody()
        guard let answer = await account.sendSignedIn(method: "POST", path: "/api/link", body: body), answer.status == 201,
              let id = AccountRules.object(answer.body)?["id"] as? String, id.allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }),
              (16...64).contains(id.count) else { return nil }
        return id
    }

    private func forgetRequest() async {
        guard let id = requestID else { return }
        requestID = nil
        _ = await account.sendSignedIn(method: "DELETE", path: "/api/link/\(id)")
    }
}
