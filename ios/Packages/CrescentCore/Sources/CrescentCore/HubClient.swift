import CryptoKit
import Foundation

/// What a Hub said to one signed call.
public struct HubAnswer: Sendable {
    public var status: Int
    /// The parsed body, only when the answer was authenticated by the pinned Hub key.
    public var body: JSON?
    /// The body text exactly as received (authenticated answers only).
    public var rawBody: String?
    /// No answer at all, or one that is not signed by the Hub this phone paired with.
    public var unavailable: Bool
    /// A 401 or 426 the Hub could not sign (a bad timestamp or an unknown device): shown, never acted on.
    public var unsigned: Bool
    /// An answer came, and the pinned key did not sign it: another Hub at this address, or a vault the service no longer holds.
    public var unproven = false
    public var message: String?
    /// When there was no answer at all: why, if the transport could tell (see `HTTPFailure`).
    public var failure: HTTPFailure?

    public var errorCode: String? { body?["error"]?.string }
    /// Authenticated by the pinned Hub key.
    public var authenticated: Bool { body != nil }

    init(status: Int, body: JSON? = nil, rawBody: String? = nil, unavailable: Bool, unsigned: Bool, message: String? = nil, failure: HTTPFailure? = nil) {
        self.status = status; self.body = body; self.rawBody = rawBody; self.unavailable = unavailable; self.unsigned = unsigned; self.message = message
        self.failure = failure
    }
}

extension HubAnswer: Error {}

/// What `HubClient.follow` came to. Only `toCloud` and `toComputer` change anything this phone syncs with.
public enum HostingFollow: Sendable, Equatable {
    /// The receipts end where this phone looks already, or add nothing to what it has followed.
    case unchanged
    /// Followed: the library is on Crescent Cloud, and every call from here on goes there.
    case toCloud(HostedHub)
    /// Followed: the library is on the computer with this key. An address of it is still to be found.
    case toComputer(hubKey: Data)
    /// The chain the receipts were made under could not be had: the new place gave none (`refusal` is what it said), or no address of it is known.
    case noChain(refusal: String?)
    /// Not followed, with the core's code. Nothing changed, except for `DEVICE_REVOKED`: the chain says this phone was removed, and the core has it.
    case refused(String)
}

public enum PairingProgress: Sendable, Equatable {
    /// The Hub is waiting for its person to approve; both screens show `checkNumber`.
    case pending(checkNumber: String)
    case approved
    case denied
    case failed(code: String, message: String)
}

/// What one `sync()` did. `complete` false means call again: see `more`, `retry`, `blocked` and `stopped` for why.
public struct SyncReport: Sendable, Equatable {
    public var ok = true
    public var complete = false
    public var sent = 0
    public var applied = 0
    /// An entry this version cannot read or verify: the journal was applied up to it and nothing was sent. `UPDATE_REQUIRED` means a newer app.
    public var blocked: JSON?
    /// The Hub refused the outbox for good (a revoked device, a counter gap, a reused command id): sending stops until a person looks. From Crescent
    /// Cloud also a plan that is not active (`ENTITLEMENT_INACTIVE`) or a full vault (`STORAGE_FULL`): the commands stay queued and are sent again.
    public var stopped: JSON?
    /// The place this phone syncs with said, with its signature, that the library is not there any more (`HUB_MOVED`; from Crescent Cloud also
    /// `NOT_FOUND` and `VAULT_RETIRED`): nothing more is sent or read, and everything on the phone stays (`follow` goes where it went).
    public var gone: String?
    /// The work was only cut off by its budget (pages or rounds): call again now.
    public var more = false
    /// A send was answered with something to retry (RATE_LIMITED, UNAVAILABLE): back off, then call again.
    public var retry = false
    /// At least one answer was signed by the pinned Hub key: this route reached the Hub this phone paired with.
    public var verified = false
    /// A protocol error code, or `UNAVAILABLE` (no answer, or one that is not the paired Hub's) / `UNAUTHORIZED` (the Hub did not accept this
    /// phone's request: usually the clock; the answer was unsigned).
    public var error: String?
    public var message: String?
    /// The pass ended on an answer the pinned key did not sign: the place cannot be verified.
    public var unproven = false
    /// This phone was revoked by the desktop: it can no longer write.
    public var revoked: Bool { error == "DEVICE_REVOKED" || stopped?["error"]?.string == "DEVICE_REVOKED" }

    /// Whether a background refresh did its work: the pass worked and nothing is left to try again (a desktop that was busy, an entry this version cannot read, a
    /// refused outbox, a removed phone all end it for now, and iOS is told so).
    public var finishedCleanly: Bool { ok && !retry && blocked == nil && stopped == nil && gone == nil && !revoked }

    public init() {}
}

