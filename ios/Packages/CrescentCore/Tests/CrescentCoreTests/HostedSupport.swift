import CryptoKit
import Foundation
import XCTest
@testable import CrescentCore

// Stand-ins for Crescent Cloud, used by the tests of this package and by the app's (ios/project.yml lists this file for the app's).

/// A phone with a key and no vault, the vault it was approved for (made by a computer's core), and the service that holds it.
final class HostedClock: @unchecked Sendable {
    private let lock = NSLock()
    private var value: Int64 = 1_000_000
    var now: Int64 {
        get { lock.lock(); defer { lock.unlock() }; return value }
        set { lock.lock(); value = newValue; lock.unlock() }
    }
}

struct HostedFixture {
    let phone: SyncCore
    let phoneCrypto: CryptoProvider
    let phoneHandle: UInt64
    let phoneID: String
    let desktop: SyncCore
    let service: HostedService
    let hub: HostedHub
    /// What the approving computer sent: this phone's record, and the chain as it then was.
    let record: JSON
    let membership: [JSON]
    let clock = HostedClock()

    static func newProfile(_ id: String, _ name: String) -> JSON {
        ["actor": ["type": "user"], "ops": [["op": "node.create", "id": .string(id), "type": "profile", "parent": "root", "pos": "i", "meta": ["name": .string(name)]]]]
    }

    /// `scalar`: the phone's private key, for a test whose phone already has one (the approval is made for it).
    static func make(scalar given: Data? = nil) async throws -> HostedFixture {
        let dcrypto = CryptoProvider(), pcrypto = CryptoProvider(), scrypto = CryptoProvider()
        let scalar = given ?? P256.Signing.PrivateKey().rawRepresentation
        let dkey = dcrypto.generateSoftwareKey(), pkey = try pcrypto.importScalar(scalar), skey = scrypto.generateSoftwareKey()
        let desktop = try await SyncCore.open(crypto: dcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        let phone = try await SyncCore.open(crypto: pcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await desktop.setDeviceKey(handle: dkey.handle, publicKey: dkey.publicKey)
        let set = try await phone.setDeviceKey(handle: pkey.handle, publicKey: pkey.publicKey)
        let journal = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        let created = try await desktop.createVault()
        let record = try XCTUnwrap(created["record"])
        let madeVault = try await journal.call("createVault", args: [record], now: 1_000_000)
        precondition(madeVault.isOK, madeVault.text)
        let kit = try await desktop.createRecoveryKit()
        let added = try await journal.call("appendMember", args: [kit["record"]!], now: 1_000_000)
        precondition(added.isOK, added.text)
        let vault = try XCTUnwrap(record["vault"]?.string)
        let service = HostedService(journal: journal, crypto: scrypto, handle: skey.handle, vault: vault,
                                    device: set["device"]!.string!, devicePublicKey: pkey.publicKey)
        try await sync(desktop, with: journal)
        _ = try await desktop.confirmKitSaved()
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: vault, publicKey: skey.publicKey.base64EncodedString()))
        let grant = try await approve(desktop: desktop, journal: journal, scalar: scalar, device: set["device"]!.string!)
        return HostedFixture(phone: phone, phoneCrypto: pcrypto, phoneHandle: pkey.handle, phoneID: set["device"]!.string!, desktop: desktop,
                             service: service, hub: hub, record: grant.record, membership: grant.membership)
    }

    private static func sync(_ desktop: SyncCore, with journal: SyncHub) async throws {
        let status = try await desktop.status()
        let pulled = try await journal.call("pull", args: [status["device"]!, status["cursor"] ?? 0, 1000], now: 1_000_000)
        _ = try await desktop.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
    }

    /// The computer approves a device by its key. The record is made the way a pairing approval makes one, with a second core that holds its own copy of
    /// the key (a core releases its key handle when it goes), so the device under test stays untouched.
    private static func approve(desktop: SyncCore, journal: SyncHub, scalar: Data, device: String) async throws -> (record: JSON, membership: [JSON]) {
        let crypto = CryptoProvider(), key = try crypto.importScalar(scalar)
        let shadow = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await shadow.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let begun = try await desktop.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        let made = try await shadow.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Phone", platform: "ios")
        let requested = try await desktop.pairingRequest(made["request"]!.text, now: 1_000_100)
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.pairingDecide(id: id, approve: true, now: 1_000_200)
        let record = try XCTUnwrap(decided["record"])
        let added = try await journal.call("appendMember", args: [record], now: 1_000_000)
        precondition(added.isOK, added.text)
        _ = try await desktop.pairingPublish(id: id)
        try await sync(desktop, with: journal)
        let boot = try await journal.call("bootstrap", args: [.string(device)], now: 1_000_000)
        return (record, try XCTUnwrap(boot["membership"]?.array))
    }

    /// Another device's approval in the same vault.
    func approveAnotherDevice() async throws -> (record: JSON, membership: [JSON]) {
        let key = P256.Signing.PrivateKey()
        return try await Self.approve(desktop: desktop, journal: service.journal, scalar: key.rawRepresentation,
                                      device: DeviceID.of(publicKey: key.publicKey.x963Representation))
    }

