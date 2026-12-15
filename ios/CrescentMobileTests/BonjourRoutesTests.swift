import CrescentCore
import Network
import XCTest
@testable import Crescent

/// Bonjour as a way to find the Hub (#68): the real browser and resolver against services advertised in this process.
@MainActor
final class BonjourRoutesTests: XCTestCase {
    private let type = HubDiscovery.serviceType   // the type listed in NSBonjourServices: iOS refuses to browse any other

    private func advertise(name: String, vault: String, hub: String, version: (min: String, max: String) = ("2", "2")) async throws -> NWListener {
        let listener = try NWListener(using: .tcp)
        var txt = NWTXTRecord()
        txt["v"] = "2"; txt["min"] = version.min; txt["max"] = version.max; txt["vh"] = BonjourHint.hint(vault: vault); txt["h"] = hub
        listener.service = NWListener.Service(name: name, type: type)
        listener.service?.txtRecordObject = txt
        listener.newConnectionHandler = { $0.cancel() }
        let ready = expectation(description: "advertising \(name)")
        listener.stateUpdateHandler = { if case .ready = $0 { ready.fulfill() } }
        listener.start(queue: .main)
        await fulfillment(of: [ready], timeout: 10)
        return listener
    }

    func testOnlyTheHubOfThisVaultIsFoundAndItIsResolvedToALocalAddress() async throws {
        let mine = try await advertise(name: "My Desktop \(UUID().uuidString.prefix(4))", vault: "vault-mine", hub: "hub-mine")
        let other = try await advertise(name: "Someone Else \(UUID().uuidString.prefix(4))", vault: "vault-other", hub: "hub-other")
        defer { mine.cancel(); other.cancel() }
        let found = await BonjourRoutes.find(vault: "vault-mine", hubDevice: "hub-mine", timeout: 15, type: type)
        XCTAssertEqual(found.count, 1, "\(found)")
        let endpoint = try XCTUnwrap(found.first)
        XCTAssertEqual(endpoint.port, Int(mine.port?.rawValue ?? 0), "the address the Bonjour name stands for")
        XCTAssertTrue(endpoint.isLocalAddress, endpoint.host)
        XCTAssertNotNil(endpoint.baseURL)
        // another vault's Hub, a different Hub device, and a vault nobody advertises are not matches
        let none = await BonjourRoutes.find(vault: "vault-nobody", hubDevice: nil, timeout: 3, type: type)
        XCTAssertTrue(none.isEmpty)
        let wrongHub = await BonjourRoutes.find(vault: "vault-mine", hubDevice: "hub-other", timeout: 3, type: type)
        XCTAssertTrue(wrongHub.isEmpty, "this vault's service, but not the Hub this phone paired with")
    }

    func testTheTXTRecordDecidesWhatIsAMatch() {
        let hint = BonjourHint.hint(vault: "v")
        XCTAssertTrue(BonjourRoutes.matches(["vh": hint, "h": "hub", "min": "2", "max": "2"], hint: hint, hubDevice: "hub"))
        XCTAssertTrue(BonjourRoutes.matches(["vh": hint, "h": "hub"], hint: hint, hubDevice: nil), "version fields are optional; any Hub of the vault")
        XCTAssertTrue(BonjourRoutes.matches(["vh": hint, "min": "2", "max": "5"], hint: hint, hubDevice: nil))
        XCTAssertFalse(BonjourRoutes.matches(["vh": hint, "min": "3", "max": "5"], hint: hint, hubDevice: nil), "a Hub that no longer speaks version 2")
        XCTAssertFalse(BonjourRoutes.matches(["vh": "0000000000000000"], hint: hint, hubDevice: nil))
        XCTAssertFalse(BonjourRoutes.matches([:], hint: hint, hubDevice: nil))
        XCTAssertFalse(BonjourRoutes.matches(["vh": hint, "h": "other"], hint: hint, hubDevice: "hub"))
    }

    func testAnAddressIsTextWithoutAnInterfaceScope() {
        XCTAssertEqual(BonjourRoutes.text(of: .ipv4(IPv4Address("192.168.1.9")!)), "192.168.1.9")
        XCTAssertEqual(BonjourRoutes.text(of: .ipv6(IPv6Address("fe80::1%en0")!)).contains("%"), false)
        XCTAssertEqual(BonjourRoutes.text(of: .name("desk.local", nil)), "desk.local")
    }

    func testAPairingCodeSaysWhatItNamesWithoutTrustingIt() throws {
        let payload: JSON = ["v": 2, "vault": "vault-1", "hub": .string(Data(repeating: 4, count: 65).base64EncodedString()), "s": "AAAA", "exp": 1,
                             "routes": [["k": "bonjour"], ["k": "ip", "host": "10.0.0.2", "port": 7000]]]
        let code = "crescent-pair://v2?d=" + payload.serialized().base64EncodedString().replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
        let info = try XCTUnwrap(PairingCodeInfo(code: code))
        XCTAssertEqual(info.vault, "vault-1"); XCTAssertTrue(info.hasBonjourRoute); XCTAssertTrue(info.hasIPRoute)
        XCTAssertEqual(info.hubDevice, DeviceID.of(publicKey: Data(repeating: 4, count: 65)))
        XCTAssertNil(PairingCodeInfo(code: "crescent-pair://v2?d=not-base64-json"))
        XCTAssertNil(PairingCodeInfo(code: "nonsense"))
    }
}

@MainActor
final class BonjourRoutesLimitsTests: XCTestCase {
    private let type = HubDiscovery.serviceType

    private func advertise(name: String, vault: String, hub: String) async throws -> NWListener {
        let listener = try NWListener(using: .tcp)
        var txt = NWTXTRecord()
        txt["v"] = "2"; txt["min"] = "2"; txt["max"] = "2"; txt["vh"] = BonjourHint.hint(vault: vault); txt["h"] = hub
        listener.service = NWListener.Service(name: name, type: type)
        listener.service?.txtRecordObject = txt
        listener.newConnectionHandler = { $0.cancel() }
        let ready = expectation(description: "advertising \(name)")
        listener.stateUpdateHandler = { if case .ready = $0 { ready.fulfill() } }
        listener.start(queue: .main)
        await fulfillment(of: [ready], timeout: 10)
        return listener
    }

    func testCopiesOfOneAdvertisementAreCappedAndTheyDoNotStallTheSearch() async throws {
        var listeners: [NWListener] = []
        for index in 0..<7 { listeners.append(try await advertise(name: "Copy \(index) \(UUID().uuidString.prefix(4))", vault: "vault-copied", hub: "hub-copied")) }
        defer { listeners.forEach { $0.cancel() } }
        let started = Date()
        let found = await BonjourRoutes.find(vault: "vault-copied", hubDevice: "hub-copied", timeout: 15)
        XCTAssertLessThanOrEqual(found.count, BonjourRoutes.limit, "\(found)")
        XCTAssertFalse(found.isEmpty)
        XCTAssertLessThan(Date().timeIntervalSince(started), 8, "it stops soon after the first match, not at the deadline")
    }

    func testACancelledSearchReturnsAtOnce() async throws {
        let started = Date()
        let task = Task { @MainActor in await BonjourRoutes.find(vault: "vault-nobody-at-all", hubDevice: nil, timeout: 30) }
        try await Task.sleep(for: .milliseconds(300))
        task.cancel()
        let found = await task.value
        XCTAssertTrue(found.isEmpty)
        XCTAssertLessThan(Date().timeIntervalSince(started), 3, "not after its whole timeout")
    }
}
