import CryptoKit
import Foundation
import XCTest
@testable import CrescentCore

/// The phone's client against the real sync Worker under local workerd. `packages/cloud/worker/phone-interop.test.mjs` runs it: it sets
/// CRESCENT_PHONE_INTEROP to the address where it serves the Worker and a computer's Hub and, under `/test/`, plays the computer and the accounts
/// service. Skipped otherwise.
final class HostedWorkerTests: XCTestCase {
    /// A new phone: its key, its core and its client, pointed at the local server.
    private struct Phone {
        let local: URL
        let publicKey: Data
        let device: String
        let core: SyncCore
        let client: HubClient

        /// The computer's Hub, when the library is there.
        var computer: HubEndpoint { HubEndpoint(host: "127.0.0.1", port: local.port ?? 0) }
        func ask(_ path: String, _ body: JSON = [:]) async throws -> JSON { try await HostedWorkerTests.ask(local, path, body) }
        /// The ids in the tree the computer holds.
        func theirs() async throws -> [String] { try await ask("pins")["ids"]?.array?.compactMap(\.string) ?? [] }
        func pin(_ id: String) async throws {
            let result = try await core.command(["actor": ["type": "user"], "ops": [[
                "op": "node.create", "id": .string(id), "type": "pin", "parent": "fav:profile1", "pos": "w",
                "content": ["url": .string("https://example.com/" + id), "title": .string(id)]]]])
            XCTAssertTrue(result.isOK, result.text)
        }
        func waiting() async throws -> Int64 { try await core.status()["outbox"]?.int ?? -1 }
    }

    /// What the test asks of the computer and of the accounts service.
    private static func ask(_ local: URL, _ path: String, _ body: JSON = [:]) async throws -> JSON {
        var request = URLRequest(url: local.appendingPathComponent("test/" + path))
        request.httpMethod = "POST"
        request.httpBody = Data(body.text.utf8)
        request.timeoutInterval = 120          // (a move of the whole library takes many steps)
        let (data, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200, path)
        return try JSON(parsing: data)
    }

