import CrescentCore
import Foundation

/// Crescent Cloud device sign-in (RFC 8628) for the phone, as specified by crescent-cloud's `docs/device-sign-in.md`: the accounts origin,
/// request bodies, response parsing and the polling state machine. The same rules as the desktop's `cloud_account_policy.h`, with the
/// phone's client ID. Pure: no network and no Keychain, so tests drive it directly.
///
/// An account is only for Crescent Cloud and for signing the phone in where the desktop is. Browsing and sync over the same Wi-Fi or the
/// person's own tailnet never depend on it, and nothing here sends sync keys, page addresses or telemetry.
enum AccountRules {
    static let clientID = "crescent-mobile"
    static let deviceCodeGrantType = "urn:ietf:params:oauth:grant-type:device_code"
    /// Responses are small JSON documents; anything larger is refused.
    static let maxResponseBytes = 64 * 1024
    static let productionOrigin = URL(string: "https://accounts.crescentbrowser.com")!
    static let developmentOrigin = URL(string: "https://accounts-dev.crescentbrowser.com")!

    /// Where the account's library is, and joining it when it is on Crescent Cloud.
    static let hostedPath = "/api/hosted-hub"
    static let enrollmentPath = "/api/hosted-hub/enroll"
    /// The signed receipts of the library's moves, for a phone that follows it.
    static let handoverPath = "/api/hosted-hub/handover"
    /// A ready enrollment carries the vault's whole membership chain, so it may be as long as any other answer of SPEC 10.
    static let maxEnrollmentBytes = 1 << 20

    /// The Crescent Cloud that belongs to an accounts service; `nil` for a server on this computer, which has none. Never anything the service says.
    static func hostedRealm(for origin: URL) -> HostedRealm? {
        switch origin {
        case productionOrigin: .production
        case developmentOrigin: .development
        default: nil
        }
    }

    /// A request id as the service makes it (a lower-case version 4 UUID): it goes into a URL path.
    static func isEnrollmentID(_ id: String) -> Bool {
        guard let uuid = UUID(uuidString: id), uuid.uuidString.lowercased() == id else { return false }
        return uuid.uuid.6 >> 4 == 4 && uuid.uuid.8 >> 6 == 2
    }

