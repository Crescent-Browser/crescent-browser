import CrescentCore
import Foundation
import Observation
import Security

/// Where the signed-in account's library is and, when it is on Crescent Cloud, getting this phone into it. The phone sends its public key to the account,
/// waits until a computer of the account lets it in (which it does by itself while the plan has room), and hands the approval to the sync engine, which checks
/// it against the service before anything is installed (`HubClient.joinHosted`). The account's token goes to the accounts service only.
///
/// It runs no loop of its own: `AccountLink` asks it (`step`) while the phone has no Hub, and the app asks `look` for a phone that has one. Every answer is
/// used only if the account that asked is still the one signed in.
@MainActor
@Observable
final class CloudJoin {
    /// Where the account says its library is.
    enum Place: Equatable, Sendable {
        case cloud(HostedHub)
        /// Not on Crescent Cloud: a computer keeps it, or there is none yet.
        case elsewhere
        /// No answer that settles it. `onCloud` when the service says there is a vault and cannot show it just now.
        case unknown(onCloud: Bool)
    }

    enum Status: Equatable {
        /// Nothing to do with Crescent Cloud.
        case idle
        /// Waiting for a computer of the account to let this phone in.
        case waiting
        /// Approved: the approval is being checked.
        case joining
        /// Ten minutes passed, or the request is gone.
        case expired
        /// The person cancelled.
        case cancelled
        /// The approval, or the service's answer about it, did not check out. Nothing was installed.
        case unverified
        /// The account's plan is not active: nothing new can join.
        case planEnded
        /// The plan has no room for another device.
        case deviceLimit
        /// The account has too many requests open.
        case busy
        /// No answer; trying again.
        case unreachable
    }

    struct Hooks {
        /// This phone's device id and public key (base64), made now if it has none. `nil` when it cannot make them.
        var identity: () async -> (device: String, publicKey: String)?
        var join: (_ hub: HostedHub, _ record: JSON, _ membership: [JSON], _ expiresAt: Int64, _ owner: HostedOwner) async -> HostedJoin
    }

    /// A request this phone made and has not finished with, kept across launches so that a relaunch asks again for the same one.
    private struct Request: Codable, Equatable {
        enum Stop: String, Codable { case expired, cancelled, unverified, deviceLimit }
        var owner: HostedOwner
        var vault: String
        var device: String
        /// The service makes one request of one (device, nonce), however often it is asked.
        var nonce: String
        var id: String?
        /// Waiting for the person: nothing is asked until they try again.
        var stop: Stop?
    }

    private(set) var status: Status = .idle
    #if DEBUG
    @ObservationIgnored private var forced = false
    /// For `-uitest-sync-scenario`: a state only the sync service could bring about, held on the screen.
    func forceForUITest(_ state: Status) { forced = true; status = state }
    #endif
    private let account: AccountModel
    private let hooks: Hooks
    private let defaults: UserDefaults
    private static let requestKey = "hubHostedRequest"
    private var request: Request? {
        didSet {
            if let request, let data = try? JSONEncoder().encode(request) { defaults.set(data, forKey: Self.requestKey) }
            else { defaults.removeObject(forKey: Self.requestKey) }
        }
    }

    init(account: AccountModel, hooks: Hooks, defaults: UserDefaults = .standard) {
        self.account = account
        self.hooks = hooks
        self.defaults = defaults
        self.request = defaults.data(forKey: Self.requestKey).flatMap { try? JSONDecoder().decode(Request.self, from: $0) }
        if let request, let stop = request.stop, request.owner == account.hostedOwner { status = Self.status(for: stop) }
    }

    var isWaiting: Bool { status == .waiting }

    private static func status(for stop: Request.Stop) -> Status {
        switch stop {
        case .expired: .expired
        case .cancelled: .cancelled
        case .unverified: .unverified
        case .deviceLimit: .deviceLimit
        }
    }

    /// Still the same account, signed in, and this look was not given up.
    private func current(_ owner: HostedOwner) -> Bool { !Task.isCancelled && account.hostedOwner == owner }

    // MARK: Where the library is

    /// Asks the account where its library is. `nil` when the account that asked is no longer the one signed in.
    func locate() async -> (owner: HostedOwner, place: Place)? {
        guard let owner = account.hostedOwner else { return nil }
        let answer = await account.sendSignedIn(method: "GET", path: AccountRules.hostedPath)
        guard current(owner), let answer else { return nil }
        return (owner, Self.place(status: answer.status, answer.body, realm: owner.realm))
    }

    nonisolated static func place(status: Int, _ body: Data, realm: HostedRealm) -> Place {
        let object = AccountRules.object(body)
        switch status {
        case 200:
            guard let vault = object?["vault"] as? String, let key = object?["hubPublicKey"] as? String,
                  let hub = HostedHub(realm: realm, vault: vault, publicKey: key) else { return .unknown(onCloud: true) }
            return .cloud(hub)
        case 404:
            let error = object?["error"] as? String
            return error == "not_hosted" || error == "not_found" ? .elsewhere : .unknown(onCloud: false)
        case 503:
            return .unknown(onCloud: object?["error"] as? String == "hosted_unavailable")
        default:
            return .unknown(onCloud: false)
        }
    }

    // MARK: Joining

    /// One look, for a phone that has no Hub. `true` when the library is on Crescent Cloud, or the account's plan says it may be: the phone then does not
    /// ask a computer to link it.
    func step() async -> Bool {
        #if DEBUG
        if forced { return true }
        #endif
        if account.hostedRealm != nil, account.isSignedIn, account.hostedOwner == nil { await account.refresh() }
        // (no account id yet: with a Crescent Cloud plan, wait for it rather than join a computer that may not hold the library)
        guard let owner = account.hostedOwner else {
            let waits = account.hostedRealm != nil && account.plan == .cloud
            status = waits ? .unreachable : .idle
            return waits
        }
        if request?.owner != owner { request = nil; status = .idle }
        guard let found = await locate() else {
            guard current(owner) else { return true }
            return noAnswer(onCloud: false)
        }
        switch found.place {
        case .elsewhere:
            request = nil
            status = .idle
            return false
        case .unknown(let onCloud):
            return noAnswer(onCloud: onCloud)
        case .cloud(let hub):
            await advance(hub, owner)
            return true
        }
    }

