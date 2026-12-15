import CryptoKit
import Network
import Security
import XCTest
@testable import Crescent

final class DeviceKeyTests: XCTestCase {
    private func store(software: Bool = true) -> DeviceKeyStore {
        DeviceKeyStore(service: "com.crescentbrowser.ios.tests.\(UUID().uuidString)", allowSecureEnclave: !software)
    }

    func testCreatesOnceAndReloadsTheSameKey() throws {
        let s = store()
        defer { s.delete() }
        let first = try s.loadOrCreate()
        let again = try s.loadOrCreate()
        XCTAssertEqual(first.publicKeyX963, again.publicKeyX963)
        XCTAssertEqual(first.publicKeyX963.count, 65, "Uncompressed P-256 point")
        XCTAssertEqual(first.publicKeyX963.first, 0x04)
        XCTAssertEqual(first.fingerprint, again.fingerprint)
    }

    func testSignaturesVerifyWithThePublicKeyOnly() throws {
        let s = store()
        defer { s.delete() }
        let key = try s.loadOrCreate()
        let message = Data("vault|device|epoch|1|cmd".utf8)
        let signature = try P256.Signing.ECDSASignature(rawRepresentation: key.sign(message))
        let verifier = try P256.Signing.PublicKey(x963Representation: key.publicKeyX963)
        XCTAssertTrue(verifier.isValidSignature(signature, for: message))
        XCTAssertFalse(verifier.isValidSignature(signature, for: Data("tampered".utf8)))
    }

    func testTheKeychainItemIsThisDeviceOnlyAndNotSynchronised() throws {
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        let s = DeviceKeyStore(service: service, allowSecureEnclave: false)
        defer { s.delete() }
        _ = try s.loadOrCreate()
        let query: [CFString: Any] = [kSecClass: kSecClassGenericPassword, kSecAttrService: service,
                                      kSecReturnAttributes: true, kSecMatchLimit: kSecMatchLimitOne,
                                      kSecAttrSynchronizable: kSecAttrSynchronizableAny]
        var result: CFTypeRef?
        XCTAssertEqual(SecItemCopyMatching(query as CFDictionary, &result), errSecSuccess)
        let attributes = try XCTUnwrap(result as? [String: Any])
        XCTAssertEqual(attributes[kSecAttrAccessible as String] as? String, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly as String,
                       "ThisDeviceOnly keeps the identity out of backups and device transfers")
        let synchronizable = attributes[kSecAttrSynchronizable as String] as? Bool ?? (attributes[kSecAttrSynchronizable as String] as? Int).map { $0 != 0 }
        XCTAssertNotEqual(synchronizable, true, "Not in iCloud Keychain")
    }

    /// The vault key reaches the phone wrapped to this key, so the key must agree on a secret as well as sign. Both kinds of key:
    /// the Secure Enclave key (a `SecKey`) and the software key give the same answer as the peer computes from the other side.
    func testKeyAgreementMatchesThePeersSecretForBothKindsOfKey() throws {
        for software in [true, false] {
            let s = store(software: software)
            defer { s.delete() }
            let key = try s.loadOrCreate()
            let peer = P256.KeyAgreement.PrivateKey()
            let mine = try key.ecdh(peerPublicX963: peer.publicKey.x963Representation)
            let theirs = try peer.sharedSecretFromKeyAgreement(with: P256.KeyAgreement.PublicKey(x963Representation: key.publicKeyX963))
            XCTAssertEqual(mine, theirs.withUnsafeBytes { Data($0) }, "\(key.storage) key")
            XCTAssertEqual(mine.count, 32)
            XCTAssertThrowsError(try key.ecdh(peerPublicX963: Data(count: 65)), "an invalid peer point is refused")
        }
    }

    func testDeletingGivesANewIdentity() throws {
        let s = store()
        defer { s.delete() }
        let old = try s.loadOrCreate()
        s.delete()
        XCTAssertNotEqual(try s.loadOrCreate().publicKeyX963, old.publicKeyX963)
    }

    func testUsesTheSecureEnclaveWhenThereIsOneAndSoftwareWhenThereIsNot() throws {
        let s = DeviceKeyStore(service: "com.crescentbrowser.ios.tests.\(UUID().uuidString)")      // default: hardware if present
        defer { s.delete() }
        let key = try s.loadOrCreate()
        XCTAssertEqual(key.storage, SecureEnclave.isAvailable ? .secureEnclave : .software)
        let message = Data("sign me".utf8)
        let verifier = try P256.Signing.PublicKey(x963Representation: key.publicKeyX963)
        XCTAssertTrue(verifier.isValidSignature(try P256.Signing.ECDSASignature(rawRepresentation: key.sign(message)), for: message), "The \(key.storage) key signs")
        // And it comes back from the Keychain as the same kind of key.
        let reloaded = try s.loadOrCreate()
        XCTAssertEqual(reloaded.storage, key.storage)
        XCTAssertEqual(reloaded.publicKeyX963, key.publicKeyX963)
        XCTAssertTrue(verifier.isValidSignature(try P256.Signing.ECDSASignature(rawRepresentation: reloaded.sign(message)), for: message))
    }