    func syncDesktop() async throws { try await Self.sync(desktop, with: service.journal) }

    /// The vault's computer makes a change and the service's journal takes it.
    func desktopWrites(_ command: JSON) async throws {
        _ = try await desktop.command(command)
        for envelope in try await desktop.outboxNext(max: 100)["envelopes"]?.array ?? [] {
            let receipt = try await service.journal.call("append", args: [envelope], now: 1_000_000)
            _ = try await desktop.outboxResult(commandID: envelope["commandId"]?.string ?? "", receipt: receipt.text)
        }
        try await syncDesktop()
    }

    func client(realm: HostedRealm? = .production, sockets: FakeSockets? = nil) -> HubClient {
        HubClient(core: phone, crypto: phoneCrypto, keyHandle: phoneHandle, deviceID: phoneID, realm: realm,
                  makeHosted: { [service] _ in service },
                  makeSocket: { [sockets] in
                      if let sockets { return sockets.make($0) }
                      return URLSessionHubSocket(request: $0)
                  },
                  clock: { [clock] in clock.now })
    }

    /// Joins with the approval as it was given, and fails the test if that did not work.
    func joined(_ client: HubClient, file: StaticString = #filePath, line: UInt = #line) async throws {
        let outcome = try await join(client)
        XCTAssertEqual(outcome, .joined, file: file, line: line)
    }

    func join(_ client: HubClient, hub named: HostedHub? = nil, record other: JSON? = nil, membership chain: [JSON]? = nil,
              expiresAt: Int64? = nil) async throws -> HostedJoin {
        try await client.joinHosted(named ?? hub, record: other ?? record, membership: chain ?? membership, expiresAt: expiresAt ?? clock.now + 600_000)
    }
}

/// Crescent Cloud's side of SPEC 10 for one vault and one device: it takes only requests whose signature covers the whole `/v2/vaults/<vault>` path,
/// answers from the native Hub, and signs every answer with its own key. `rule` lets a test put another answer in.
final class HostedService: HubHTTP, @unchecked Sendable {
    enum Reply { case signed(Int, String), unsigned(Int, String), raw(HTTPResponse), unreachable }

    let journal: SyncHub
    let crypto: CryptoProvider
    let handle: UInt64
    private let vault: String
    private let device: String
    private let devicePublicKey: Data
    private let lock = NSLock()
    private var stored: [HTTPRequest] = []
    private var refused = 0
    private var replaced: (@Sendable (HTTPRequest) -> Reply?)?
    private var hook: (@Sendable (HTTPRequest) -> Void)?
    private var meanwhile: (@Sendable (HTTPRequest) async -> Void)?
    private var anyVault = false
    private var lose = false
    private var dropped: HTTPResponse?

    init(journal: SyncHub, crypto: CryptoProvider, handle: UInt64, vault: String, device: String, devicePublicKey: Data) {
        self.journal = journal; self.crypto = crypto; self.handle = handle; self.vault = vault; self.device = device; self.devicePublicKey = devicePublicKey
    }

    private func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
    var requests: [HTTPRequest] { locked { stored } }
    /// Requests the service would not take: a wrong path or signature.
    var rejected: Int { locked { refused } }
    var rule: (@Sendable (HTTPRequest) -> Reply?)? { get { locked { replaced } } set { locked { replaced = newValue } } }
    var before: (@Sendable (HTTPRequest) -> Void)? { get { locked { hook } } set { locked { hook = newValue } } }
    /// Run while the answer is on its way.
    var during: (@Sendable (HTTPRequest) async -> Void)? { get { locked { meanwhile } } set { locked { meanwhile = newValue } } }
    var answersAnyVault: Bool { get { locked { anyVault } } set { locked { anyVault = newValue } } }
    var loseNextAnswer: Bool { get { locked { lose } } set { locked { lose = newValue } } }
    var lost: HTTPResponse? { locked { dropped } }

    private static func hex(_ data: Data) -> String { SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined() }

    private func signed(_ status: Int, _ body: String, for request: HTTPRequest) -> HTTPResponse {
        let data = Data(body.utf8)
        let text = ["crescent/v2/response", request.headers["Crescent-Signature"] ?? "", String(status), Self.hex(data)].joined(separator: "\n")
        let signature = (try? crypto.sign(handle: handle, message: Data(text.utf8)))?.base64EncodedString() ?? ""
        return HTTPResponse(status: status, headers: ["crescent-hub-signature": signature], body: data)
    }

    func bootstrapBody() async throws -> String {
        try await journal.call("bootstrap", args: [.string(device)], now: 1_000_000).text
    }