    private func noAnswer(onCloud: Bool) -> Bool {
        guard onCloud || account.plan == .cloud || request != nil else { status = .idle; return false }
        if let stop = request?.stop { status = Self.status(for: stop) }
        else if !isWaiting { status = .unreachable }          // (it goes on waiting through a lost connection: the computer can still let it in)
        return true
    }

    private func advance(_ hub: HostedHub, _ owner: HostedOwner) async {
        if request?.vault != hub.vault { request = nil }
        if let stop = request?.stop { status = Self.status(for: stop); return }
        let identity = await hooks.identity()
        guard current(owner) else { return }
        guard let identity else { status = .unreachable; return }
        if request?.device != identity.device {
            guard let nonce = Self.newNonce() else { status = .unreachable; return }
            request = Request(owner: owner, vault: hub.vault, device: identity.device, nonce: nonce)
        }
        guard let asked = request else { return }
        if let id = asked.id { await poll(id, hub, asked) } else { await open(asked, publicKey: identity.publicKey) }
    }

    /// The request is the same one as before the await, and the person has not stopped it since.
    private func still(_ asked: Request) -> Bool { current(asked.owner) && request?.nonce == asked.nonce && request?.stop == nil }

    private func open(_ asked: Request, publicKey: String) async {
        let body = try? JSONSerialization.data(withJSONObject: ["device": asked.device, "publicKey": publicKey, "nonce": asked.nonce], options: [.sortedKeys])
        let answer = await account.sendSignedIn(method: "POST", path: AccountRules.enrollmentPath, body: body)
        guard still(asked) else { return }
        let object = answer.flatMap { AccountRules.object($0.body) }
        switch answer?.status {
        case 200:
            guard let id = object?["id"] as? String, AccountRules.isEnrollmentID(id) else { status = .unreachable; return }
            request?.id = id
            status = .waiting
        case 403:
            status = object?["error"] as? String == "enrollment_closed" ? .planEnded : .unreachable
        case 429:
            status = .busy
        case 400:
            stop(.unverified)
        case 404:
            request = nil          // (no vault on Crescent Cloud any more: the next look asks again where it is)
            status = .idle
        default:
            status = .unreachable
        }
    }

    private func poll(_ id: String, _ hub: HostedHub, _ asked: Request) async {
        let answer = await account.sendSignedIn(method: "GET", path: AccountRules.enrollmentPath + "/" + id)
        guard still(asked) else { return }
        switch answer?.status {
        case 200:
            guard let answer, let body = try? JSON(parsing: answer.body) else { status = .waiting; return }
            // The computer found no room for this phone on the plan. (The first refusal is this request's own; trying again makes a new one.)
            if body["state"]?.string == "refused" { stop(body["error"]?.string == "device_limit" ? .deviceLimit : .unverified); return }
            guard body["state"]?.string == "ready" else { status = .waiting; return }
            guard let record = body["record"], let membership = body["membership"]?.array, let expires = body["expiresAt"]?.int else {
                stop(.unverified)
                return
            }
            status = .joining
            let outcome = await hooks.join(hub, record, membership, expires, asked.owner)
            guard current(asked.owner), request?.nonce == asked.nonce else { return }
            finish(outcome, asked)
        case 404:
            stop(.expired)
        case 403:
            status = .planEnded
        case nil:
            status = .waiting
        default:
            status = .waiting
        }
    }

    private func finish(_ outcome: HostedJoin, _ asked: Request) {
        switch outcome {
        case .joined:
            request = nil
            status = .idle
        case .expired: stop(.expired)
        case .unverified: stop(.unverified)
        case .refused("DEVICE_LIMIT"): stop(.deviceLimit)
        case .refused("ENTITLEMENT_INACTIVE"): status = .planEnded
        case .refused("DEVICE_REVOKED"): stop(.unverified)
        case .refused, .unreachable: status = .unreachable          // (the approval stands until it runs out: try it again)
        }
    }

    private func stop(_ why: Request.Stop) {
        request?.stop = why
        request?.id = nil
        status = Self.status(for: why)
    }

    // MARK: The person

    /// Stops waiting, and takes the request back (best effort), so that no computer lets in a phone that no longer wants to be: it would use a place of the plan.
    func cancel() {
        guard let asked = request, status != .joining else { return }
        stop(.cancelled)
        guard let id = asked.id, account.hostedOwner == asked.owner else { return }
        let account = account
        Task { _ = await account.sendSignedIn(method: "DELETE", path: AccountRules.enrollmentPath + "/" + id) }
    }

    /// After a request that stopped (expired, cancelled, not verified): make a new one. One that found no room is asked again as it was, which the service takes also
    /// when the account has as many requests as it keeps. A request still waiting is left as it is.
    func tryAgain() {
        guard let stop = request?.stop else { return }
        if stop == .deviceLimit { request?.stop = nil } else { request = nil }
        status = .idle
    }

    /// Signed out, or the phone forgot its old self: what was asked is for nobody now.
    func reset() {
        request = nil
        status = .idle
    }

    private static func newNonce() -> String? {
        var bytes = [UInt8](repeating: 0, count: 16)
        guard SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes) == errSecSuccess else { return nil }
        return bytes.map { String(format: "%02x", $0) }.joined()
    }
}
