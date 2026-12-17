import CryptoKit
import Foundation
import XCTest
@testable import CrescentCore

/// Following a library that moved (`HubClient.follow`). The keys, the chain and the signed receipts are the protocol's vectors
/// (`vectors/hosting-transfer.json`): their `phone1` is this phone, `cloud` the service it syncs with and `desktop` the computer the library moves
/// to and from. The receipts are `up` (the computer to the service) and `home` (the service to the computer).
final class HostingFollowTests: XCTestCase {

    func testAPhoneOnTheServiceFollowsTheLibraryToTheComputerAndSendsWhatWaitedOnce() async throws {
        let f = try await Vectors.joined()
        _ = try await f.core.command(HostedFixture.newProfile("waiting", "Made while the library was moving"))
        f.cloud.gone = true          // the retired vault: it answers, and signs nothing
        var report = try await f.client.sync()
        XCTAssertTrue(!report.ok && report.unproven && !report.verified, "\(report)")
        XCTAssertEqual(report.sent, 0)

        let followed = try await f.client.follow([f.vectors.up, f.vectors.home])
        XCTAssertEqual(followed, .toComputer(hubKey: f.vectors.key("desktop")))
        var status = try await f.core.status()
        XCTAssertEqual(status["hostedHub"]?.bool, false)
        XCTAssertEqual(status["hubPublicKey"]?.string, f.vectors.key("desktop").base64EncodedString())
        XCTAssertEqual(status["outbox"]?.int, 1, "nothing that waited is lost")
        var hosted = await f.client.hosted
        XCTAssertNil(hosted)

        let computer = ScriptedPlace(signer: f.vectors.privateKey("desktop"), prefix: "")
        await f.client.use(computer)
        report = try await f.client.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        report = try await f.client.sync()
        XCTAssertEqual(computer.sent.count, 1, "the edit reached the computer once")
        status = try await f.core.status()
        XCTAssertEqual(status["outbox"]?.int, 0)
        XCTAssertTrue(computer.requests.allSatisfy { !$0.path.hasPrefix("/v2/vaults/") }, "a computer is not asked for the service's paths")

        // the next launch starts where the library is, from the core's pin: even one that stopped before the app wrote its own values beside it
        try await f.core.setAppValue(f.vectors.key("cloud"), for: "hub.key")
        let again = f.newClient()
        try await again.restore()
        hosted = await again.hosted
        let key = await again.hubKey
        XCTAssertNil(hosted)
        XCTAssertEqual(key, f.vectors.key("desktop"))
    }