    /// A link request's id: it goes into a URL path.
    static func isLinkID(_ id: String) -> Bool {
        id.allSatisfy { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") } && (16...64).contains(id.count)
    }

    /// The account's id at the service: printable ASCII, as the service writes it.
    static func userID(_ value: Any?) -> String? {
        guard let id = value as? String, (1...128).contains(id.utf8.count), id.utf8.allSatisfy({ (33...126).contains($0) }) else { return nil }
        return id
    }

    static func responseLimit(method: String, path: String) -> Int {
        method == "GET" && path.hasPrefix(enrollmentPath + "/") ? maxEnrollmentBytes : maxResponseBytes
    }

    /// The accounts origin for `text`, reduced to scheme, host and port; `nil` unless it is the production or dev service, or the local
    /// development server on this Mac (`npm run dev` in crescent-cloud, port 8790). Never a path, query, fragment or user info.
    static func origin(_ text: String) -> URL? {
        guard let components = URLComponents(string: text.trimmingCharacters(in: .whitespacesAndNewlines)),
              let scheme = components.scheme?.lowercased(), let host = components.host?.lowercased(),
              components.user == nil, components.password == nil, components.query == nil, components.fragment == nil,
              components.path.isEmpty || components.path == "/" else { return nil }
        switch (scheme, host, components.port) {
        case ("https", "accounts.crescentbrowser.com", nil), ("https", "accounts-dev.crescentbrowser.com", nil):
            return URL(string: "https://\(host)")
        case ("http", "localhost", 8790?), ("http", "127.0.0.1", 8790?):
            return URL(string: "http://\(host):8790")
        default:
            return nil
        }
    }

    /// `<origin>/api/auth/<path>`
    static func endpoint(_ origin: URL, _ path: String) -> URL {
        origin.appendingPathComponent("api/auth").appendingPathComponent(path)
    }

    static func codeRequestBody() -> Data { json(["client_id": clientID]) }

    static func tokenRequestBody(deviceCode: String) -> Data {
        json(["grant_type": deviceCodeGrantType, "device_code": deviceCode, "client_id": clientID])
    }

    private static func json(_ object: [String: String]) -> Data {
        (try? JSONSerialization.data(withJSONObject: object, options: [.sortedKeys])) ?? Data("{}".utf8)
    }

    static func object(_ data: Data) -> [String: Any]? {
        guard data.count <= maxResponseBytes else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    /// The `error` of an OAuth error response, or an empty string.
    static func errorCode(_ data: Data) -> String { object(data)?["error"] as? String ?? "" }

    /// Better Auth's `code` of an API error (`SESSION_EXPIRED`, `INVALID_PASSWORD`, …), or an empty string.
    static func apiCode(_ data: Data) -> String { object(data)?["code"] as? String ?? "" }

    // MARK: 1. POST /device/code

    struct DeviceCode: Equatable, Sendable {
        /// Secret: memory only.
        var deviceCode: String
        var userCode: String
        /// Where the person approves, always on the accounts origin.
        var page: URL
        var expiresIn: TimeInterval
        var interval: TimeInterval
    }

    /// A user code is shown and put in a URL and a pairing request (SPEC 9.3): letters, digits and hyphens only, 4 to 16 of them.
    static func isUserCode(_ code: String) -> Bool {
        (4...16).contains(code.count) && code.allSatisfy { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-") }
    }

    static func parseCode(_ data: Data, origin: URL) -> DeviceCode? {
        guard let dict = object(data), let deviceCode = dict["device_code"] as? String, !deviceCode.isEmpty, deviceCode.count <= 1024,
              let userCode = dict["user_code"] as? String, isUserCode(userCode),
              let expires = (dict["expires_in"] as? NSNumber)?.intValue, expires > 0 else { return nil }
        let interval = (dict["interval"] as? NSNumber)?.intValue ?? 5
        // Only ever open a page on the accounts origin, never one the response names elsewhere; fall back to the documented page.
        var page = origin.appendingPathComponent("device")
        page = URL(string: page.absoluteString + "?user_code=" + userCode) ?? page
        if let complete = (dict["verification_uri_complete"] as? String).flatMap(URL.init(string:)),
           complete.scheme == origin.scheme, complete.host == origin.host, complete.port == origin.port {
            page = complete
        }
        return DeviceCode(deviceCode: deviceCode, userCode: userCode, page: page, expiresIn: TimeInterval(min(expires, 1800)),
                          interval: TimeInterval(interval))
    }

    /// "EZA8CNQY" -> "EZA8-CNQY", easier to read and compare.
    static func displayUserCode(_ code: String) -> String {
        code.count == 8 && !code.contains("-") ? "\(code.prefix(4))-\(code.suffix(4))" : code
    }

    // MARK: 2. POST /device/token

    enum PollOutcome: Equatable, Sendable {
        case pending, slowDown, denied, expired, invalidGrant, rateLimited, offline, serverError, approved
    }

    /// `status` is 0 when no response arrived.
    static func classifyToken(status: Int, error: String, hasToken: Bool) -> PollOutcome {
        switch status {
        case 0: return .offline
        case 200: return hasToken ? .approved : .serverError
        case 429: return .rateLimited
        default: break
        }
        switch error {
        case "authorization_pending": return .pending
        case "slow_down": return .slowDown
        case "access_denied": return .denied
        case "expired_token": return .expired
        case "invalid_grant", "invalid_client": return .invalidGrant
        default: return .serverError
        }
    }

    /// The access token of a 200 response, if it is a Bearer token.
    static func accessToken(_ data: Data) -> String? {
        guard let dict = object(data), let token = dict["access_token"] as? String, !token.isEmpty, token.count <= 4096,
              token.allSatisfy(\.isASCII), let type = dict["token_type"] as? String, type.lowercased() == "bearer" else { return nil }
        return token
    }

    // MARK: 3. GET /get-session

    enum SessionCheck: Equatable, Sendable {
        case signedIn(AccountInfo)
        case signedOut
        /// No answer, or one that makes no sense: keep what is known.
        case unknown
    }

    /// JSON `null` (HTTP 200) means the token no longer works.
    static func parseSession(status: Int, _ data: Data) -> SessionCheck {
        guard status == 200, data.count <= maxResponseBytes,
              let value = try? JSONSerialization.jsonObject(with: data, options: [.fragmentsAllowed]) else { return .unknown }
        if value is NSNull { return .signedOut }
        guard let dict = value as? [String: Any], dict["session"] is [String: Any], let user = dict["user"] as? [String: Any],
              let email = user["email"] as? String, !email.isEmpty else { return .unknown }
        return .signedIn(AccountInfo(name: user["name"] as? String ?? "", email: email, plan: AccountPlan(user["plan"]), id: userID(user["id"]),
                                     planEnd: PlanEnd(user["planEnd"])))
    }
}

/// What the phone shows about the signed-in account. Cached with the token so the Account screen has something to show offline.
struct AccountInfo: Codable, Equatable, Sendable {
    var name: String
    var email: String
    var plan: AccountPlan = .free
    /// The account at the service (`nil` in a session an earlier version saved, until the next check). The email is for showing: it can change.
    var id: String? = nil
    /// Where the end of a Crescent Cloud plan stands, as the service last said: kept with the session, so that a launch without network knows.
    var planEnd: PlanEnd? = nil
}

/// Whose vault on Crescent Cloud this is: the account at the service, and which service. Saved with the vault, so it never opens for another.
struct HostedOwner: Codable, Equatable, Sendable {
    let account: String
    let realm: HostedRealm
}

/// What the account's plan lets this phone sync over (DEC-SYNC-V1). Free: the same Wi-Fi, or the person's own tailnet (Tailscale) when the
/// desktop offers a tailnet address; both are tried, the same network first, with no setting. Crescent Cloud is the route for syncing from
/// anywhere; the accounts service says `user.plan: "cloud"` for an account that has it. An answer with no plan this app knows reads as free.
enum AccountPlan: String, Codable, Sendable {
    case free, cloud

    init(_ value: Any?) { self = (value as? String).flatMap(AccountPlan.init(rawValue:)) ?? .free }

    /// The routes this plan allows, best first.
    var routes: [RouteKind] { self == .cloud ? [.sameNetwork, .tailnet, .cloud] : [.sameNetwork, .tailnet] }

    var label: String { self == .cloud ? "Crescent Cloud" : "Free" }
}

extension RouteKind {
    /// How a Hub address is reached: a tailnet lives in carrier-grade NAT space (100.64.0.0/10) or Tailscale's IPv6 range (fd7a:115c:a1e0::/48),
    /// everything else a phone uses for its desktop is on the same network. (Cloud is never an address in a pairing code.)
    static func of(host: String) -> RouteKind {
        let parts = host.split(separator: ".", omittingEmptySubsequences: false).compactMap { UInt8($0) }
        if parts.count == 4, parts[0] == 100, (64...127).contains(parts[1]) { return .tailnet }
        let v6 = host.lowercased().trimmingCharacters(in: CharacterSet(charactersIn: "[]"))
        if v6.hasPrefix("fd7a:115c:a1e0:") { return .tailnet }
        return .sameNetwork
    }

    var label: String {
        switch self {
        case .sameNetwork: "Same Wi-Fi"
        case .tailnet: "Your tailnet (Tailscale)"
        case .cloud: "Crescent Cloud"
        }
    }
}

/// The polling state machine. It never polls faster than the server's interval, adds 5 s for each `slow_down`, backs off on errors and stops
/// at the code's expiry, so a person waiting on the page cannot cause a tight loop. Times are passed in, so tests need no clock.
struct DeviceFlow: Sendable {
    enum State: Equatable, Sendable {
        case idle, requestingCode, waiting, approved
        /// The person chose Deny on the website.
        case denied
        /// The code expired or cannot be used: start again.
        case expired
        case failed(Failure)
        /// The person cancelled in the app.
        case cancelled
    }
    enum Failure: Equatable, Sendable { case offline, rateLimited, server }

    static let minInterval: TimeInterval = 5
    static let slowDownStep: TimeInterval = 5
    static let maxInterval: TimeInterval = 60
    /// Consecutive 429 responses before polling stops.
    static let maxRateLimited = 3

    private(set) var state: State = .idle
    private(set) var interval: TimeInterval = minInterval
    private var deadline = Date.distantPast
    private var failures = 0
    private var rateLimited = 0

    static func startFailure(status: Int) -> Failure { status == 0 ? .offline : status == 429 ? .rateLimited : .server }

    mutating func beginRequest() { state = .requestingCode; failures = 0; rateLimited = 0 }

    mutating func codeReceived(now: Date, expiresIn: TimeInterval, interval: TimeInterval) {
        guard state == .requestingCode else { return }
        self.interval = min(max(interval, Self.minInterval), Self.maxInterval)
        deadline = now.addingTimeInterval(expiresIn)
        state = .waiting
    }

    mutating func codeFailed(_ failure: Failure) {
        guard state == .requestingCode else { return }
        state = .failed(failure)
    }

    /// How long to wait before the next poll, or `nil` when there is none. A poll that would land after the code expires ends the flow.
    mutating func nextPollDelay(now: Date) -> TimeInterval? {
        guard state == .waiting else { return nil }
        let delay = failures == 0 ? interval : min(interval * Double(1 << min(failures, 4)), Self.maxInterval)
        if now.addingTimeInterval(delay) >= deadline { state = .expired; return nil }
        return delay
    }

    mutating func pollResult(_ outcome: AccountRules.PollOutcome) {
        guard state == .waiting else { return }
        switch outcome {
        case .pending: failures = 0; rateLimited = 0
        case .slowDown: failures = 0; interval = min(interval + Self.slowDownStep, Self.maxInterval)
        case .rateLimited:
            interval = min(interval + Self.slowDownStep, Self.maxInterval)
            rateLimited += 1
            if rateLimited >= Self.maxRateLimited { state = .failed(.rateLimited) }
        case .offline, .serverError: failures += 1
        case .denied: state = .denied
        case .expired, .invalidGrant: state = .expired
        case .approved: state = .approved
        }
    }

    mutating func cancel() {
        if state == .requestingCode || state == .waiting { state = .cancelled }
    }

    /// Polling carries on after errors (offline, 5xx), at a longer delay.
    var retrying: Bool { state == .waiting && failures > 0 }

    /// What the Account screen says for a finished or failed flow.
    var message: String? {
        switch state {
        case .denied: "Sign-in was cancelled."
        case .expired: "The sign-in code expired. Start again to get a new one."
        case .failed(.offline): "Can’t reach Crescent Cloud. Check your connection and try again."
        case .failed(.rateLimited): "Too many attempts. Wait a minute, then try again."
        case .failed(.server): "Crescent Cloud couldn’t start sign-in. Try again later."
        case .waiting: retrying ? "Can’t reach Crescent Cloud. Still trying…" : nil
        case .idle, .requestingCode, .approved, .cancelled: nil
        }
    }
}
