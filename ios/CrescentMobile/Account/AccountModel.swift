import CrescentCore
import Foundation
import Observation

/// The phone's Crescent Cloud account: device sign-in (RFC 8628, client `crescent-mobile`), the signed-in account, sign-out and deletion
/// (App Store guideline 5.1.1(v)).
///
/// The person taps Continue; the approval page opens in a Safari sheet, where they sign in or create an account (Apple, Google, Microsoft or a
/// password) and allow this phone. Once signed in, `AccountLink` links the phone to the computer signed in to the same account.
///
/// Signed out, nothing runs unless the person signs in. Signed in, the app also reads the account when it comes to the front, for the plan and where the
/// library is; there is no telemetry.
@MainActor
@Observable
final class AccountModel {
    enum State: Equatable {
        case loading
        case signedOut
        /// Asking the service for a sign-in code.
        case starting
        /// Waiting for the code to be approved on the page.
        case waiting(userCode: String, page: URL)
        case signedIn(AccountInfo)
    }

    enum Deletion: Equatable {
        case idle, working
        /// The service wants proof it is the person: sign in again, or give the account's password.
        case confirmIdentity(String)
        case failed(String)
        case done
    }

    private(set) var state: State = .loading
    private(set) var message: String?
    private(set) var deletion: Deletion = .idle

    let origin: URL
    private let transport: any AccountTransport
    private let store: AccountStore
    private let now: () -> Date
    private let sleep: @Sendable (TimeInterval) async -> Void

    private var flow = DeviceFlow()
    private var deviceCode: String?      // secret: memory only, dropped when the flow ends
    private var token: String?
    private var polling: Task<Void, Never>?
    /// Bumped whenever a flow ends or a new one starts: work from before must not touch the state after.
    private var generation = 0
    private var lastCheck = Date.distantPast
    /// Called when a sign-in finishes (the account link starts looking for the computer).
    var onSignedIn: (() -> Void)?
    /// Called when this phone stops being signed in: signed out, the session ended, or the account was deleted (the account link stops).
    var onSignedOut: (() -> Void)?
    /// Called when a check finds that the signed-in account is known by another id than before (a session saved without one, mostly).
    var onIdentityChanged: (() -> Void)?

    init(origin: URL = AccountRules.productionOrigin, transport: (any AccountTransport)? = nil, store: AccountStore? = nil,
         now: @escaping () -> Date = Date.init, sleep: (@Sendable (TimeInterval) async -> Void)? = nil) {
        self.origin = origin
        self.transport = transport ?? URLSessionAccountTransport(origin: origin)
        self.store = store ?? AccountStore(origin: origin)
        self.now = now
        self.sleep = sleep ?? { seconds in try? await Task.sleep(for: .seconds(seconds)) }
    }

    var isSignedIn: Bool { if case .signedIn = state { true } else { false } }
    var account: AccountInfo? { if case .signedIn(let info) = state { info } else { nil } }
    /// The plan of the signed-in account; free when signed out (free sync never needs an account).
    var plan: AccountPlan { account?.plan ?? .free }
    var isWaiting: Bool { if case .waiting = state { true } else { false } }
    /// The Crescent Cloud of this app's accounts service; `nil` when there is none.
    var hostedRealm: HostedRealm? { AccountRules.hostedRealm(for: origin) }
    /// Who is signed in, as a vault on Crescent Cloud records it. `nil` signed out, or before the service has said the account's id.
    var hostedOwner: HostedOwner? {
        guard let id = account?.id, let realm = hostedRealm else { return nil }
        return HostedOwner(account: id, realm: realm)
    }

    // MARK: Loading and checking

    /// Reads the stored session. Synchronous and offline: the screens show the cached account at once.
    func load() {
        guard state == .loading else { return }
        if let stored = store.load() {
            token = stored.token
            state = .signedIn(stored.account)
        } else {
            state = .signedOut
        }
    }

    /// Checks the stored session with the service (at most once a minute): a token the service no longer knows means signed out.
    func refresh() async {
        load()
        guard let token, isSignedIn, now().timeIntervalSince(lastCheck) >= 60 else { return }
        lastCheck = now()
        let started = generation
        let answer = await transport.send(AccountRequest(method: "GET", path: "get-session", body: nil, token: token))
        guard started == generation, self.token == token else { return }
        switch AccountRules.parseSession(status: answer.status, answer.body) {
        case .signedIn(let info):
            let before = hostedOwner
            state = .signedIn(info)
            store.save(.init(token: token, account: info))
            if before != hostedOwner { onIdentityChanged?() }
        case .signedOut:
            forget()
            message = "You were signed out. Sign in again to use your Crescent account here."
        case .unknown:
            break
        }
    }

