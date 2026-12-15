import CrescentCore
import CryptoKit
import XCTest
@testable import Crescent

/// The phone side of the sync core on the app's own pieces: the real `DeviceKey` (Secure Enclave on a device, and where the
/// Simulator exposes one), the Keychain-sealed SQLite store in a file, and the CryptoKit table. A desktop (software key, in
/// memory) pairs the phone and exchanges commands with it through an in-memory Hub.
final class SyncCoreTests: XCTestCase {
    private var directory: URL!

    override func setUp() {
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-sync-\(UUID().uuidString)")
    }

    override func tearDown() { try? FileManager.default.removeItem(at: directory) }

    private func openPhone(service: String, secureEnclave: Bool) async throws -> (core: SyncCore, id: String, key: DeviceKey) {
        let key = try DeviceKeyStore(service: service, allowSecureEnclave: secureEnclave).loadOrCreate()
        let crypto = CryptoProvider()
        let handle = crypto.register(key)
        let store = try SQLiteStore(url: directory.appendingPathComponent("phone.sqlite"), sealer: KeychainSealer(service: service + ".seal"))
        let core = try await SyncCore.open(crypto: crypto, store: store)
        let set = try await core.setDeviceKey(handle: handle, publicKey: key.publicKeyX963)
        XCTAssertTrue(set.isOK, set.text)
        return (core, set["device"]!.string!, key)
    }

    private func pair(phone: (core: SyncCore, id: String, key: DeviceKey), hub: SyncHub) async throws -> SyncCore {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let desktop = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await desktop.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        func call(_ name: String, _ args: JSON) async throws -> JSON {
            let r = try await hub.call(name, args: args, now: 1_000_000)
            XCTAssertTrue(r.isOK, "\(name): \(r.text)")
            return r
        }
        func syncDesktop() async throws {
            let status = try await desktop.status()
            let device = status["device"]!.string!
            let pulled = try await hub.call("pull", args: [.string(device), status["cursor"] ?? 0, 1000], now: 1_000_000)
            _ = try await desktop.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
        }
        let created = try await desktop.createVault()
        _ = try await call("createVault", [created["record"]!])
        let kit = try await desktop.createRecoveryKit()
        _ = try await call("appendMember", [kit["record"]!])
        try await syncDesktop()
        _ = try await desktop.confirmKitSaved()
        let begun = try await desktop.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        let made = try await phone.core.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Test iPhone", platform: "ios")
        XCTAssertTrue(made.isOK, made.text)
        let requested = try await desktop.pairingRequest(made["request"]!.text, now: 1_000_100)
        XCTAssertEqual(requested["checkNumber"], made["checkNumber"], "both screens show the same check number")
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.pairingDecide(id: id, approve: true, now: 1_000_200)
        _ = try await call("appendMember", [decided["record"]!])
        _ = try await desktop.pairingPublish(id: id)
        let accepted = try await phone.core.pairingAccept(response: try await desktop.pairingStatus(id: id)["response"]!.text)
        XCTAssertEqual(accepted["state"]?.string, "approved", accepted.text)
        let boot = try await call("bootstrap", [.string(phone.id)])
        let booted = try await phone.core.bootstrap(boot.text)
        XCTAssertTrue(booted.isOK, booted.text)
        try await syncDesktop()
        return desktop
    }

    /// Done-when (#67): the key that unwraps the vault key is the phone's own; the vault key is wrapped to it with HPKE, so a working
    /// bootstrap shows ECDH, HKDF, AES-GCM and ECDSA all agree with the desktop's implementation, on this device's real key.
    func testAPhoneWithItsSecureEnclaveKeyPairsBootstrapsAndSyncs() async throws {
        try XCTSkipUnless(SecureEnclave.isAvailable, "no Secure Enclave here")
        try await pairsBootstrapsAndSyncs(secureEnclave: true)
    }

    func testAPhoneWithASoftwareKeyPairsBootstrapsAndSyncs() async throws {
        try await pairsBootstrapsAndSyncs(secureEnclave: false)
    }

    private func pairsBootstrapsAndSyncs(secureEnclave: Bool) async throws {
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        defer { DeviceKeyStore(service: service, allowSecureEnclave: true).delete(); KeychainSealerCleanup.delete(service: service + ".seal") }
        let phone = try await openPhone(service: service, secureEnclave: secureEnclave)
        XCTAssertEqual(phone.key.storage, secureEnclave ? .secureEnclave : .software, "the key under test is the kind this test names")
        let hub = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        let desktop = try await pair(phone: phone, hub: hub)
        let status = try await phone.core.status()
        XCTAssertEqual(status["role"]?.string, "member")
        XCTAssertEqual(status["needsBootstrap"]?.bool, false)
        // a pin from the phone reaches the desktop
        let pin = UUID().uuidString
        let made = try await phone.core.command(["id": .string(pin), "actor": ["type": "user", "name": "share-extension"], "cause": .string(pin), "ops": [
            ["op": "node.create", "id": "prof", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "home", "type": "space", "parent": "prof", "pos": "i", "meta": ["name": "Home"]],
            ["op": "node.create", "id": .string(pin), "type": "pin", "parent": "home", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ]])
        XCTAssertTrue(made.isOK, made.text)
        let next = try await phone.core.outboxNext(max: 5)
        for envelope in next["envelopes"]!.array! {
            let answer = try await hub.call("append", args: [envelope], now: 1_000_300)
            let result = try await phone.core.outboxResult(commandID: envelope["commandId"]!.string!, receipt: answer.text)
            XCTAssertEqual(result["action"]?.string, "done", "\(answer.text)")
        }
        let status2 = try await desktop.status()
        let pulled = try await hub.call("pull", args: [status2["device"]!, status2["cursor"] ?? 0, 1000], now: 1_000_400)
        _ = try await desktop.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
        let seen = try await desktop.node(pin)
        XCTAssertEqual(seen["node"]?["content"]?["url"]?.string, "https://example.com/")
    }

    /// The same identity after a restart: the store on disk and the key in the Keychain give the same device, still paired.
    func testThePairedPhoneIsStillPairedAfterTheAppRestarts() async throws {
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        defer { DeviceKeyStore(service: service, allowSecureEnclave: false).delete(); KeychainSealerCleanup.delete(service: service + ".seal") }
        var phone = try await openPhone(service: service, secureEnclave: false)
        let hub = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        _ = try await pair(phone: phone, hub: hub)
        let before = try await phone.core.status()
        await phone.core.close()
        phone = try await openPhone(service: service, secureEnclave: false)
        let after = try await phone.core.status()
        XCTAssertEqual(after["vault"], before["vault"])
        XCTAssertEqual(after["device"], before["device"])
        XCTAssertEqual(after["role"]?.string, "member")
        XCTAssertEqual(after["cursor"], before["cursor"])
        XCTAssertEqual(after["needsBootstrap"]?.bool, false, "no second bootstrap after a restart")
    }
}

/// Removes the test seal key the `KeychainSealer` made.
enum KeychainSealerCleanup {
    static func delete(service: String) {
        SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: "store-seal-key"] as CFDictionary)
    }
}
