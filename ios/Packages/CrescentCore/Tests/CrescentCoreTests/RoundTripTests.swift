import XCTest
@testable import CrescentCore

/// A desktop (device core + Hub), and a phone, wired in memory through the C interface only: the Recovery Kit first, then
/// pairing with the check number, bootstrap, and commands both ways. Everything the phone does uses the CryptoKit table
/// (HPKE unwrap through ECDH, AES-GCM, ECDSA, HMAC), so this is the conformance test of the table in a real flow.
final class RoundTripTests: XCTestCase {
    struct Device {
        let core: SyncCore
        let crypto: CryptoProvider
        let handle: UInt64
        let publicKey: Data
        let id: String
    }

    private func makeDevice(file: StaticString = #filePath, line: UInt = #line) async throws -> Device {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: TestSupport.memoryStore())
        let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        XCTAssertTrue(set.isOK, "\(set.text)", file: file, line: line)
        return Device(core: core, crypto: crypto, handle: key.handle, publicKey: key.publicKey, id: set["device"]!.string!)
    }

    private func hub(_ name: String, _ args: JSON, _ hub: SyncHub, now: Int64 = 1_000_000, file: StaticString = #filePath, line: UInt = #line) async throws -> JSON {
        let r = try await hub.call(name, args: args, now: now)
        XCTAssertTrue(r.isOK, "hub \(name): \(r.text)", file: file, line: line)
        return r
    }

    /// Pulls everything the Hub holds after the device's cursor and applies it.
    private func sync(_ device: Device, with hubActor: SyncHub, limit: Int = 1000) async throws -> JSON {
        let status = try await device.core.status()
        let pulled = try await hubActor.call("pull", args: [.string(device.id), status["cursor"] ?? 0, .int(Int64(limit))], now: 1_000_000)
        XCTAssertTrue(pulled.isOK, pulled.text)
        let applied = try await device.core.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
        XCTAssertTrue(applied.isOK, applied.text)
        return applied
    }

    /// Sends the outbox the way the transport will: each envelope to the Hub, each answer back into the core.
    private func send(_ device: Device, to hubActor: SyncHub) async throws -> Int {
        var sent = 0
        while true {
            let next = try await device.core.outboxNext(max: 10)
            let envelopes = next["envelopes"]?.array ?? []
            if envelopes.isEmpty { return sent }
            for envelope in envelopes {
                let answer = try await hubActor.call("append", args: [envelope], now: 1_000_000)
                let result = try await device.core.outboxResult(commandID: envelope["commandId"]!.string!, receipt: answer.text)
                XCTAssertEqual(result["action"]?.string, "done", "\(answer.text) -> \(result.text)")
                sent += 1
            }
        }
    }