    func testAPhoneOnTheComputerFollowsTheLibraryToTheServiceAndTheNextLaunchStaysThere() async throws {
        let f = try await Vectors.joined(to: "desktop")          // a phone whose pin is the computer's
        let followed = try await f.client.follow([f.vectors.up])
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: f.vectors.vault, publicKey: f.vectors.key("cloud").base64EncodedString()))
        XCTAssertEqual(followed, .toCloud(hub))
        let status = try await f.core.status()
        XCTAssertEqual(status["hostedHub"]?.bool, true)
        XCTAssertEqual(status["hubPublicKey"]?.string, hub.publicKey.base64EncodedString())

        let report = try await f.client.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        XCTAssertTrue(f.cloud.requests.contains { $0.path.hasPrefix("/v2/vaults/\(f.vectors.vault)/v2/ops") })
        let again = f.newClient()
        try await again.restore()
        let adopted = await again.hosted
        XCTAssertEqual(adopted, hub)
    }

    func testOnlyReceiptsThatVerifyFromThePinnedKeyMoveThePin() async throws {
        let f = try await Vectors.joined()
        let pinned = f.vectors.key("cloud").base64EncodedString()
        var forged = try XCTUnwrap(f.vectors.home.object)
        var payload = try XCTUnwrap(forged["payload"]?.object)
        payload["destination"] = .string(f.vectors.key("stranger").base64EncodedString())
        forged["payload"] = .object(payload)
        // the service's answer for the chain is as unproven as anyone's: a chain offered does not make a receipt hold
        f.cloud.chain = f.vectors.chain
        for receipts in [[f.vectors.up, .object(forged)], [JSON.object(forged)], [.object(["payload": .object(payload)])]] {
            let followed = try await f.client.follow(receipts, addresses: { _ in [] })
            switch followed {
            case .refused, .noChain: break
            default: XCTFail("\(followed)")
            }
            let status = try await f.core.status()
            XCTAssertEqual(status["hubPublicKey"]?.string, pinned)
            XCTAssertEqual(status["hostedHub"]?.bool, true)
            let hosted = await f.client.hosted
            XCTAssertEqual(hosted?.publicKey, f.vectors.key("cloud"))
        }
    }

    func testReceiptsThatEndWhereThePhoneLooksChangeNothing() async throws {
        let f = try await Vectors.joined()
        let before = f.cloud.requests.count
        for receipts in [[], [f.vectors.up]] {
            let followed = try await f.client.follow(receipts)
            XCTAssertEqual(followed, .unchanged)
        }
        XCTAssertEqual(f.cloud.requests.count, before, "nothing is asked of the vault")
    }

    func testTheChainIsAskedOfTheComputerWhenTheOneKnownIsNotEnoughAndWithoutAnAddressNothingChanges() async throws {
        let f = try await Vectors.joined()
        // (a receipt the chain this phone knows cannot carry: made under a fourth record)
        var later = try XCTUnwrap(f.vectors.home.object)
        var payload = try XCTUnwrap(later["payload"]?.object)
        payload["membershipIndex"] = 4
        later["payload"] = .object(payload)
        var followed = try await f.client.follow([f.vectors.up, .object(later)])
        XCTAssertEqual(followed, .noChain(refusal: nil))
        let asked = Asked()
        followed = try await f.client.follow([f.vectors.up, .object(later)], addresses: { key in
            asked.note(key)
            return []
        })
        XCTAssertEqual(asked.keys, [f.vectors.key("desktop")], "the address asked for is that of the computer the last receipt names")
        XCTAssertEqual(followed, .noChain(refusal: nil))
        let status = try await f.core.status()
        XCTAssertEqual(status["hubPublicKey"]?.string, f.vectors.key("cloud").base64EncodedString())
    }

    func testAPhoneWithoutAServiceDoesNotFollowToOne() async throws {
        let f = try await Vectors.joined(to: "desktop", realm: nil)
        let followed = try await f.client.follow([f.vectors.up])
        XCTAssertEqual(followed, .refused("NOT_READY"))
        let status = try await f.core.status()
        XCTAssertEqual(status["hubPublicKey"]?.string, f.vectors.key("desktop").base64EncodedString())
    }

    func testASignedAnswerThatTheComputerHandedTheLibraryOnStopsThePassAndKeepsWhatWaits() async throws {
        let f = try await Vectors.joined()
        _ = try await f.client.follow([f.vectors.up, f.vectors.home])
        _ = try await f.core.command(HostedFixture.newProfile("waiting", "Waiting"))
        let computer = ScriptedPlace(signer: f.vectors.privateKey("desktop"), prefix: "")
        await f.client.use(computer)
        _ = try await f.client.sync()          // (the bootstrap, and the edit goes)
        _ = try await f.core.command(HostedFixture.newProfile("second", "Second"))
        computer.moved = true
        let report = try await f.client.sync()
        XCTAssertEqual(report.gone, "HUB_MOVED", "\(report)")
        XCTAssertNil(report.stopped, "a move is not the Hub refusing the edit")
        XCTAssertFalse(report.finishedCleanly)
        let status = try await f.core.status()
        XCTAssertEqual(status["outbox"]?.int, 1)
    }
}

private final class Asked: @unchecked Sendable {
    private let lock = NSLock()
    private var stored: [Data] = []
    var keys: [Data] { lock.lock(); defer { lock.unlock() }; return stored }
    func note(_ key: Data) { lock.lock(); stored.append(key); lock.unlock() }
}

/// The vectors' vault with this phone in it, on the place whose key it pins.
private struct Vectors {
    let json: JSON
    var vault: String { json["vault"]!.string! }
    var chain: [JSON] { json["chains"]!["base"]!.array! }
    var up: JSON { json["records"]!["up"]! }
    var home: JSON { json["records"]!["home"]! }
    func key(_ name: String) -> Data { Data(base64Encoded: Data(TestSupport.hex(json["secretKeys"]![name]!["publicKey"]!.string!)).base64EncodedString())! }
    func privateKey(_ name: String) -> P256.Signing.PrivateKey {
        try! P256.Signing.PrivateKey(rawRepresentation: TestSupport.hex(json["secretKeys"]![name]!["privateKey"]!.string!))
    }

    struct Joined {
        let vectors: Vectors
        let core: SyncCore
        let crypto: CryptoProvider
        let handle: UInt64
        let device: String
        let client: HubClient
        /// The place the phone joined: it answers as Crescent Cloud does, with the vault in its paths.
        let cloud: ScriptedPlace
        let realm: HostedRealm?

        func newClient() -> HubClient {
            HubClient(core: core, crypto: crypto, keyHandle: handle, deviceID: device, realm: realm, makeHosted: { [cloud] _ in cloud })
        }
    }