/// The phone's side of transport v2 (SPEC 10): signed requests, verified answers, pairing, and the sync loop of SPEC 7.3a. It is
/// `native/core/sync/hub_client.cc` in Swift over any `HubHTTP`. Nothing is pushed before the pull reached the Hub's head.
public actor HubClient {
    /// How much one `sync()` may do before it reports `more`.
    public struct Limits: Sendable { public var pages = 64; public var rounds = 6; public var batch = 100; public init() {} }
    public var limits = Limits()

    /// An unfinished pairing, kept as one value so a relaunch can pick it up: the Hub key from the code, where it answered, what the person
    /// is comparing, and until when the code is good.
    struct Attempt: Codable, Equatable {
        var id: String
        var hubKey: Data
        var endpoint: HubEndpoint?
        var endpoints: [HubEndpoint]
        var checkNumber: String
        var expires: Int64
    }

    private let core: SyncCore
    private let crypto: CryptoProvider
    private let keyHandle: UInt64
    private let deviceID: String
    private var http: (any HubHTTP)?
    private let makeHTTP: @Sendable (HubEndpoint) -> (any HubHTTP)?
    /// Every transport made for this client that is still alive. `setEndpoint` makes a new one on every sync pass, and a request in flight keeps
    /// the one it was sent on alive, so a change of network path has to reach all of them, not only the one in use now.
    private var transports: [Remembered] = []
    private struct Remembered { weak var transport: (any HubHTTP & AnyObject)? }
    private let clock: @Sendable () -> Int64
    /// The endpoint in use (set by pairing or by `setEndpoint`).
    public private(set) var endpoint: HubEndpoint?
    /// The Hub key this phone trusts: the one in the pairing code, kept from the moment the Hub approved.
    public private(set) var hubKey: Data?
    private var attempt: Attempt?
    private var attemptToken = UUID()
    private var ackedCursor: Int64 = 0
    /// The Crescent Cloud this app signs in to; `nil` where there is none (an accounts server on this computer).
    private let realm: HostedRealm?
    private let makeHosted: @Sendable (HostedHub) -> (any HubHTTP)?
    private let makeSocket: @Sendable (URLRequest) -> any HubSocket
    /// The vault on Crescent Cloud this phone is on. While it is set, every call goes to that service and no computer's address is used.
    public private(set) var hosted: HostedHub?
    private var socket: (any HubSocket)?
    private var joining = false
    /// Bumped by `interrupt`: an answer to something asked before it is not used.
    private var interruptions = 0
    static let realmKey = "hub.hosted.realm"

    /// - Parameters:
    ///   - http: a fixed route (tests); otherwise routes come from the pairing code and `setEndpoint`.
    ///   - makeHTTP: how an endpoint becomes a transport (URLSession by default); `nil` for an address that cannot be used.
    ///   - realm: the Crescent Cloud of the accounts service in use. State saved for the other one is never opened.
    public init(core: SyncCore, crypto: CryptoProvider, keyHandle: UInt64, deviceID: String, http: (any HubHTTP)? = nil,
                makeHTTP: @escaping @Sendable (HubEndpoint) -> (any HubHTTP)? = { URLSessionHubHTTP(endpoint: $0) },
                realm: HostedRealm? = nil,
                makeHosted: @escaping @Sendable (HostedHub) -> (any HubHTTP)? = { URLSessionHubHTTP(base: $0.origin) },
                makeSocket: @escaping @Sendable (URLRequest) -> any HubSocket = { URLSessionHubSocket(request: $0) },
                clock: @escaping @Sendable () -> Int64 = { Int64(Date().timeIntervalSince1970 * 1000) }) {
        self.core = core; self.crypto = crypto; self.keyHandle = keyHandle; self.deviceID = deviceID; self.http = http
        self.makeHTTP = makeHTTP; self.clock = clock
        self.realm = realm; self.makeHosted = makeHosted; self.makeSocket = makeSocket
        if let object = http as? (any HubHTTP & AnyObject) { transports = [Remembered(transport: object)] }
    }

    private func remember(_ http: any HubHTTP) {
        transports.removeAll { $0.transport == nil }
        if let object = http as? (any HubHTTP & AnyObject) { transports.append(Remembered(transport: object)) }
    }

    /// A transport for an endpoint (nil for an address that cannot be used), kept track of for `pathChanged`.
    private func transport(for endpoint: HubEndpoint) -> (any HubHTTP)? {
        guard let made = makeHTTP(endpoint) else { return nil }
        remember(made)
        return made
    }

    private func transport(for hub: HostedHub) -> (any HubHTTP)? {
        guard let made = makeHosted(hub) else { return nil }
        remember(made)
        return made
    }

    /// Every call from here on is for this vault, on its service, checked against its key.
    private func adopt(_ hub: HostedHub) {
        hosted = hub
        hubKey = hub.publicKey
        endpoint = nil
        http = transport(for: hub)
        ackedCursor = 0
    }

    private func send(_ request: HTTPRequest) async -> HTTPResponse { await (http ?? NoRoute()).send(request) }

    private struct NoRoute: HubHTTP { func send(_ request: HTTPRequest) async -> HTTPResponse { .unreachable } }

    // MARK: State kept between launches

    /// Restores what pairing stored: the pinned Hub key and the routes, or an unfinished pairing (and finishes one the core had already
    /// accepted when the app stopped).
    public func restore() async throws {
        let status = try await core.status()
        if status["hostedHub"]?.bool == true {
            // A vault on Crescent Cloud: the core pins the service's key, and the app keeps which service it is on. A state made for the other
            // service (or one that does not say) gets no route at all, so nothing is sent anywhere with it.
            guard let realm, try await core.appValue(Self.realmKey) == Data(realm.rawValue.utf8), let vault = status["vault"]?.string,
                  let key = status["hubPublicKey"]?.string, let hub = HostedHub(realm: realm, vault: vault, publicKey: key) else { return }
            adopt(hub)
            return
        }
        // The core's pin is the authority: it goes where the library goes (`follow`), and what the app wrote beside it may be from before.
        if let key = Self.key(status["hubPublicKey"]) { hubKey = key }
        else if let key = try await core.appValue("hub.key"), key.count == 65 { hubKey = key }
        if let data = try await core.appValue("hub.endpoint"), let saved = try? JSONDecoder().decode(HubEndpoint.self, from: data), saved.baseURL != nil { setEndpoint(saved) }
        guard let data = try await core.appValue("pair.attempt"), let saved = try? JSONDecoder().decode(Attempt.self, from: data) else { return }
        if status["role"]?.string == "member" || status["role"]?.string == "revoked" {
            // The core took the approval and the app stopped before it wrote the final keys: write them now.
            try await finish(saved)
        } else if clock() < saved.expires {
            attempt = saved
            if let e = saved.endpoint { setEndpoint(e) }
        } else {
            try await core.setAppValue(nil, for: "pair.attempt")
        }
    }

    /// Use this route to the same Hub.
    public func setEndpoint(_ endpoint: HubEndpoint) {
        guard hosted == nil, let transport = transport(for: endpoint) else { return }
        self.endpoint = endpoint
        http = transport
    }

    /// Use another transport to the same Hub (tests).
    public func use(_ http: any HubHTTP) { self.http = http; remember(http) }

    /// The phone's network path changed: what was sent on the old one is given up on, so it is sent again on the new one at once.
    public func pathChanged() {
        for entry in transports { entry.transport?.cancelInFlight() }          // (the one in use and those `setEndpoint` has replaced, with a request still waiting on them)
        if let http, !(http is AnyObject) { http.cancelInFlight() }          // (one that cannot be told apart from a copy is not in the list)
        socket?.close()                                                      // (the change socket too: its owner opens a new one)
    }

    /// The account that owns what is being synced is not the one signed in any more: what is in flight is given up on, the change socket closes, and a
    /// pass under way uses no answer it has not used yet. What it had already applied stays; nothing more is applied or recorded.
    public func interrupt() {
        interruptions += 1
        pathChanged()
    }

    /// Pins a Hub key without pairing (tests of the answer check).
    public func pinHubKey(_ key: Data) { hubKey = key }

    /// Keeps the endpoint that just reached the Hub, so the next launch tries it first.
    public func rememberEndpoint() async {
        if let endpoint, let data = try? JSONEncoder().encode(endpoint) { try? await core.setAppValue(data, for: "hub.endpoint") }
    }

    /// The address that last answered as the paired Hub (what `rememberEndpoint` kept), or nil when none has yet. `endpoint` is only the last one
    /// that was tried, which after a failed pass is an address that did not answer.
    public func verifiedEndpoint() async -> HubEndpoint? {
        guard let data = try? await core.appValue("hub.endpoint"), let saved = try? JSONDecoder().decode(HubEndpoint.self, from: data), saved.baseURL != nil, saved.isLocalAddress else { return nil }
        return saved
    }

    /// Every endpoint the pairing code named (the engine tries them when the current one fails).
    public func savedEndpoints() async -> [HubEndpoint] {
        guard let data = try? await core.appValue("hub.endpoints"), let list = try? JSONDecoder().decode([HubEndpoint].self, from: data) else { return [] }
        return list.filter { $0.baseURL != nil && $0.isLocalAddress }
    }

    /// The Hub's device id (what its Bonjour TXT record calls `h`), from the pinned key.
    public var hubDeviceID: String? { hubKey.map { DeviceID.of(publicKey: $0) } }

    /// An unfinished pairing: what to show while waiting.
    public var pendingPairing: (checkNumber: String, expires: Int64)? { attempt.map { ($0.checkNumber, $0.expires) } }
    public var pairingInProgress: Bool { attempt != nil }

    /// Forgets the Hub (after a denial, a revocation or "disconnect").
    public func forget() async throws {
        attemptToken = UUID()
        hubKey = nil; attempt = nil; endpoint = nil; http = nil; hosted = nil
        socket?.close(); socket = nil
        try await core.setAppValues(["hub.key": nil, "pair.attempt": nil, "hub.endpoint": nil, "hub.endpoints": nil])
    }

    // MARK: Signed calls

    private static func hex(_ digest: SHA256.Digest) -> String { digest.map { String(format: "%02x", $0) }.joined() }

    /// One signed request and its verified answer: the response is returned only when the pinned Hub key signed it, whatever its body is (JSON for
    /// most calls, the file itself for `GET /v2/blob/<hash>`); anything else is the `HubAnswer` that says there was none.
    private func exchange(_ method: String, _ target: String, body: Data?, contentType: String?, idleTimeout: TimeInterval? = nil,
                          progress: (@Sendable (Int64, Int64?) -> Void)? = nil) async -> Result<HTTPResponse, HubAnswer> {
        let signed: (request: HTTPRequest, signature: String)
        switch sign(method, target, body: body, contentType: contentType, idleTimeout: idleTimeout, progress: progress) {
        case .failure(let answer): return .failure(answer)
        case .success(let made): signed = made
        }
        return Self.verify(await send(signed.request), requestSignature: signed.signature, hubKey: hubKey)
    }

    /// A request signed by this phone's key (SPEC 10.1), and its signature (what the Hub's answer is signed over).
    private func sign(_ method: String, _ call: String, body: Data?, contentType: String?, idleTimeout: TimeInterval? = nil,
                      progress: (@Sendable (Int64, Int64?) -> Void)? = nil, joining hub: HostedHub? = nil,
                      toComputer: Bool = false) -> Result<(request: HTTPRequest, signature: String), HubAnswer> {
        // on Crescent Cloud the path names the vault, and the signature covers the whole of it
        let target = toComputer ? call : (hub ?? hosted)?.target(call) ?? call
        let payload = body ?? Data()
        let timestamp = clock()
        var nonceBytes = [UInt8](repeating: 0, count: 16)
        guard SecRandomCopyBytes(kSecRandomDefault, 16, &nonceBytes) == errSecSuccess else {
            return .failure(HubAnswer(status: 0, unavailable: true, unsigned: false, message: "no random numbers: this phone cannot make a request"))
        }
        let nonce = Data(nonceBytes).base64EncodedString()
        let signingText = ["crescent/v2/request", method.uppercased(), target, Self.hex(SHA256.hash(data: payload)), String(timestamp), nonce, deviceID]
            .joined(separator: "\n")
        guard let raw = try? crypto.sign(handle: keyHandle, message: Data(signingText.utf8)) else {
            return .failure(HubAnswer(status: 0, unavailable: true, unsigned: false, message: "this phone's key could not sign"))
        }
        let signature = raw.base64EncodedString()
        var headers = ["Crescent-Protocol": "2", "Crescent-Device": deviceID, "Crescent-Timestamp": String(timestamp),
                       "Crescent-Nonce": nonce, "Crescent-Signature": signature]
        if let contentType { headers["Content-Type"] = contentType } else if body != nil { headers["Content-Type"] = "application/json" }
        return .success((HTTPRequest(method: method, path: target, headers: headers, body: payload, idleTimeout: idleTimeout, progress: progress), signature))
    }

    /// The response, when `hubKey` signed it over the request's signature (SPEC 10.2); otherwise the `HubAnswer` that says there was no answer.
    private static func verify(_ response: HTTPResponse, requestSignature signature: String, hubKey: Data?) -> Result<HTTPResponse, HubAnswer> {
        if response.status == 0 {
            return .failure(HubAnswer(status: 0, unavailable: true, unsigned: false, message: "the desktop did not answer", failure: response.failure))
        }
        guard let key = hubKey, let sigText = response.headers["crescent-hub-signature"], let sig = Data(base64Encoded: sigText), sig.count == 64 else {
            return .failure(Self.unverified(response))
        }
        let verifyText = ["crescent/v2/response", signature, String(response.status), Self.hex(SHA256.hash(data: response.body))].joined(separator: "\n")
        guard CryptoProvider.verify(publicKey: key, message: Data(verifyText.utf8), signature: sig) else { return .failure(Self.unverified(response)) }
        return .success(response)
    }

    // MARK: Finding the Hub

    /// What `reach` found.
    public enum Reach: Sendable, Equatable {
        /// This address answered as the paired Hub, and is the one in use now.
        case answered(HubEndpoint)
        /// No address answered as the paired Hub, and this one answered with a 401 or 426 the Hub could not sign (this phone's clock, an old Hub, or
        /// another computer's Hub on an address the computer used to have). It is the one in use now, so the sync can say what it said.
        case unverified(HubEndpoint)
        /// None did: the most telling reason any of them gave (`HTTPFailure.mostTelling`), `.timedOut` for one that never answered at all, and
        /// `.cancelled` when the network path changed while they were tried. `nil` when there was nothing to try, or nothing the system could name.
        case none(HTTPFailure?)
    }

    /// How long `reach` gives the addresses to answer. An address that is not there on this network does not refuse: it hangs (a tailnet address with
    /// Tailscale off, the Wi-Fi address over cellular), and before the race a sync waited out each one's 40-second timeout in turn.
    public static let reachWindow: TimeInterval = 3
    /// The once-only extension when every address is still silent at the end of the window (none refused, none answered): a route that works but is
    /// slow to start (a tailnet relayed over poor cellular, a VPN that starts on demand) gets this long more. One that refused says the computer is
    /// there and its Hub is not, and nothing more is waited for.
    public static let reachGrace: TimeInterval = 4

    /// What is asked of each address: the journal after the last entry there can be. Every Hub of protocol 2 answers it, signed (it is the first call of
    /// every sync), it changes nothing and it carries no entry, so only the paired Hub can answer it as itself and nothing is downloaded to say so.
    static let probeTarget = "/v2/ops?after=9007199254740991&limit=1"

    private enum Probe: Sendable { case hub(Int), unsigned(Int), failed(HTTPFailure?), deadline, graceOver }

    /// Asks every address at once and uses the first that answers as the paired Hub (`setEndpoint`'s job, without trying each address in turn and
    /// waiting out the ones that are not there). An answer the Hub could not check (a 401 or 426 it could not sign: this phone's clock, an old Hub) is
    /// used only when no address answers as the Hub, so the sync can say what is wrong. An address that has not answered within `window` is given up on,
    /// unless no address has said anything at all by then: then all of them get `grace` more, once.
    public func reach(_ candidates: [HubEndpoint], window: TimeInterval = HubClient.reachWindow, grace: TimeInterval = HubClient.reachGrace) async -> Reach {
        guard hosted == nil else { return .none(nil) }          // (a vault on Crescent Cloud is at one address, and no computer is asked about it)
        var unique: [HubEndpoint] = []
        for candidate in candidates where !unique.contains(candidate) { unique.append(candidate) }
        var options: [(endpoint: HubEndpoint, transport: any HubHTTP, request: HTTPRequest, signature: String)] = []
        for endpoint in unique {
            guard let transport = transport(for: endpoint), case .success(let signed) = sign("GET", Self.probeTarget, body: nil, contentType: nil, idleTimeout: window + grace) else { continue }
            options.append((endpoint, transport, signed.request, signed.signature))
        }
        guard !options.isEmpty else { return .none(nil) }
        let key = hubKey
        let probes = options.map { ($0.transport, $0.request, $0.signature) }
        let (won, fallback, failure): (Int?, Int?, HTTPFailure?) = await withTaskGroup(of: Probe.self) { group in
            for (index, probe) in probes.enumerated() {
                group.addTask {
                    switch Self.verify(await probe.0.send(probe.1), requestSignature: probe.2, hubKey: key) {
                    case .success: return .hub(index)
                    case .failure(let answer): return answer.unsigned ? .unsigned(index) : .failed(answer.failure)
                    }
                }
            }
            group.addTask { try? await Task.sleep(for: .seconds(window)); return .deadline }
            var pending = probes.count, fallback: Int?, failure: HTTPFailure?, heardAnything = false
            for await outcome in group {
                switch outcome {
                case .hub(let index): group.cancelAll(); return (index, nil, nil)
                case .unsigned(let index): fallback = fallback ?? index; pending -= 1; heardAnything = true
                case .failed(let why): failure = HTTPFailure.mostTelling(failure, why); pending -= 1; heardAnything = true
                case .deadline:
                    if !heardAnything, grace > 0 { group.addTask { try? await Task.sleep(for: .seconds(grace)); return .graceOver }; continue }
                    failure = HTTPFailure.mostTelling(failure, .timedOut); pending = 0
                case .graceOver: failure = HTTPFailure.mostTelling(failure, .timedOut); pending = 0
                }
                if pending == 0 { group.cancelAll(); return (nil, fallback, failure) }
            }
            return (nil, fallback, failure)
        }
        guard let chosen = won ?? fallback else { return .none(Task.isCancelled ? .cancelled : failure) }
        endpoint = options[chosen].endpoint
        http = options[chosen].transport
        return won != nil ? .answered(options[chosen].endpoint) : .unverified(options[chosen].endpoint)
    }

    public func call(_ method: String, _ target: String, body: Data? = nil) async -> HubAnswer {
        switch await exchange(method, target, body: body, contentType: nil) {
        case .failure(let answer): return answer
        case .success(let response):
            let text = String(decoding: response.body, as: UTF8.self)
            guard let json = try? JSON(parsing: response.body) else {
                return HubAnswer(status: 0, unavailable: true, unsigned: false, message: "the answer is not JSON")
            }
            return HubAnswer(status: response.status, body: json, rawBody: text, unavailable: false, unsigned: false)
        }
    }

    /// An answer that is not signed by the pinned Hub key. A 401 or 426 the Hub could not sign is reported as such; anything else is "no answer".
    private static func unverified(_ response: HTTPResponse) -> HubAnswer {
        if response.status == 401 || response.status == 426 {
            return HubAnswer(status: response.status, unavailable: false, unsigned: true, message: "the Hub did not accept this phone's request (is the clock right?)")
        }
        var answer = HubAnswer(status: 0, unavailable: true, unsigned: false, message: "the answer is not signed by the desktop this phone paired with")
        answer.unproven = true
        return answer
    }

    // MARK: Files (SPEC 8.8)

    /// How long a file call waits without a single byte arriving before it says so (docs/page-snapshots-ios.md, "Too slow").
    public static let fileIdleTimeout: TimeInterval = 20

    private static func fileFailure(_ answer: HubAnswer) -> FileFailure {
        if answer.unsigned { return .rejected }
        return .unreachable(answer.failure)
    }

    /// What a signed error answer to a file call is.
    private static func fileFailure(status: Int, body: Data) -> FileFailure {
        let json = try? JSON(parsing: body)
        let code = json?["error"]?.string ?? ""
        switch code {
        case "DEVICE_REVOKED": return .revoked
        case "NOT_FOUND": return .notFound
        case "BLOB_MISMATCH": return .mismatch
        case "TOO_LARGE": return .tooLarge
        case "STORAGE_FULL": return .storageFull
        case "RATE_LIMITED", "UNAVAILABLE": return .busy
        // Not now, rather than never: a vault paused for a move, or whose plan is not active, takes the same file later.
        case "MOVE_IN_PROGRESS", "ENTITLEMENT_INACTIVE": return .busy
        case "": return status >= 500 ? .busy : .refused("UNKNOWN")
        default: return status >= 500 ? .busy : .refused(code)
        }
    }

    /// `GET /v2/blob/<hash>`: the sealed file, only if the pinned Hub signed the answer AND its SHA-256 is `hash` (the Hub is not trusted with the
    /// bytes: a wrong file is `.mismatch`, never handed on). `progress` hears the bytes as they arrive; no byte for `fileIdleTimeout` is `.unreachable(.timedOut)`.
    public func getFile(hash: String, progress: (@Sendable (_ received: Int64, _ expected: Int64?) -> Void)? = nil,
                        idleTimeout: TimeInterval = HubClient.fileIdleTimeout) async -> FileFetch {
        guard FileHash.isValid(hash) else { return .failed(.refused("BAD_REQUEST")) }
        switch await exchange("GET", "/v2/blob/\(hash)", body: nil, contentType: nil, idleTimeout: idleTimeout, progress: progress) {
        case .failure(let answer): return .failed(Self.fileFailure(answer))
        case .success(let response):
            guard response.status == 200 else { return .failed(Self.fileFailure(status: response.status, body: response.body)) }
            guard !response.body.isEmpty, response.body.count <= HubLimits.file, Self.hex(SHA256.hash(data: response.body)) == hash else { return .failed(.mismatch) }
            return .bytes(response.body)
        }
    }

    /// `PUT /v2/blob/<hash>`: puts the sealed file on the Hub. The Hub checks that the bytes are `hash`; putting what it already has is acknowledged.
    public func putFile(hash: String, sealed: Data, idleTimeout: TimeInterval = HubClient.fileIdleTimeout) async -> FilePut {
        guard FileHash.isValid(hash), !sealed.isEmpty, sealed.count <= HubLimits.file else { return .failed(.refused("BAD_REQUEST")) }
        switch await exchange("PUT", "/v2/blob/\(hash)", body: sealed, contentType: "application/octet-stream", idleTimeout: idleTimeout) {
        case .failure(let answer): return .failed(Self.fileFailure(answer))
        case .success(let response):
            guard response.status == 200, let json = try? JSON(parsing: response.body), let stored = json["stored"]?.bool else {
                return .failed(response.status == 200 ? .busy : Self.fileFailure(status: response.status, body: response.body))
            }
            return .stored(stored)
        }
    }

    /// `DELETE /v2/blob/<hash>`: whether the Hub had the file.
    public func deleteFile(hash: String) async -> Result<Bool, FileFailureError> {
        guard FileHash.isValid(hash) else { return .failure(FileFailureError(.refused("BAD_REQUEST"))) }
        switch await exchange("DELETE", "/v2/blob/\(hash)", body: nil, contentType: nil) {
        case .failure(let answer): return .failure(FileFailureError(Self.fileFailure(answer)))
        case .success(let response):
            guard response.status == 200, let json = try? JSON(parsing: response.body), let deleted = json["deleted"]?.bool else {
                return .failure(FileFailureError(response.status == 200 ? .busy : Self.fileFailure(status: response.status, body: response.body)))
            }
            return .success(deleted)
        }
    }

    /// `GET /v2/blobs?after=<hash>&limit=<n>`, page after page: every file the Hub keeps, in hash order (SPEC 8.8). A page whose hashes are not in order after the last
    /// one, that is longer than asked for, or that lists nothing and says more remain, is refused: the list is the Hub's word and is checked like everything else.
    /// At most `maxEntries` are read in all (a Hub that lists more than any vault holds is not read to the end into memory: `.busy`).
    public func listFiles(page: Int = 1000, maxEntries: Int = 250_000) async -> Result<[FileEntry], FileFailureError> {
        guard (1...1000).contains(page) else { return .failure(FileFailureError(.refused("BAD_REQUEST"))) }
        var all: [FileEntry] = []
        var after = ""
        while true {
            switch await exchange("GET", "/v2/blobs?after=\(after)&limit=\(page)", body: nil, contentType: nil) {
            case .failure(let answer): return .failure(FileFailureError(Self.fileFailure(answer)))
            case .success(let response):
                guard response.status == 200 else { return .failure(FileFailureError(Self.fileFailure(status: response.status, body: response.body))) }
                guard let json = try? JSON(parsing: response.body), let list = json["blobs"]?.array, let more = json["more"]?.bool, list.count <= page else {
                    return .failure(FileFailureError(.busy))
                }
                for item in list {
                    guard let hash = item["hash"]?.string, FileHash.isValid(hash), hash > after, let bytes = item["bytes"]?.int else { return .failure(FileFailureError(.busy)) }
                    after = hash
                    all.append(FileEntry(hash: hash, bytes: Int(clamping: bytes)))
                    if all.count > maxEntries { return .failure(FileFailureError(.busy)) }
                }
                if !more { return .success(all) }
                if list.isEmpty { return .failure(FileFailureError(.busy)) }
            }
        }
    }

    // MARK: Crescent Cloud

    /// Joins the vault on Crescent Cloud that an approval is for. Nothing is installed unless, in this order: the approval has not run out; a
    /// bootstrap answered to this very request is signed by the service key the account named; its membership chain still begins with the one the
    /// approving device saw, so the service has not rolled it back; and the core finds this phone's own record in that chain and opens the vault
    /// key from it. Except for the rollback check, this is what a joining computer does (`desktop_replica.cc`, `accept`).
    public func joinHosted(_ hub: HostedHub, record: JSON, membership: [JSON], expiresAt: Int64,
                           stillWanted: @Sendable () async -> Bool = { true }) async throws -> HostedJoin {
        guard !joining else { return .unreachable }
        joining = true
        defer { joining = false }
        guard hub.realm == realm, hosted == nil, attempt == nil, try await core.status()["vault"]?.string == nil else { return .unverified("NOT_READY") }
        guard expiresAt > clock() else { return .expired }
        guard let transport = transport(for: hub),
              case .success(let signed) = sign("GET", "/v2/bootstrap", body: nil, contentType: nil, joining: hub) else { return .unreachable }
        let response = await transport.send(signed.request)
        guard !Task.isCancelled, response.status != 0 else { return .unreachable }
        let answered: HTTPResponse
        switch Self.verify(response, requestSignature: signed.signature, hubKey: hub.publicKey) {
        case .success(let verified): answered = verified
        case .failure(let answer): return answer.unsigned ? .refused("UNAUTHORIZED") : .unverified("BAD_SIGNATURE")
        }
        guard let body = try? JSON(parsing: answered.body) else { return .unverified("BAD_REQUEST") }
        guard answered.status == 200 else { return .refused(body["error"]?.string ?? "UNAVAILABLE") }
        guard expiresAt > clock() else { return .expired }
        guard Self.checkpointProblem(body, cursor: 0) == nil, let live = body["membership"]?.array else { return .unverified("BAD_REQUEST") }
        guard !membership.isEmpty, live.count >= membership.count, Array(live.prefix(membership.count)) == membership else {
            return .unverified("BAD_MEMBERSHIP")
        }
        // (asked last, with the answer in hand: who asked may have signed out, or changed account, while the service was answering)
        guard await stillWanted() else { return .unreachable }
        // Which service this is comes first: a stop between the two writes leaves a phone with no vault, not a vault without its service.
        try await core.setAppValue(Data(hub.realm.rawValue.utf8), for: Self.realmKey)
        guard !Task.isCancelled else { return .unreachable }
        let accepted = try await core.acceptHostedMembership([
            "vault": .string(hub.vault), "hubPublicKey": .string(hub.publicKey.base64EncodedString()), "record": record, "membership": .array(live),
        ])
        guard accepted.isOK else { return .unverified(accepted.errorCode ?? "BAD_MEMBERSHIP") }
        adopt(hub)
        return .joined
    }

    /// The change hints of the vault on Crescent Cloud: one signed upgrade, then a message whenever the journal grew. Each element says "sync
    /// now": once when the connection is up and its answer is signed by the pinned key, then for every message. Nothing in a message is believed,
    /// and a connection whose upgrade that key did not sign is closed with nothing said. The stream ends when the connection does. `nil` for a
    /// phone that is not on Crescent Cloud. One connection at a time: a new one closes the last.
    public func watch() -> AsyncStream<Void>? {
        guard let hub = hosted, case .success(let signed) = sign("GET", "/v2/watch", body: nil, contentType: nil),
              let url = hub.socketURL(path: signed.request.path) else { return nil }
        var request = URLRequest(url: url)
        for (name, value) in signed.request.headers { request.setValue(value, forHTTPHeaderField: name) }
        socket?.close()
        let socket = makeSocket(request)
        self.socket = socket
        let key = hub.publicKey, signature = signed.signature
        return AsyncStream { continuation in
            let reader = Task {
                var trusted = false
                events: for await event in socket.connect() {
                    switch event {
                    case .opened(let status, let answer):
                        let headers = answer.map { ["crescent-hub-signature": $0] } ?? [:]
                        guard status == 101, case .success = Self.verify(HTTPResponse(status: status, headers: headers), requestSignature: signature, hubKey: key)
                        else { break events }
                        trusted = true
                        continuation.yield()
                    case .message:
                        if trusted { continuation.yield() }
                    case .closed:
                        break events
                    }
                }
                socket.close()
                continuation.finish()
            }
            continuation.onTermination = { _ in reader.cancel(); socket.close() }
        }
    }

    // MARK: Following a library that moved

    /// Goes where the published receipts of the library's moves say it went. The core verifies them link by link from the Hub key this phone
    /// pinned, and nothing else moves the pin. When the chain this phone knows is too short for them, it is asked of the place the last receipt
    /// names: Crescent Cloud, or a computer at one of `addresses`. What is queued stays queued and goes to the new place.
    public func follow(_ receipts: [JSON],
                       addresses: @Sendable (_ hubKey: Data) async -> [HubEndpoint] = { _ in [] }) async throws -> HostingFollow {
        let status = try await core.status()
        guard let vault = status["vault"]?.string, status["role"]?.string == "member" else { return .refused("NOT_READY") }
        guard !receipts.isEmpty else { return .unchanged }
        // Only where to ask for the chain is read from a receipt here; whether it holds is the core's to say.
        guard let last = receipts.last?["payload"], let destination = Self.key(last["destination"]), let source = Self.key(last["source"]),
              let member = last["member"]?.string else { return .refused("BAD_HOSTING_TRANSFER") }
        // The member of a move is a computer: the library left it (for Crescent Cloud) or arrived at it.
        if DeviceID.of(publicKey: source) == member {
            guard let realm else { return .refused("NOT_READY") }
            // Which service comes first: a stop between the two writes leaves a phone on its computer that remembers a service it does not use.
            try await core.setAppValue(Data(realm.rawValue.utf8), for: Self.realmKey)
        }
        var answer = try await core.acceptHostingMove(receipts: receipts, membership: [])
        if Self.wantsChain(answer) {
            var places: [(any HubHTTP, HTTPRequest)] = []
            if DeviceID.of(publicKey: source) == member {
                if let realm, let hub = HostedHub(realm: realm, vault: vault, publicKey: destination.base64EncodedString()), let transport = transport(for: hub),
                   case .success(let signed) = sign("GET", Self.chainTarget, body: nil, contentType: nil, joining: hub) {
                    places.append((transport, signed.request))
                }
            } else {
                for endpoint in await addresses(destination) {
                    guard let transport = transport(for: endpoint),
                          case .success(let signed) = sign("GET", Self.chainTarget, body: nil, contentType: nil,
                                                           idleTimeout: Self.reachWindow + Self.reachGrace, toComputer: true) else { continue }
                    places.append((transport, signed.request))
                }
            }
            var offered = false, refusal: String?
            for (transport, request) in places where Self.wantsChain(answer) {
                // The answer's signature is not looked at: this phone pins the old place's key. The chain needs none: every record in it is
                // signed, and the core takes only a chain that goes on from the one this phone knows.
                let response = await transport.send(request)
                let body = try? JSON(parsing: response.body)
                guard response.status == 200, let records = body?["membership"]?.array, !records.isEmpty else {
                    refusal = body?["error"]?.string ?? refusal
                    continue
                }
                offered = true
                answer = try await core.acceptHostingMove(receipts: receipts, membership: records)
            }
            if !offered { return .noChain(refusal: refusal) }
        }
        guard answer.isOK else { return .refused(answer.errorCode ?? "BAD_HOSTING_TRANSFER") }
        guard answer["moved"]?.bool == true else { return .unchanged }
        guard let key = Self.key(answer["hubPublicKey"]) else { return .refused("BAD_HOSTING_TRANSFER") }
        // Whatever is still on its way to or from the old place is not used.
        interrupt()
        ackedCursor = 0
        // (a computer's addresses are of the Hub before: a stop before this leaves them to be tried and not believed)
        var values: [String: Data?] = ["hub.key": nil, "hub.endpoint": nil, "hub.endpoints": nil, "pair.attempt": nil]
        attempt = nil
        if answer["to"]?.string == "cloud" {
            guard let realm, let hub = HostedHub(realm: realm, vault: vault, publicKey: key.base64EncodedString()) else { return .refused("NOT_READY") }
            adopt(hub)
            try await core.setAppValues(values)
            return .toCloud(hub)
        }
        hosted = nil
        hubKey = key
        endpoint = nil
        http = nil
        values["hub.key"] = key
        try await core.setAppValues(values)
        return .toComputer(hubKey: key)
    }

    private static let chainTarget = "/v2/handover"

    private static func wantsChain(_ answer: JSON) -> Bool { ["BAD_HOSTING_TRANSFER", "BAD_MEMBERSHIP"].contains(answer.errorCode ?? "") }

    /// A P-256 public key as the wire writes it.
    private static func key(_ value: JSON?) -> Data? {
        guard let data = value?.string.flatMap({ Data(base64Encoded: $0) }), data.count == 65 else { return nil }
        return data
    }

    // MARK: Pairing (SPEC 9.3)

    /// The code's `exp` (ms), or `nil` when the text cannot be read; the Hub says when it is over, this only stops a phone waiting for ever.
    private static func codeExpiry(_ code: String) -> Int64? {
        guard let range = code.range(of: "d="), var text = Optional(String(code[range.upperBound...])) else { return nil }
        text = text.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        while text.count % 4 != 0 { text += "=" }
        guard let data = Data(base64Encoded: text), let json = try? JSON(parsing: data) else { return nil }
        return json["exp"]?.int
    }

    /// From a scanned or typed code to a request the person approves on the desktop. The check number is the same six digits the desktop shows.
    /// The code's `ip` routes are tried in order, then, only if none answered, what `findMore` finds (the Hub Bonjour found, for a code with a `bonjour` route); an
    /// address answers for the Hub only if what it says is the Hub's pending answer under this code's secret (its MAC), so a stranger on a reused
    /// address is skipped and the next candidate is tried. Only addresses a Hub is reached on (private, tailnet, link-local, this device) are used.
    public func pairStart(code: String, deviceName: String, platform: String = "ios", findMore: (@Sendable () async -> [HubEndpoint])? = nil) async throws -> PairingProgress {
        let status = try await core.status()
        if status["role"]?.string == "member" || status["role"]?.string == "revoked" {
            return .failed(code: "ALREADY_PAIRED", message: "this phone is already paired with a desktop: disconnect it first")
        }
        let made = try await core.pairingMakeRequest(code: code, deviceName: deviceName, platform: platform)
        guard made.isOK, let request = made["request"], let hub = made["hubPublicKey"]?.string, let key = Data(base64Encoded: hub), key.count == 65 else {
            return .failed(code: made.errorCode ?? "BAD_REQUEST", message: made["message"]?.string ?? "that is not a Crescent pairing code")
        }
        var candidates: [HubEndpoint] = []
        for route in made["routes"]?.array ?? [] {
            if route["k"]?.string == "ip", let host = route["host"]?.string, let port = route["port"]?.int {
                let e = HubEndpoint(host: host, port: Int(clamping: port))
                if e.baseURL != nil, e.isLocalAddress { candidates.append(e) }
            }
        }
        let body = Data(try SyncCore.canonicalJSON(request.text).utf8)
        let pairRequest = HTTPRequest(method: "POST", path: "/v2/pair/request", headers: ["Content-Type": "application/json"], body: body)
        var answered: (transport: any HubHTTP, endpoint: HubEndpoint?, accepted: JSON)?
        var lastFailure: PairingProgress = .failed(code: "UNAVAILABLE", message: "the desktop did not answer")
        /// Tries each route in turn: the one that answers with the Hub's accepted answer, or the last thing that went wrong.
        func attemptRoutes(_ options: [(any HubHTTP, HubEndpoint?)]) async throws -> (route: (transport: any HubHTTP, endpoint: HubEndpoint?, accepted: JSON)?, failure: PairingProgress?) {
            var failure: PairingProgress?
            for (transport, candidate) in options {
                let response = await transport.send(pairRequest)
                guard response.status != 0 else { continue }
                guard response.status == 200 else {
                    let parsed = try? JSON(parsing: response.body)
                    failure = .failed(code: parsed?["error"]?.string ?? "UNAVAILABLE", message: parsed?["message"]?.string ?? "the desktop refused the request")
                    continue
                }
                let accepted = try await core.pairingAccept(response: String(decoding: response.body, as: UTF8.self))
                guard accepted.isOK else {
                    failure = .failed(code: accepted.errorCode ?? "BAD_REQUEST", message: accepted["message"]?.string ?? "the desktop's answer was not accepted")
                    continue
                }
                return ((transport, candidate, accepted), failure)
            }
            return (nil, failure)
        }
        var options: [(any HubHTTP, HubEndpoint?)] = candidates.compactMap { c in transport(for: c).map { ($0, c) } }
        if options.isEmpty, let http { options = [(http, endpoint)] }
        let first = try await attemptRoutes(options)
        answered = first.route
        if let failure = first.failure { lastFailure = failure }
        // None of the code's own addresses answered: look on the network (Bonjour), when the code says the Hub advertises itself
        if answered == nil, let findMore {
            let extra = await findMore().filter { $0.baseURL != nil && !candidates.contains($0) }
            let second = try await attemptRoutes(extra.compactMap { c in transport(for: c).map { ($0, c) } })
            answered = second.route
            if let failure = second.failure { lastFailure = failure }
            // only an address that answered is kept: a stranger's copy of the Hub's advertisement is not saved
            if let found = answered?.endpoint, extra.contains(found) { candidates.append(found) }
        }
        guard let answered, let id = answered.accepted["pairingId"]?.string else { return lastFailure }
        http = answered.transport
        endpoint = answered.endpoint
        let number = made["checkNumber"]?.string ?? ""
        let expires = Self.codeExpiry(code) ?? (clock() + 10 * 60 * 1000)
        let saved = Attempt(id: id, hubKey: key, endpoint: answered.endpoint, endpoints: candidates, checkNumber: number, expires: expires)
        attempt = saved
        attemptToken = UUID()
        try await core.setAppValue(try JSONEncoder().encode(saved), for: "pair.attempt")
        return .pending(checkNumber: number)
    }

    /// Writes what an approved pairing needs from now on, and ends the attempt, in one transaction.
    private func finish(_ saved: Attempt) async throws {
        var values: [String: Data?] = ["hub.key": saved.hubKey, "pair.attempt": nil]
        values["hub.endpoints"] = try JSONEncoder().encode(saved.endpoints)
        values["hub.endpoint"] = try saved.endpoint.map { try JSONEncoder().encode($0) }
        try await core.setAppValues(values)
        hubKey = saved.hubKey
        attempt = nil
        if let e = saved.endpoint { setEndpoint(e) }
    }

    /// Asks the Hub for its answer. When it is approved, the approval is installed and the pairing is finished before this returns; the caller
    /// then runs the first sync (the bootstrap). Safe against a `cancelPairing` that arrives while the answer is being read.
    public func pairPoll() async throws -> PairingProgress {
        guard let current = attempt else { return .failed(code: "NOT_READY", message: "no pairing in progress") }
        let token = attemptToken
        if clock() >= current.expires {
            if token == attemptToken { try await forget() }
            return .failed(code: "EXPIRED", message: "the pairing code ran out")
        }
        let response = await send(HTTPRequest(method: "GET", path: "/v2/pair/status?id=\(current.id)"))
        guard response.status != 0 else { return .failed(code: "UNAVAILABLE", message: "the desktop did not answer") }
        guard token == attemptToken else { return .failed(code: "CANCELLED", message: "pairing was cancelled") }
        let text = String(decoding: response.body, as: UTF8.self)
        guard response.status == 200 else {
            let parsed = try? JSON(parsing: response.body)
            return .failed(code: parsed?["error"]?.string ?? "UNAVAILABLE", message: parsed?["message"]?.string ?? "the desktop refused")
        }
        // From here the core may take the approval: whatever happens next, the final keys are written (see `finish`).
        let accepted = try await core.pairingAccept(response: text)
        guard accepted.isOK else { return .failed(code: accepted.errorCode ?? "BAD_REQUEST", message: accepted["message"]?.string ?? "the desktop's answer was not accepted") }
        switch accepted["state"]?.string {
        case "approved":
            try await finish(current)
            return .approved
        case "denied":
            if token == attemptToken { try await forget() }
            return .denied
        default:
            return .pending(checkNumber: current.checkNumber)
        }
    }

    /// Ends an unfinished pairing. Returns `false` when the Hub had already approved and the phone is paired (it is too late to cancel).
    public func cancelPairing() async throws -> Bool {
        attemptToken = UUID()
        let status = try await core.status()
        if status["role"]?.string == "member" || status["role"]?.string == "revoked" {
            if let saved = attempt { try await finish(saved) }
            return false
        }
        try await forget()
        return true
    }

    // MARK: Sync (SPEC 7.3a, 8.5)

    private func unanswered(_ answer: HubAnswer, _ what: String, into report: SyncReport = SyncReport()) -> SyncReport {
        var report = report
        report.ok = false
        if answer.unsigned {
            report.error = "UNAUTHORIZED"; report.message = "\(what): \(answer.message ?? "the Hub did not accept this phone's request")"
        } else {
            report.error = "UNAVAILABLE"; report.message = answer.message ?? "\(what): the desktop did not answer"
            report.unproven = answer.unproven
        }
        return report
    }

    /// The Hub, with its signature, said this phone is revoked: record it in the core (the same transition whichever call heard it).
    private func noteRevocation(_ answer: HubAnswer) async throws {
        if answer.errorCode == "DEVICE_REVOKED" { _ = try await core.outboxResult(commandID: "", receipt: answer.rawBody ?? "{}") }
    }

    /// Whether an authenticated answer to `POST /v2/ops` is a receipt (`{seq, duplicate}`, including `seq: 0` for a command already inside a
    /// snapshot) or a protocol error the core knows how to read; anything else must not mark the command delivered.
    private static func isReceiptOrError(_ answer: HubAnswer) -> Bool {
        guard let body = answer.body?.object else { return false }
        if answer.status == 200 { return (body["seq"]?.int ?? -1) >= 0 && body["duplicate"]?.bool != nil && body["error"] == nil }
        return body["error"]?.string != nil && answer.status >= 400
    }

    /// What a signed answer says when the library is not at this place any more: a computer's Hub that handed it on, or Crescent Cloud once it
    /// moved home or was retired.
    private func gone(_ answer: HubAnswer) -> String? {
        guard answer.status >= 400, let code = answer.errorCode else { return nil }
        return code == "HUB_MOVED" || (hosted != nil && ["NOT_FOUND", "VAULT_RETIRED"].contains(code)) ? code : nil
    }

    /// Why a bootstrap answer cannot be used by a phone at `cursor` (`hub_client.cc`, `BootstrapNow`): its journal is older than what the phone
    /// has already applied, or its checkpoint does not agree with its own head and snapshot. `nil` when it can.
    static func checkpointProblem(_ body: JSON, cursor: Int64) -> String? {
        guard let head = body["head"]?.int, head >= 0 else { return "UNAVAILABLE" }
        guard head >= cursor else { return "HUB_MISMATCH" }
        let snapshot = body["snapshot"]
        let checkpoint: Int64? = snapshot == nil || snapshot?.isNull == true ? 0 : snapshot?["upTo"]?.int
        guard let after = body["after"]?.int, after >= cursor, after <= head, checkpoint == after else { return "UNAVAILABLE" }
        return nil
    }

    private static func interrupted(_ report: SyncReport) -> SyncReport {
        var report = report
        report.ok = false; report.error = "CANCELLED"; report.message = "the account changed"
        return report
    }

    private func bootstrapNow(_ report: SyncReport) async throws -> SyncReport? {
        let asked = interruptions
        let answer = await call("GET", "/v2/bootstrap")
        guard asked == interruptions else { return Self.interrupted(report) }
        guard var body = answer.body?.object else { return unanswered(answer, "bootstrap", into: report) }
        var verified = report; verified.verified = true
        if let code = gone(answer) { verified.ok = false; verified.error = code; verified.gone = code; return verified }
        guard answer.status == 200 else {
            try await noteRevocation(answer)
            verified.ok = false; verified.error = answer.errorCode ?? "UNAVAILABLE"; verified.message = "bootstrap"
            return verified
        }
        if hosted != nil {
            let cursor = try await core.status()["cursor"]?.int ?? 0
            if let problem = Self.checkpointProblem(.object(body), cursor: cursor) {
                verified.ok = false; verified.error = problem; verified.message = "bootstrap"
                return verified
            }
        }
        body["ok"] = true
        let done = try await core.bootstrap(JSON.object(body).text)
        guard done.isOK else {
            verified.ok = false; verified.error = done.errorCode ?? "BAD_REQUEST"; verified.message = done["message"]?.string ?? "bootstrap"
            return verified
        }
        await ackCursor()
        return nil
    }

    private func ackCursor() async {
        guard let status = try? await core.status(), let cursor = status["cursor"]?.int else { return }
        let body = Data(((try? SyncCore.canonicalJSON(JSON.object(["seq": .int(cursor)]).text)) ?? "{}").utf8)
        let answer = await call("POST", "/v2/ack", body: body)
        if answer.status == 200, answer.authenticated { ackedCursor = cursor }  // otherwise the next sync asks again: the Hub holds compaction behind a device that never acknowledges
    }

    /// Pulls and applies the journal up to the Hub's head, acknowledges, then sends the outbox in `deviceSeq` order. Bootstraps first when
    /// pairing was accepted and the bootstrap has not happened yet, and again when the cursor fell behind the compaction.
    public func sync() async throws -> SyncReport {
        var report = SyncReport()
        var caughtUp = false, drained = false
        let asked = interruptions
        if try await core.status()["needsBootstrap"]?.bool == true, let failure = try await bootstrapNow(report) { return failure }
        var round = 0
        while round < limits.rounds && !drained {
            round += 1
            caughtUp = false
            var page = 0
            while page < limits.pages && !caughtUp {
                page += 1
                let status = try await core.status()
                let after = status["cursor"]?.int ?? 0
                let answer = await call("GET", "/v2/ops?after=\(after)&limit=1000")
                guard asked == interruptions else { return Self.interrupted(report) }
                guard let body = answer.body, body.object != nil else { return unanswered(answer, "pull", into: report) }
                report.verified = true
                if let code = gone(answer) { report.ok = false; report.error = code; report.gone = code; return report }
                if answer.status == 410 {  // STALE_CURSOR: the Hub compacted past us: start again from its snapshot
                    if let failure = try await bootstrapNow(report) { return failure }
                    continue
                }
                guard answer.status == 200 else {
                    try await noteRevocation(answer)
                    report.ok = false; report.error = body["error"]?.string ?? "UNAVAILABLE"; report.message = "pull"
                    return report
                }
                guard let entries = body["entries"]?.array, let head = body["head"]?.int else {
                    report.ok = false; report.error = "UNAVAILABLE"; report.message = "the answer to a pull is not well formed"
                    return report
                }
                if hosted != nil, head < after {   // an older journal than the one already applied (hub_client.cc): nothing is sent to it
                    report.ok = false; report.error = "HUB_MISMATCH"; report.message = "pull"
                    return report
                }
                if entries.isEmpty {
                    // An empty page is "nothing more" only when the Hub's head is not ahead of us; otherwise the answer is inconsistent and nothing is sent.
                    guard head <= after else {
                        report.ok = false; report.error = "UNAVAILABLE"; report.message = "the Hub says it has entries it did not send"
                        return report
                    }
                    if ackedCursor < after { await ackCursor() }   // a lost acknowledgment is sent again
                    caughtUp = true
                    break
                }
                let got = try await core.applyJournal(entries: JSON.object(["entries": .array(entries)]).text)
                guard got.isOK else { report.ok = false; report.error = got.errorCode ?? "BAD_REQUEST"; report.message = got["message"]?.string; return report }
                report.applied += Int(got["applied"]?.int ?? 0)
                let cursor = got["cursor"]?.int ?? after
                await ackCursor()
                if let blocked = got["blocked"], !blocked.isNull {   // an entry this version cannot read or verify: report it and send nothing
                    report.blocked = blocked
                    return report
                }
                guard cursor > after else {   // a page that moved nothing would loop for ever: refuse it before anything is sent
                    report.ok = false; report.error = "UNAVAILABLE"; report.message = "the Hub sent a page that does not move the journal forward"
                    return report
                }
                if cursor >= head { caughtUp = true }
            }
            if !caughtUp { report.more = true; break }   // the page budget ran out before the head: incomplete, nothing is sent yet
            let next = try await core.outboxNext(max: limits.batch)
            let envelopes = next["envelopes"]?.array ?? []
            if envelopes.isEmpty { drained = true; break }
            for envelope in envelopes {
                let body = Data(try SyncCore.canonicalJSON(envelope.text).utf8)
                let answer = await call("POST", "/v2/ops", body: body)
                guard asked == interruptions else { return Self.interrupted(report) }          // (not recorded: it is sent again, and the Hub takes it once)
                guard answer.authenticated, let receipt = answer.rawBody else { return unanswered(answer, "send", into: report) }
                report.verified = true
                if let code = gone(answer) { report.ok = false; report.error = code; report.gone = code; return report }
                // Only a real receipt or a protocol error is recorded: anything else must not advance the outbox.
                guard Self.isReceiptOrError(answer) else {
                    report.ok = false; report.error = "UNAVAILABLE"; report.message = "the Hub's answer to a command is not a receipt"
                    return report
                }
                let outcome = try await core.outboxResult(commandID: envelope["commandId"]?.string ?? "", receipt: receipt)
                report.sent += 1
                switch outcome["action"]?.string {
                case "done": continue
                case "stop": report.stopped = answer.body
                case "retry":
                    report.retry = true
                    // (a vault paused for a move takes no write: that wait is not the same as a busy Hub, and the screens say which it is)
                    if answer.errorCode == "MOVE_IN_PROGRESS" { report.error = "MOVE_IN_PROGRESS" }
                default: break   // "pull" or "reseal": the journal or the epoch moved; the next round starts from there
                }
                break
            }
            if report.stopped != nil || report.retry { break }
            if round == limits.rounds { report.more = true }
        }
        report.complete = caughtUp && drained && !report.retry && report.stopped == nil
        return report
    }

    /// Checkpoint and ship a snapshot (a phone does this rarely).
    public func putSnapshot() async throws -> Bool {
        let snapshot = try await core.snapshot()
        guard snapshot.isOK, let inner = snapshot["snapshot"] else { return false }
        let body = Data(try SyncCore.canonicalJSON(inner.text).utf8)
        return await call("PUT", "/v2/snapshot", body: body).status == 200
    }
}