    private func newPhone() async throws -> Phone {
        guard let address = ProcessInfo.processInfo.environment["CRESCENT_PHONE_INTEROP"], let local = URL(string: address) else {
            throw XCTSkip("Run through packages/cloud/worker/phone-interop.test.mjs")
        }
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let device = try XCTUnwrap(set["device"]?.string)
        // The real addresses, pointed at the local Worker: the signatures are over paths, which stay as they are.
        let client = HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: device, realm: .production,
                               makeHosted: { _ in URLSessionHubHTTP(base: local) },
                               makeSocket: { request in
                                   var here = request
                                   var parts = URLComponents(url: request.url!, resolvingAgainstBaseURL: false)!
                                   parts.scheme = "ws"; parts.host = local.host; parts.port = local.port
                                   here.url = parts.url
                                   return URLSessionHubSocket(request: here)
                               })
        return Phone(local: local, publicKey: key.publicKey, device: device, core: core, client: client)
    }

    /// A new phone that joins the vault the computer made on Crescent Cloud, and syncs once.
    private func joinedPhone() async throws -> (Phone, HostedHub) {
        let phone = try await newPhone()
        let named = try await phone.ask("hub")
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: try XCTUnwrap(named["vault"]?.string),
                                          publicKey: try XCTUnwrap(named["hubPublicKey"]?.string)))
        let nonce = (0..<16).map { _ in String(format: "%02x", UInt8.random(in: 0...255)) }.joined()
        let approval = try await phone.ask("approve", ["device": .string(phone.device), "nonce": .string(nonce),
                                                       "publicKey": .string(phone.publicKey.base64EncodedString())])
        let record = try XCTUnwrap(approval["record"], approval.text)
        let membership = try XCTUnwrap(approval["membership"]?.array, approval.text)
        let joined = try await phone.client.joinHosted(hub, record: record, membership: membership,
                                                       expiresAt: Int64(Date().timeIntervalSince1970 * 1000) + 600_000)
        XCTAssertEqual(joined, .joined)
        let report = try await phone.client.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        return (phone, hub)
    }

    func testThePhoneAgainstTheRealWorker() async throws {
        let (device, _) = try await joinedPhone()
        let core = device.core, phone = device.client
        var report: SyncReport

        // The computer's change is announced on the socket, and pulled.
        let stream = await phone.watch()
        var hints = try XCTUnwrap(stream).makeAsyncIterator()
        let up: Void? = await hints.next()
        XCTAssertNotNil(up, "the upgrade's answer is signed by the vault's key")
        _ = try await device.ask("pin", ["id": "pincomputer"])
        let told: Void? = await hints.next()
        XCTAssertNotNil(told, "told that the journal grew")
        report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        var here = try await core.node("pincomputer")
        XCTAssertTrue(here.text.contains("example.com/pincomputer"), here.text)

        // The phone's change reaches the computer.
        try await device.pin("pinphone")
        report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)")
        var theirs = try await device.theirs()
        XCTAssertTrue(theirs.contains("pinphone"), "\(theirs)")

        // A lapsed plan: the change waits, the reason is the Worker's, and it goes once the plan is active again.
        _ = try await device.ask("plan", ["active": false])
        try await device.pin("pinlapsed")
        report = try await phone.sync()
        XCTAssertEqual(report.stopped?["error"]?.string ?? report.error, "ENTITLEMENT_INACTIVE", "\(report)")
        var outbox = try await device.waiting()
        XCTAssertEqual(outbox, 1)
        _ = try await device.ask("plan", ["active": true])
        report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        outbox = try await device.waiting()
        XCTAssertEqual(outbox, 0)
        theirs = try await device.theirs()
        XCTAssertTrue(theirs.contains("pinlapsed"), "\(theirs)")

        // The vault is retired. A purged vault has no key left to sign with, so its answer is not believed: the phone keeps what it has and learns where
        // the library is from the account (`SyncEngine.accountPlaced`, in the app).
        let retired = try await device.ask("retire")
        XCTAssertEqual(retired["ok"]?.bool, true, retired.text)
        try await device.pin("pinunsent")
        report = try await phone.sync()
        XCTAssertFalse(report.ok, "\(report)")
        XCTAssertFalse(report.verified, "\(report)")
        XCTAssertNil(report.gone, "an unsigned answer moves nothing")
        outbox = try await device.waiting()
        XCTAssertEqual(outbox, 1)
        here = try await core.node("pinunsent")
        XCTAssertTrue(here.text.contains("pinunsent"), here.text)
    }

    private func once(_ ids: [String], _ id: String) -> Bool { ids.filter { $0 == id }.count == 1 }

    func testThePhoneFollowsALibraryFromCrescentCloudToAComputer() async throws {
        let (device, cloud) = try await joinedPhone()
        let core = device.core, phone = device.client, computer = device.computer
        try await device.pin("pinbefore")
        var report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)")

        // The computer takes the library home. The service proves nothing any more, so nothing it says is believed and what is new waits.
        _ = try await device.ask("move/home")
        try await device.pin("pinqueued")
        report = try await phone.sync()
        XCTAssertFalse(report.ok, "\(report)")
        XCTAssertFalse(report.verified, "\(report)")
        XCTAssertNil(report.gone, "an unsigned answer moves nothing")
        var outbox = try await device.waiting()
        XCTAssertEqual(outbox, 1)

        // The receipt was made under a longer chain than this phone knows, and only the computer can give it: with no address, nothing changes.
        let receipts = try await device.ask("handover")["receipts"]?.array ?? []
        XCTAssertEqual(receipts.count, 1)
        var followed = try await phone.follow(receipts)
        XCTAssertEqual(followed, .noChain(refusal: nil))
        var hosted = await phone.hosted
        XCTAssertEqual(hosted, cloud)
        followed = try await phone.follow(receipts) { _ in [computer] }
        guard case .toComputer(let hubKey) = followed else { return XCTFail("\(followed)") }
        XCTAssertNotEqual(hubKey, cloud.publicKey)
        hosted = await phone.hosted
        XCTAssertNil(hosted)
        let reached = await phone.reach([computer])
        XCTAssertEqual(reached, .answered(computer))
        report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        XCTAssertEqual(report.sent, 1, "\(report)")
        outbox = try await device.waiting()
        XCTAssertEqual(outbox, 0)
        let theirs = try await device.theirs()
        XCTAssertTrue(once(theirs, "pinbefore") && once(theirs, "pinqueued"), "\(theirs)")

        // And it goes on from there.
        _ = try await device.ask("pin", ["id": "pinathome"])
        report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        let here = try await core.node("pinathome")
        XCTAssertTrue(here.text.contains("example.com/pinathome"), here.text)
    }

    func testAPairedPhoneFollowsItsLibraryToCrescentCloudAndHome() async throws {
        let device = try await newPhone()
        let phone = device.client, computer = device.computer

        // Paired with the computer, over its own Hub.
        let offered = try await device.ask("pairing/code")
        let code = try XCTUnwrap(offered["url"]?.string)
        let started = try await phone.pairStart(code: code, deviceName: "Phone")
        guard case .pending = started else { return XCTFail("\(started)") }
        _ = try await phone.pairPoll()
        _ = try await device.ask("pairing/approve")
        let paired = try await phone.pairPoll()
        XCTAssertEqual(paired, .approved)
        var report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        try await device.pin("pinbefore")
        report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)")

        // The library goes to Crescent Cloud. The computer's Hub says so, signed by the key the phone pins.
        _ = try await device.ask("move/cloud")
        try await device.pin("pinqueued")
        report = try await phone.sync()
        XCTAssertEqual(report.gone, "HUB_MOVED", "\(report)")
        var outbox = try await device.waiting()
        XCTAssertEqual(outbox, 1)
        var receipts = try await device.ask("handover")["receipts"]?.array ?? []
        XCTAssertEqual(receipts.count, 1)
        var followed = try await phone.follow(receipts) { _ in [computer] }
        guard case .toCloud(let cloud) = followed else { return XCTFail("\(followed)") }
        report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        XCTAssertEqual(report.sent, 1, "\(report)")
        outbox = try await device.waiting()
        XCTAssertEqual(outbox, 0)
        var theirs = try await device.theirs()
        XCTAssertTrue(once(theirs, "pinbefore") && once(theirs, "pinqueued"), "\(theirs)")

        // And home again, to a Hub with a new key.
        _ = try await device.ask("move/home")
        try await device.pin("pinaway")
        report = try await phone.sync()
        XCTAssertFalse(report.ok, "\(report)")
        XCTAssertNil(report.gone, "an unsigned answer moves nothing")
        receipts = try await device.ask("handover")["receipts"]?.array ?? []
        XCTAssertEqual(receipts.count, 2)          // (every receipt there is, the one already followed too)
        followed = try await phone.follow(receipts) { _ in [computer] }
        guard case .toComputer(let hubKey) = followed else { return XCTFail("\(followed)") }
        XCTAssertNotEqual(hubKey, cloud.publicKey)
        let reached = await phone.reach([computer])
        XCTAssertEqual(reached, .answered(computer))
        report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        XCTAssertEqual(report.sent, 1, "\(report)")
        outbox = try await device.waiting()
        XCTAssertEqual(outbox, 0)
        theirs = try await device.theirs()
        for id in ["pinbefore", "pinqueued", "pinaway"] { XCTAssertTrue(once(theirs, id), "\(id): \(theirs)") }
    }
}