    func testTheSoftwareFallbackWorksWhenTheSecureEnclaveIsOff() throws {
        let s = DeviceKeyStore(service: "com.crescentbrowser.ios.tests.\(UUID().uuidString)", allowSecureEnclave: false)
        defer { s.delete() }
        XCTAssertEqual(try s.loadOrCreate().storage, .software)
    }
}

final class RoutePlannerTests: XCTestCase {
    private let lan = Route(kind: .sameNetwork, endpoint: "desk.local:7443")
    private let tail = Route(kind: .tailnet, endpoint: "100.64.0.9:7443")
    private let t0 = Date(timeIntervalSince1970: 1_700_000_000)
    private func at(_ s: TimeInterval) -> Date { t0.addingTimeInterval(s) }

    func testPrefersTheSameNetworkOverTheTailnet() {
        var p = RoutePlanner()
        p.setRoutes([tail, lan], now: at(0))
        XCTAssertEqual(p.current, lan)
    }

    func testOneOrTwoFailuresDoNotLeaveTheRoute() {
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: at(0))
        p.report(lan, success: false, now: at(1)); p.report(lan, success: false, now: at(2))
        XCTAssertEqual(p.current, lan)
        p.report(lan, success: true, now: at(3))            // a success resets the streak
        p.report(lan, success: false, now: at(4)); p.report(lan, success: false, now: at(5))
        XCTAssertEqual(p.current, lan, "Failures separated by a success never add up")
    }

    func testThreeFailuresMoveToTheNextRoute() {
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: at(0))
        for i in 1...3 { p.report(lan, success: false, now: at(Double(i))) }
        XCTAssertEqual(p.current, tail)
    }

    func testReturningToABetterRouteNeedsSuccessesAndTime() {
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: at(0))
        for i in 1...3 { p.report(lan, success: false, now: at(Double(i))) }
        XCTAssertEqual(p.current, tail)
        p.report(lan, success: true, now: at(4)); p.report(lan, success: true, now: at(5))
        XCTAssertEqual(p.current, tail, "Proved itself, but we only just arrived: stay for the minimum dwell")
        p.report(lan, success: true, now: at(20))
        XCTAssertEqual(p.current, lan, "After the dwell, go back to the better route")
    }

    func testAlternatingResultsNeverFlap() {
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: at(0))
        var switches = 0
        var last = p.current
        for i in 1...60 {
            p.report(lan, success: i % 2 == 0, now: at(Double(i) * 3))
            p.report(tail, success: true, now: at(Double(i) * 3))
            if p.current != last { switches += 1; last = p.current }
        }
        XCTAssertEqual(switches, 0)
    }

    func testChangingNetworkForgetsSameNetworkRoutes() {
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: at(0))
        p.networkChanged(now: at(1))
        XCTAssertEqual(p.current, tail, "Off the home Wi-Fi, the stale LAN route is dropped at once")
        p.setRoutes([lan, tail], now: at(2))                    // Bonjour finds the Hub again
        XCTAssertEqual(p.current, tail, "A rediscovered route has to earn its way back")
    }

    func testNoRoutesMeansNoCurrent() {
        var p = RoutePlanner()
        p.setRoutes([], now: at(0))
        XCTAssertNil(p.current)
    }

    func testCloudSitsBehindTheOthersButCanBeUsedAlone() {
        var p = RoutePlanner()
        let cloud = Route(kind: .cloud, endpoint: "https://sync.example")
        p.setRoutes([cloud], now: at(0))
        XCTAssertEqual(p.current, cloud)
        p.setRoutes([cloud, tail], now: at(1))
        XCTAssertEqual(p.current, cloud, "Does not jump for a route that has not proven itself")
    }
}

/// A transport failure that is not a cancellation.
struct Down: Error {}

/// A mutable value the tests share with a `@Sendable` closure.
final class SendableBox<T>: @unchecked Sendable {
    var value: T
    init(_ value: T) { self.value = value }
}

@MainActor
final class HubDiscoveryTests: XCTestCase {
    /// Advertises a Hub with Bonjour in this process and finds it with the real browser code.
    func testFindsAnAdvertisedHub() async throws {
        let type = "_crescent-hub._tcp"
        let listener = try NWListener(using: .tcp)
        listener.service = NWListener.Service(name: "Test Desktop \(UUID().uuidString.prefix(6))", type: type)
        listener.newConnectionHandler = { $0.cancel() }
        let ready = expectation(description: "advertising")
        listener.stateUpdateHandler = { if case .ready = $0 { ready.fulfill() } }
        listener.start(queue: .main)
        await fulfillment(of: [ready], timeout: 10)
        defer { listener.cancel() }

        let discovery = HubDiscovery(type: type)
        defer { discovery.stop() }
        discovery.start()
        let deadline = Date().addingTimeInterval(20)
        func mine() -> [HubDiscovery.Hub] { discovery.hubs.filter { $0.name.hasPrefix("Test Desktop") } }      // (other tests' services may still be in mDNS's cache)
        while mine().isEmpty, Date() < deadline { try await Task.sleep(for: .milliseconds(200)) }
        XCTAssertEqual(mine().count, 1, "access: \(discovery.access)")
        XCTAssertEqual(discovery.access, .granted)
    }
}