    func testDesktopPairsAPhoneAndTheyExchangeCommands() async throws {
        let desktop = try await makeDevice(), phone = try await makeDevice()
        let hubActor = try SyncHub(crypto: CryptoProvider(), store: TestSupport.memoryStore(sealed: false))

        // The desktop makes the vault and the Recovery Kit first (SPEC 9.4): without a Kit no second device is accepted.
        let created = try await desktop.core.createVault()
        XCTAssertTrue(created.isOK, created.text)
        _ = try await hub("createVault", [created["record"]!], hubActor)
        let kit = try await desktop.core.createRecoveryKit()
        XCTAssertTrue(kit.isOK, kit.text)
        XCTAssertTrue(kit["code"]!.string!.hasPrefix("CRKIT2-"))
        _ = try await hub("appendMember", [kit["record"]!], hubActor)
        _ = try await sync(desktop, with: hubActor)   // the journal delivers the desktop's own records back; until then it is "waiting for the journal"
        let saved = try await desktop.core.confirmKitSaved()
        XCTAssertTrue(saved.isOK, saved.text)

        // The desktop shows a code; the phone scans it.
        let begun = try await desktop.core.pairingBegin(options: ["routes": [["k": "ip", "host": "192.168.1.5", "port": 7777]], "now": 1_000_000])
        XCTAssertTrue(begun.isOK, begun.text)
        let code = begun["url"]!.string!
        XCTAssertTrue(code.hasPrefix("crescent-pair://v2?d="))
        let made = try await phone.core.pairingMakeRequest(code: code, deviceName: "Test iPhone", platform: "ios")
        XCTAssertTrue(made.isOK, made.text)
        XCTAssertEqual(made["routes"]?.array?.first?["host"]?.string, "192.168.1.5")

        // The desktop receives the request and shows the same check number as the phone.
        let requested = try await desktop.core.pairingRequest(made["request"]!.text, now: 1_000_100)
        XCTAssertTrue(requested.isOK, requested.text)
        XCTAssertEqual(requested["checkNumber"]?.string, made["checkNumber"]?.string, "both screens show the same six digits")
        XCTAssertEqual(requested["checkNumber"]?.string?.count, 7, "123 456")
        let pairingID = requested["pairingId"]!.string!

        // Before approval the phone is told "pending". After it, and after the Hub journaled the record, "approved".
        let pending = try await phone.core.pairingAccept(response: requested["response"]!.text)
        XCTAssertEqual(pending["state"]?.string, "pending", pending.text)
        let decided = try await desktop.core.pairingDecide(id: pairingID, approve: true, now: 1_000_200)
        XCTAssertTrue(decided.isOK, decided.text)
        _ = try await hub("appendMember", [decided["record"]!], hubActor)
        let published = try await desktop.core.pairingPublish(id: pairingID)
        XCTAssertTrue(published.isOK, published.text)
        let status = try await desktop.core.pairingStatus(id: pairingID)
        XCTAssertEqual(status["state"]?.string, "approved", status.text)
        let accepted = try await phone.core.pairingAccept(response: status["response"]!.text)
        XCTAssertEqual(accepted["state"]?.string, "approved", accepted.text)
        let afterPairing = try await phone.core.status()
        XCTAssertEqual(afterPairing["role"]?.string, "member")
        XCTAssertEqual(afterPairing["needsBootstrap"]?.bool, true, "paired, not yet bootstrapped")

        // Bootstrap: the phone verifies the chain and unwraps the vault key itself.
        let bootstrapAnswer = try await hub("bootstrap", [.string(phone.id)], hubActor)
        let booted = try await phone.core.bootstrap(bootstrapAnswer.text)
        XCTAssertTrue(booted.isOK, booted.text)
        let afterBoot = try await phone.core.status()
        XCTAssertEqual(afterBoot["needsBootstrap"]?.bool, false)

        // Desktop to phone: the desktop makes a Profile, a Space and a pin.
        let tree = try await desktop.core.command(["actor": ["type": "user"], "ops": [
            ["op": "node.create", "id": "prof", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "home", "type": "space", "parent": "prof", "pos": "i", "meta": ["name": "Home"]],
            ["op": "node.create", "id": "pin-1", "type": "pin", "parent": "home", "pos": "i",
             "content": ["url": "https://example.com/", "title": "Example"]],
        ]])
        XCTAssertTrue(tree.isOK, tree.text)
        let sentByDesktop = try await send(desktop, to: hubActor)
        XCTAssertEqual(sentByDesktop, 1)
        _ = try await sync(phone, with: hubActor)
        let seen = try await phone.core.node("pin-1")
        XCTAssertEqual(seen["node"]?["content"]?["url"]?.string, "https://example.com/", seen.text)
        _ = try await sync(desktop, with: hubActor)   // a command is confirmed when its own entry comes back from the journal
        let phoneHash = try await phone.core.stateHash(view: false)["hash"]?.string
        let desktopHash = try await desktop.core.stateHash(view: false)["hash"]?.string
        XCTAssertNotNil(phoneHash)
        XCTAssertEqual(phoneHash, desktopHash, "the phone holds the desktop's state")

        // Phone to desktop, as the Share extension queues it (SPEC 6.6a): the durable id is the command id and the pin's id.
        let shared = "6F1D0C3A-0000-4000-8000-000000000001"
        let command: JSON = ["id": .string(shared), "actor": ["type": "user", "name": "share-extension"], "cause": .string(shared), "ops": [
            ["op": "node.create", "id": .string(shared), "type": "pin", "parent": "home", "pos": "j",
             "content": ["url": "https://example.org/shared", "title": "Shared"]],
        ]]
        let made1 = try await phone.core.command(command)
        XCTAssertTrue(made1.isOK, made1.text)
        let again = try await phone.core.command(command)
        XCTAssertEqual(again["existing"]?.bool, true, "resubmitting the same id changes nothing: \(again.text)")
        XCTAssertEqual(again["deviceSeq"], made1["deviceSeq"])
        var phoneStatus = try await phone.core.status()
        XCTAssertEqual(phoneStatus["outbox"]?.int, 1)
        let sentOne = try await send(phone, to: hubActor)
        XCTAssertEqual(sentOne, 1)
        phoneStatus = try await phone.core.status()
        XCTAssertEqual(phoneStatus["outbox"]?.int, 0, "acknowledged commands leave the outbox")
        _ = try await sync(desktop, with: hubActor)
        let onDesktop = try await desktop.core.node(shared)
        XCTAssertEqual(onDesktop["node"]?["content"]?["title"]?.string, "Shared")
        _ = try await sync(phone, with: hubActor)
        phoneStatus = try await phone.core.status()
        XCTAssertEqual(phoneStatus["pending"]?.int, 0, "the phone's own entry came back and is confirmed")
        let h1 = try await phone.core.stateHash(view: false)["hash"]?.string
        let h2 = try await desktop.core.stateHash(view: false)["hash"]?.string
        XCTAssertEqual(h1, h2)

        // Offline: three commands queue with consecutive counters and drain in order when the Hub is back.
        for n in 1...3 {
            let r = try await phone.core.command(["actor": ["type": "user"], "ops": [
                ["op": "node.create", "id": .string("offline-\(n)"), "type": "pin", "parent": "home", "pos": .string("k\(n)"),
                 "content": ["url": .string("https://example.net/\(n)"), "title": .string("Offline \(n)")]],
            ]])
            XCTAssertTrue(r.isOK, r.text)
        }
        phoneStatus = try await phone.core.status()
        XCTAssertEqual(phoneStatus["outbox"]?.int, 3)
        let drained = try await send(phone, to: hubActor)
        XCTAssertEqual(drained, 3)
        _ = try await sync(desktop, with: hubActor)
        for n in 1...3 {
            let node = try await desktop.core.node("offline-\(n)")
            XCTAssertEqual(node["node"]?["content"]?["title"]?.string, "Offline \(n)")
        }
    }