    // MARK: Signing in

    /// The person asked to sign in (or to sign in again before deleting): asks for a code and waits for its approval. Returns the page to open,
    /// or `nil` if no code could be had (`message` says why).
    @discardableResult
    func startSignIn() async -> URL? {
        load()
        if case .waiting(_, let page) = state { return page }      // already waiting: the same page
        guard await requestCode() else { return nil }
        if case .waiting(_, let page) = state { return page }
        return nil
    }

    /// Stops a sign-in that is under way; the device code is forgotten.
    func cancel() {
        guard state == .starting || isWaiting else { return }
        flow.cancel()
        endFlow()
        state = .signedOut
        restoreSignedInIfAny()
    }

    private func requestCode() async -> Bool {
        endFlow()
        let started = generation
        message = nil
        flow = DeviceFlow()
        flow.beginRequest()
        state = .starting
        let answer = await transport.send(AccountRequest(method: "POST", path: "device/code", body: AccountRules.codeRequestBody(), token: nil))
        guard started == generation, state == .starting else { return false }
        guard answer.status == 200, let code = AccountRules.parseCode(answer.body, origin: origin) else {
            flow.codeFailed(DeviceFlow.startFailure(status: answer.status == 200 ? 500 : answer.status))
            state = .signedOut
            restoreSignedInIfAny()
            message = flow.message
            return false
        }
        flow.codeReceived(now: now(), expiresIn: code.expiresIn, interval: code.interval)
        deviceCode = code.deviceCode
        state = .waiting(userCode: code.userCode, page: code.page)
        polling = Task { [weak self] in await self?.poll(started) }
        return true
    }

    private func poll(_ started: Int) async {
        while started == generation {
            guard let delay = flow.nextPollDelay(now: now()) else { finishFlow(); return }
            await sleep(delay)
            guard started == generation, let deviceCode else { return }
            let answer = await transport.send(AccountRequest(method: "POST", path: "device/token",
                                                             body: AccountRules.tokenRequestBody(deviceCode: deviceCode), token: nil))
            guard started == generation else { return }
            let token = answer.status == 200 ? AccountRules.accessToken(answer.body) : nil
            flow.pollResult(AccountRules.classifyToken(status: answer.status, error: AccountRules.errorCode(answer.body), hasToken: token != nil))
            if flow.state == .approved, let token {
                await signedIn(with: token, started: started)
                return
            }
            guard flow.state == .waiting else { finishFlow(); return }
            message = flow.message
        }
    }

    /// The code was approved: keep the token in the Keychain and read the account.
    private func signedIn(with newToken: String, started: Int) async {
        let previous = token
        let answer = await transport.send(AccountRequest(method: "GET", path: "get-session", body: nil, token: newToken))
        guard started == generation else { return }
        var info = AccountInfo(name: "", email: "")
        switch AccountRules.parseSession(status: answer.status, answer.body) {
        case .signedIn(let read): info = read
        case .signedOut:
            // The service already refuses the token it just issued (the account was deleted meanwhile): it is not a sign-in.
            endFlow()
            message = "Sign-in didn’t complete. Try again."
            state = .signedOut
            restoreSignedInIfAny()
            return
        case .unknown: break        // offline for a moment: keep the token, read the account on the next check
        }
        endFlow()
        guard store.save(.init(token: newToken, account: info)) else {
            // A token this phone cannot keep safely is not a sign-in: give it back.
            Task { [transport] in _ = await transport.send(AccountRequest(method: "POST", path: "sign-out", body: Data("{}".utf8), token: newToken)) }
            message = "This phone couldn’t keep the sign-in safely (Keychain). Try again."
            state = .signedOut
            restoreSignedInIfAny()
            return
        }
        token = newToken
        lastCheck = now()
        state = .signedIn(info)
        message = nil
        deletion = .idle
        onSignedIn?()
        // Signing in again (before deleting) replaces this phone's old session: end it on the service too.
        if let previous, previous != newToken {
            Task { [transport] in _ = await transport.send(AccountRequest(method: "POST", path: "sign-out", body: Data("{}".utf8), token: previous)) }
        }
    }