    /// Enrols the phone as an approved device of a vault whose Hub key is `to` (the service's, unless a computer's is named), and bootstraps it.
    static func joined(to: String = "cloud", realm: HostedRealm? = .production) async throws -> Joined {
        let vectors = Vectors(json: try TestSupport.vector("hosting-transfer.json"))
        let crypto = CryptoProvider()
        let key = try crypto.importScalar(TestSupport.hex(vectors.json["secretKeys"]!["phone1"]!["privateKey"]!.string!))
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let device = try XCTUnwrap(set["device"]?.string)
        let record = try XCTUnwrap(vectors.chain.first { $0["device"]?.string == device })
        let accepted = try await core.acceptHostedMembership([
            "vault": .string(vectors.vault), "hubPublicKey": .string(vectors.key(to).base64EncodedString()), "record": record,
            "membership": .array(vectors.chain),
        ])
        XCTAssertTrue(accepted.isOK, accepted.text)
        let cloud = ScriptedPlace(signer: vectors.privateKey("cloud"), prefix: "/v2/vaults/\(vectors.vault)")
        cloud.chain = vectors.chain
        if to == "cloud", realm != nil { try await core.setAppValue(Data(HostedRealm.production.rawValue.utf8), for: HubClient.realmKey) }
        let client = HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: device, realm: realm, makeHosted: { [cloud] _ in cloud })
        let joined = Joined(vectors: vectors, core: core, crypto: crypto, handle: key.handle, device: device, client: client, cloud: cloud, realm: realm)
        if to == "cloud" {
            try await client.restore()
            let report = try await client.sync()
            XCTAssertTrue(report.ok, "\(report)")
        } else {
            // The computer's Hub: the same answers, at its own paths and under its key.
            let computer = ScriptedPlace(signer: vectors.privateKey(to), prefix: "")
            computer.chain = vectors.chain
            await client.pinHubKey(vectors.key(to))
            await client.use(computer)
            let report = try await client.sync()
            XCTAssertTrue(report.ok, "\(report)")
        }
        return joined
    }
}

/// A Hub as far as these tests need one: an empty journal that takes what is sent, every answer signed with its key.
private final class ScriptedPlace: HubHTTP, @unchecked Sendable {
    private let signer: P256.Signing.PrivateKey
    private let prefix: String
    private let lock = NSLock()
    private var stored: [HTTPRequest] = []
    private var accepted: [HTTPRequest] = []
    private var flags = (gone: false, moved: false)
    private var records: [JSON] = []

    init(signer: P256.Signing.PrivateKey, prefix: String) { self.signer = signer; self.prefix = prefix }

    private func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
    var requests: [HTTPRequest] { locked { stored } }
    /// The commands it took.
    var sent: [HTTPRequest] { locked { accepted } }
    /// Retired: it answers, and signs nothing.
    var gone: Bool { get { locked { flags.gone } } set { locked { flags.gone = newValue } } }
    /// Handed on: every answer is a signed HUB_MOVED.
    var moved: Bool { get { locked { flags.moved } } set { locked { flags.moved = newValue } } }
    var chain: [JSON] { get { locked { records } } set { locked { records = newValue } } }

    private func signed(_ status: Int, _ body: JSON, for request: HTTPRequest) -> HTTPResponse {
        let data = Data(body.text.utf8)
        let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        let text = ["crescent/v2/response", request.headers["Crescent-Signature"] ?? "", String(status), digest].joined(separator: "\n")
        let signature = try! signer.signature(for: Data(text.utf8)).rawRepresentation.base64EncodedString()
        return HTTPResponse(status: status, headers: ["crescent-hub-signature": signature], body: data)
    }

    func send(_ request: HTTPRequest) async -> HTTPResponse {
        locked { stored.append(request) }
        if gone { return HTTPResponse(status: 404, headers: [:], body: Data(#"{"ok":false,"error":"NOT_FOUND"}"#.utf8)) }
        if moved { return signed(410, ["ok": false, "error": "HUB_MOVED"], for: request) }
        guard request.path.hasPrefix(prefix) else { return .unreachable }
        let call = String(request.path.dropFirst(prefix.count))
        switch (request.method, call.split(separator: "?").first.map(String.init) ?? call) {
        case ("GET", "/v2/bootstrap"): return signed(200, ["ok": true, "membership": .array(chain), "head": 0, "after": 0, "snapshot": .null], for: request)
        case ("GET", "/v2/handover"): return signed(200, ["ok": true, "v": 2, "moves": [], "membership": .array(chain)], for: request)
        case ("GET", "/v2/ops"): return signed(200, ["ok": true, "entries": [], "head": 0], for: request)
        case ("POST", "/v2/ack"): return signed(200, ["ok": true], for: request)
        case ("POST", "/v2/ops"):
            locked { accepted.append(request) }
            return signed(200, ["seq": .int(Int64(sent.count)), "duplicate": false], for: request)
        default: return signed(404, ["ok": false, "error": "NOT_FOUND"], for: request)
        }
    }
}