    /// A desktop that revokes the phone: the phone's next append is refused, and the core says to stop.
    func testARevokedPhoneIsToldToStop() async throws {
        let desktop = try await makeDevice(), phone = try await makeDevice()
        let hubActor = try SyncHub(crypto: CryptoProvider(), store: TestSupport.memoryStore(sealed: false))
        let created = try await desktop.core.createVault()
        _ = try await hub("createVault", [created["record"]!], hubActor)
        let kit = try await desktop.core.createRecoveryKit()
        _ = try await hub("appendMember", [kit["record"]!], hubActor)
        _ = try await sync(desktop, with: hubActor)
        _ = try await desktop.core.confirmKitSaved()
        let begun = try await desktop.core.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        XCTAssertTrue(begun.isOK, begun.text)
        let made = try await phone.core.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Phone", platform: "ios")
        XCTAssertTrue(made.isOK, made.text)
        let requested = try await desktop.core.pairingRequest(made["request"]!.text, now: 1_000_100)
        XCTAssertTrue(requested.isOK, requested.text)
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.core.pairingDecide(id: id, approve: true, now: 1_000_200)
        XCTAssertTrue(decided.isOK, decided.text)
        _ = try await hub("appendMember", [decided["record"]!], hubActor)
        _ = try await desktop.core.pairingPublish(id: id)
        _ = try await phone.core.pairingAccept(response: try await desktop.core.pairingStatus(id: id)["response"]!.text)
        _ = try await phone.core.bootstrap(try await hub("bootstrap", [.string(phone.id)], hubActor).text)

        _ = try await sync(desktop, with: hubActor)
        let revoked = try await desktop.core.revokeDevice(phone.id)
        XCTAssertTrue(revoked.isOK, revoked.text)
        _ = try await hub("appendMember", [revoked["record"]!], hubActor)
        _ = try await phone.core.command(["actor": ["type": "user"], "ops": [
            ["op": "node.create", "id": "late", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Late"]]]])
        let next = try await phone.core.outboxNext(max: 1)
        let envelope = next["envelopes"]![0]!
        let answer = try await hubActor.call("append", args: [envelope], now: 1_000_300)
        XCTAssertEqual(answer.errorCode, "DEVICE_REVOKED")
        let outcome = try await phone.core.outboxResult(commandID: envelope["commandId"]!.string!, receipt: answer.text)
        XCTAssertEqual(outcome["action"]?.string, "stop", outcome.text)
    }
}