    private func isSignedByTheDevice(_ request: HTTPRequest) -> Bool {
        guard let signature = request.headers["Crescent-Signature"].flatMap({ Data(base64Encoded: $0) }),
              let timestamp = request.headers["Crescent-Timestamp"], let nonce = request.headers["Crescent-Nonce"], request.headers["Crescent-Device"] == device else { return false }
        let text = ["crescent/v2/request", request.method, request.path, Self.hex(request.body), timestamp, nonce, device].joined(separator: "\n")
        return CryptoProvider.verify(publicKey: devicePublicKey, message: Data(text.utf8), signature: signature)
    }

    func send(_ request: HTTPRequest) async -> HTTPResponse {
        locked { stored.append(request) }
        before?(request)
        if let reply = rule?(request) {
            switch reply {
            case .signed(let status, let body): return signed(status, body, for: request)
            case .unsigned(let status, let body): return HTTPResponse(status: status, headers: [:], body: Data(body.utf8))
            case .raw(let response): return response
            case .unreachable: return .unreachable
            }
        }
        let call: String
        if let range = request.path.range(of: "^/v2/vaults/[A-Za-z0-9_-]{22}", options: .regularExpression),
           answersAnyVault || request.path[range] == "/v2/vaults/\(vault)", isSignedByTheDevice(request) {
            call = String(request.path[range.upperBound...])
        } else {
            locked { refused += 1 }
            return HTTPResponse(status: 401, headers: [:], body: Data(#"{"error":"UNAUTHORIZED"}"#.utf8))
        }
        let response = signed(200, await answer(request, call), for: request)
        await during?(request)
        if loseNextAnswer { locked { lose = false; dropped = response }; return .unreachable }
        return response
    }

    private func answer(_ request: HTTPRequest, _ call: String) async -> String {
        let now: Int64 = 1_000_000
        let parts = URLComponents(string: call)
        let body = (try? JSON(parsing: request.body)) ?? .null
        do {
            switch (request.method, parts?.path ?? "") {
            case ("GET", "/v2/bootstrap"): return try await bootstrapBody()
            case ("GET", "/v2/ops"):
                let query = Dictionary(uniqueKeysWithValues: (parts?.queryItems ?? []).map { ($0.name, Int64($0.value ?? "") ?? 0) })
                return try await journal.call("pull", args: [.string(device), .int(query["after"] ?? 0), .int(query["limit"] ?? 1000)], now: now).text
            case ("POST", "/v2/ops"): return try await journal.call("append", args: [body], now: now).text
            case ("POST", "/v2/ack"): return try await journal.call("ack", args: [.string(device), body], now: now).text
            default: return "{}"
            }
        } catch {
            return #"{"error":"UNAVAILABLE"}"#
        }
    }
}

/// Change sockets that say what a test tells them to, once connected.
final class FakeSocket: HubSocket, @unchecked Sendable {
    private let events: [HubSocketEvent]
    private let staysOpen: Bool
    private let lock = NSLock()
    private var closed = false
    private var open: AsyncStream<HubSocketEvent>.Continuation?
    var isClosed: Bool { lock.lock(); defer { lock.unlock() }; return closed }

    /// `staysOpen`: the connection lasts after `events`, until it is closed.
    init(events: [HubSocketEvent], staysOpen: Bool = false) { self.events = events; self.staysOpen = staysOpen }

    func connect() -> AsyncStream<HubSocketEvent> {
        AsyncStream { continuation in
            for event in events { continuation.yield(event) }
            lock.lock()
            let kept = staysOpen && !closed
            if kept { open = continuation }
            lock.unlock()
            if !kept { continuation.finish() }
        }
    }

    func close() {
        lock.lock()
        closed = true
        let kept = open
        open = nil
        lock.unlock()
        kept?.finish()
    }
}

final class FakeSockets: @unchecked Sendable {
    private let crypto: CryptoProvider
    private let handle: UInt64
    private let script: @Sendable (String) -> [HubSocketEvent]
    private let staysOpen: Bool
    private let lock = NSLock()
    private var sockets: [FakeSocket] = []
    private var asked: [URLRequest] = []
    var made: [FakeSocket] { lock.lock(); defer { lock.unlock() }; return sockets }
    var requests: [URLRequest] { lock.lock(); defer { lock.unlock() }; return asked }

    /// `script` is given the upgrade's signature (SPEC 10.2: over the request's signature, status 101 and an empty body), made by this key.
    init(crypto: CryptoProvider, handle: UInt64, staysOpen: Bool = false, script: @escaping @Sendable (String) -> [HubSocketEvent]) {
        self.crypto = crypto; self.handle = handle; self.staysOpen = staysOpen; self.script = script
    }

    func make(_ request: URLRequest) -> FakeSocket {
        let empty = SHA256.hash(data: Data()).map { String(format: "%02x", $0) }.joined()
        let text = ["crescent/v2/response", request.value(forHTTPHeaderField: "Crescent-Signature") ?? "", "101", empty].joined(separator: "\n")
        let signature = (try? crypto.sign(handle: handle, message: Data(text.utf8)))?.base64EncodedString() ?? ""
        let socket = FakeSocket(events: script(signature), staysOpen: staysOpen)
        lock.lock(); sockets.append(socket); asked.append(request); lock.unlock()
        return socket
    }
}
