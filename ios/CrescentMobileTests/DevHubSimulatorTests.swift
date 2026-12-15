import CrescentCore
import Security
import XCTest
@testable import Crescent

/// The app's real sync path (`SyncEngine`: Secure Enclave key, Keychain-sealed database, URLSession under App Transport Security) against
/// `crescent_dev_hub`, the desktop's headless Hub, from the Simulator. Needs the Hub running: `ios/Tools/dev-hub-test.sh` starts it, puts a pin
/// in its vault, runs this test with the pairing code in `CRESCENT_DEVHUB_CODE` and checks the Hub's tree afterwards. Skips without it.
@MainActor
final class DevHubSimulatorTests: XCTestCase {
    func testPairsSyncsAndSendsAPinToTheRealDevHub() async throws {
        let environment = ProcessInfo.processInfo.environment
        let provided = environment["CRESCENT_DEVHUB_CODE"] ?? ""
        try XCTSkipIf(provided.isEmpty, "needs ios/Tools/dev-hub-test.sh")
        let code = provided
        let expectedURL = environment["CRESCENT_DEVHUB_PIN"] ?? "https://example.com/"
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-sim-\(UUID().uuidString)")
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        defer {
            try? FileManager.default.removeItem(at: directory)
            DeviceKeyStore(service: service, allowSecureEnclave: true).delete()
            KeychainSealerCleanup.delete(service: service + ".seal")
        }
        let engine = SyncEngine(configuration: .init(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: true))
        await engine.startPairing(code: code)
        XCTAssertNil(engine.pairingError, engine.pairingError ?? "")
        guard case .pairing(let number) = engine.state else { return XCTFail("expected pairing, got \(engine.state)") }
        XCTAssertEqual(number.count, 7, "a six digit check number, shown as 123 456")
        // the Hub was started with --auto-approve; the engine polls, bootstraps and syncs by itself
        let deadline = Date().addingTimeInterval(30)
        while engine.state != .paired, Date() < deadline { try await Task.sleep(for: .milliseconds(200)) }
        XCTAssertEqual(engine.state, .paired, engine.pairingError ?? engine.lastError ?? "")
        // The tab model follows the Hub through the app's own wiring (`AppEnvironment`: the engine tells the bridge after each sync, and the
        // bridge tells the engine to send what it queued): nothing here calls the bridge.
        let app = makeEnvironment(sync: engine)
        let store = app.store, bridge = app.bridge
        var shown: Node?
        var waited = 0
        while shown == nil, waited < 60 {
            await engine.sync(reason: .manual)
            shown = store.nodes.first { $0.section == .pinned && $0.savedURL?.absoluteString == expectedURL }
            waited += 1
            if shown == nil { try await Task.sleep(for: .milliseconds(250)) }
        }
        let desktopPin = try XCTUnwrap(shown, "the desktop's pin reached the tab model; bridge error: \(bridge.lastError ?? "none")")
        XCTAssertEqual(desktopPin.displayTitle, "Example")
        XCTAssertEqual(store.profiles.map(\.name), ["Personal"], "the born-with Profile became the desktop's")
        // A pin made on the phone, the way the Share sheet does it, reaches the desktop through the same wiring (change, bridge pass, send).
        let space = try XCTUnwrap(store.space(try XCTUnwrap(desktopPin.spaceID)))
        let passesBefore = bridge.passes
        let mine = try XCTUnwrap(store.addPin(url: URL(string: "https://example.org/pinned-on-the-phone")!, title: "Pinned on the phone", in: space.id, origin: .share))
        var sent = false
        for _ in 0..<80 where !sent {
            try await Task.sleep(for: .milliseconds(250))
            if bridge.passes > passesBefore, engine.queued == 0, !engine.isSyncing { sent = true }
        }
        XCTAssertTrue(sent, "the pin was queued and sent without anyone calling sync: \(engine.lastError ?? "no error")")
        let report = await engine.sync(reason: .manual)
        XCTAssertEqual(report?.complete, true, "\(String(describing: report))")
        XCTAssertEqual(engine.queued, 0)
        XCTAssertNotNil(engine.lastSynced)
        XCTAssertNil(bridge.lastError)
        XCTAssertNotNil(store.node(mine.id))
        // Disconnecting removes the database, the device key and the key that seals the database: a phone that pairs again is a new device.
        let oldFingerprint = try DeviceKeyStore(service: service, allowSecureEnclave: true).loadOrCreate().fingerprint
        let disconnected = await engine.disconnect()
        XCTAssertTrue(disconnected)
        XCTAssertEqual(engine.state, .unpaired)
        XCTAssertFalse(FileManager.default.fileExists(atPath: directory.appendingPathComponent("core.sqlite").path))
        let seal = SecItemCopyMatching([kSecClass: kSecClassGenericPassword, kSecAttrService: service + ".seal", kSecAttrAccount: "store-seal-key",
                                        kSecReturnData: false] as CFDictionary, nil)
        XCTAssertEqual(seal, errSecItemNotFound, "the seal key is gone")
        let reborn = try DeviceKeyStore(service: service, allowSecureEnclave: true).loadOrCreate()
        XCTAssertNotEqual(reborn.fingerprint, oldFingerprint, "a new device key is made after disconnect")
    }

    /// The desktop's real Bonjour advertisement (`crescent_dev_hub` without `--no-bonjour`), found by the app's own browser from nothing but what its
    /// pairing code names, and resolved to an address that is the Hub's. `dev-hub-test.sh` starts the Hub and passes its code.
    func testFindsTheDevHubByBonjour() async throws {
        let code = ProcessInfo.processInfo.environment["CRESCENT_DEVHUB_BONJOUR_CODE"] ?? ""
        try XCTSkipIf(code.isEmpty, "needs ios/Tools/dev-hub-test.sh")
        let info = try XCTUnwrap(PairingCodeInfo(code: code))
        XCTAssertTrue(info.hasBonjourRoute, "the Hub's code names a bonjour route")
        let found = await BonjourRoutes.find(vault: info.vault, hubDevice: info.hubDevice, timeout: 20)
        XCTAssertEqual(found.count, 1, "\(found)")
        let endpoint = try XCTUnwrap(found.first)
        XCTAssertTrue(endpoint.isLocalAddress, endpoint.host)
        XCTAssertGreaterThan(endpoint.port, 0)
    }
}
