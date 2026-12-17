import CryptoKit
import Foundation
import XCTest
@testable import CrescentCore

/// The phone's client against the real sync Worker under local workerd. `packages/cloud/worker/phone-interop.test.mjs` runs it: it sets
/// CRESCENT_PHONE_INTEROP to the address where it serves the Worker and, under `/test/`, plays the computer and the accounts service. Skipped otherwise.
final class HostedWorkerTests: XCTestCase {
    func testThePhoneAgainstTheRealWorker() async throws {
        guard let address = ProcessInfo.processInfo.environment["CRESCENT_PHONE_INTEROP"], let local = URL(string: address) else {
            throw XCTSkip("Run through packages/cloud/worker/phone-interop.test.mjs")
        }
        func ask(_ path: String, _ body: JSON = [:]) async throws -> JSON {
            var request = URLRequest(url: local.appendingPathComponent("test/" + path))
            request.httpMethod = "POST"
            request.httpBody = Data(body.text.utf8)
            let (data, response) = try await URLSession.shared.data(for: request)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200, path)
            return try JSON(parsing: data)
        }
        func ids(_ answer: JSON) -> [String] { answer["ids"]?.array?.compactMap(\.string) ?? [] }

        let named = try await ask("hub")
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: try XCTUnwrap(named["vault"]?.string),
                                          publicKey: try XCTUnwrap(named["hubPublicKey"]?.string)))
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let device = try XCTUnwrap(set["device"]?.string)
        // The real addresses, pointed at the local Worker: the signatures are over paths, which stay as they are.
        let phone = HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: device, realm: .production,
                              makeHosted: { _ in URLSessionHubHTTP(base: local) },
                              makeSocket: { request in
                                  var here = request
                                  var parts = URLComponents(url: request.url!, resolvingAgainstBaseURL: false)!
                                  parts.scheme = "ws"; parts.host = local.host; parts.port = local.port
                                  here.url = parts.url
                                  return URLSessionHubSocket(request: here)
                              })

        let nonce = (0..<16).map { _ in String(format: "%02x", UInt8.random(in: 0...255)) }.joined()
        let approval = try await ask("approve", ["device": .string(device), "publicKey": .string(key.publicKey.base64EncodedString()),
                                                 "nonce": .string(nonce)])
        let record = try XCTUnwrap(approval["record"], approval.text)
        let membership = try XCTUnwrap(approval["membership"]?.array, approval.text)
        let joined = try await phone.joinHosted(hub, record: record, membership: membership,
                                                expiresAt: Int64(Date().timeIntervalSince1970 * 1000) + 600_000)
        XCTAssertEqual(joined, .joined)
        var report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")

        // The computer's change is announced on the socket, and pulled.
        let stream = await phone.watch()
        var hints = try XCTUnwrap(stream).makeAsyncIterator()
        let up: Void? = await hints.next()
        XCTAssertNotNil(up, "the upgrade's answer is signed by the vault's key")
        _ = try await ask("pin", ["id": "pincomputer"])
        let told: Void? = await hints.next()
        XCTAssertNotNil(told, "told that the journal grew")
        report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        var here = try await core.node("pincomputer")
        XCTAssertTrue(here.text.contains("example.com/pincomputer"), here.text)

        // The phone's change reaches the computer.
        func pin(_ id: String) async throws {
            let result = try await core.command(["actor": ["type": "user"], "ops": [[
                "op": "node.create", "id": .string(id), "type": "pin", "parent": "fav:profile1", "pos": "w",
                "content": ["url": .string("https://example.com/" + id), "title": .string(id)]]]])
            XCTAssertTrue(result.isOK, result.text)
        }
        func waiting() async throws -> Int64 { try await core.status()["outbox"]?.int ?? -1 }
        try await pin("pinphone")
        report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)")
        var theirs = ids(try await ask("pins"))
        XCTAssertTrue(theirs.contains("pinphone"), "\(theirs)")

        // A lapsed plan: the change waits, the reason is the Worker's, and it goes once the plan is active again.
        _ = try await ask("plan", ["active": false])
        try await pin("pinlapsed")
        report = try await phone.sync()
        XCTAssertEqual(report.stopped?["error"]?.string ?? report.error, "ENTITLEMENT_INACTIVE", "\(report)")
        var outbox = try await waiting()
        XCTAssertEqual(outbox, 1)
        _ = try await ask("plan", ["active": true])
        report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        outbox = try await waiting()
        XCTAssertEqual(outbox, 0)
        theirs = ids(try await ask("pins"))
        XCTAssertTrue(theirs.contains("pinlapsed"), "\(theirs)")

        // The vault is retired. A purged vault has no key left to sign with, so its answer is not believed: the phone keeps what it has and learns where
        // the library is from the account (`SyncEngine.accountPlaced`, in the app).
        let retired = try await ask("retire")
        XCTAssertEqual(retired["ok"]?.bool, true, retired.text)
        try await pin("pinunsent")
        report = try await phone.sync()
        XCTAssertFalse(report.ok, "\(report)")
        XCTAssertFalse(report.verified, "\(report)")
        XCTAssertNil(report.gone, "an unsigned answer moves nothing")
        outbox = try await waiting()
        XCTAssertEqual(outbox, 1)
        here = try await core.node("pinunsent")
        XCTAssertTrue(here.text.contains("pinunsent"), here.text)
    }
}