    private func finishFlow() {
        let text = flow.message
        endFlow()
        state = .signedOut
        restoreSignedInIfAny()
        message = text
    }

    /// Ends the flow in hand (if any): polling stops, the device code is forgotten.
    private func endFlow() {
        generation += 1
        polling?.cancel(); polling = nil
        deviceCode = nil
    }

    /// While signing in again, the session already held stays in force.
    private func restoreSignedInIfAny() {
        if token != nil, let stored = store.load() { state = .signedIn(stored.account) }
    }

    // MARK: Calls made as the signed-in account

    /// A call to the accounts service with this phone's session (`/api/link`), or `nil` when signed out. A 401 means the session ended:
    /// the phone is then signed out.
    func sendSignedIn(method: String, path: String, body: Data? = nil) async -> AccountResponse? {
        guard let token, isSignedIn else { return nil }
        let answer = await transport.send(AccountRequest(method: method, path: path, body: body, token: token))
        // A reply that comes after a sign-out, or after another session took this one's place, is for nobody: it may be another account's.
        guard self.token == token else { return nil }
        if answer.status == 401 {
            forget()
            message = "You were signed out. Sign in again to use your Crescent account here."
        }
        return answer
    }

    // MARK: Signing out and deleting

    /// A session an earlier install of the app left in the Keychain (the app was deleted and installed again): taken out of the Keychain and returned, for `endSession` to
    /// end it at the service. Nothing here signs in with it.
    func discardLeftoverSession() -> String? {
        guard let stored = store.load() else { return nil }
        store.delete()
        return stored.token
    }

    /// Tells the service to end a session, whatever the answer (the token is already gone from this phone).
    func endSession(token: String) async {
        _ = await transport.send(AccountRequest(method: "POST", path: "sign-out", body: Data("{}".utf8), token: token))
    }

    /// Ends this phone's session (other devices stay signed in) and forgets the token, even when offline. The phone is signed out first and the service is told after,
    /// so that closing the app while the request is on its way leaves the phone signed out, not signed in again at the next launch.
    func signOut() async {
        guard let token else { return }
        forget()
        _ = await transport.send(AccountRequest(method: "POST", path: "sign-out", body: Data("{}".utf8), token: token))
    }

    /// Deletes the account and everything the service keeps for it, on every device. `password` only for an account that has one, when the
    /// service asked for proof (`confirmIdentity`).
    func deleteAccount(password: String? = nil) async {
        guard let token, isSignedIn, deletion != .working else { return }
        deletion = .working
        var body: [String: String] = [:]
        if let password, !password.isEmpty { body["password"] = password }
        let data = (try? JSONSerialization.data(withJSONObject: body)) ?? Data("{}".utf8)
        let answer = await transport.send(AccountRequest(method: "POST", path: "delete-user", body: data, token: token))
        // Signed out (or the session ended) while it was on its way: nothing here to update but the spinner.
        guard self.token == token else { if deletion == .working { deletion = .idle }; return }
        let code = AccountRules.apiCode(answer.body)
        if answer.status == 200, (AccountRules.object(answer.body)?["success"] as? Bool) == true {
            forget()
            deletion = .done
            message = nil
            return
        }
        switch (answer.status, code) {
        case (_, "SESSION_EXPIRED"):
            deletion = .confirmIdentity("To delete your account, sign in again first. If your account has a password, you can enter it instead.")
        case (_, "INVALID_PASSWORD"):
            deletion = .confirmIdentity("That password isn’t right. Try again, or sign in again instead.")
        case (_, "CREDENTIAL_ACCOUNT_NOT_FOUND"):
            deletion = .confirmIdentity("This account has no password. Sign in again instead.")
        case (_, "APPLE_REVOKE_FAILED"):
            deletion = .failed("Couldn’t remove access with Apple. Your account was not deleted. Try again.")
        case (0, _):
            deletion = .failed("Can’t reach Crescent Cloud. Your account was not deleted. Try again.")
        case (401, _):
            forget()
            deletion = .failed("This phone’s sign-in had ended, so nothing was deleted. Sign in again to delete your account.")
        default:
            deletion = .failed("Your account couldn’t be deleted. Try again later.")
        }
    }

    func clearDeletion() { if deletion != .working { deletion = .idle } }
    func clearMessage() { message = nil }

    private func forget() {
        endFlow()
        if deletion == .working { deletion = .idle }
        store.delete()
        token = nil
        lastCheck = .distantPast
        state = .signedOut
        onSignedOut?()
    }
}
