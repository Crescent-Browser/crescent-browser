import CrescentCore
import XCTest
@testable import Crescent

/// The backup file (SPEC 11): the phone writes the vault's backup bundle after taking a snapshot of what it has confirmed.
@MainActor
final class SyncBackupTests: XCTestCase {
    func testAPairedPhoneMakesABackupBundleOfItsVault() async throws {
        let pair = try await PairedPhone.make(bootstrap: true)
        let data = try await SyncBackup.data(from: pair.phone)
        let bundle = try JSON(parsing: data)
        XCTAssertEqual(bundle["vault"]?.string, pair.vault, "it is this vault's backup")
        XCTAssertNotNil(bundle["membership"], "with the chain of devices")
        XCTAssertNotNil(bundle["snapshot"], "and the sealed state")
    }

    func testTheBackupHoldsNoPageAddressInTheClear() async throws {
        let pair = try await PairedPhone.make(bootstrap: true)
        try await pair.desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
            ["op": "node.create", "id": "pin-1", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://secret-address.example/", "title": "Secret title"]],
        ])
        try await pair.sync(pair.phone)
        let data = try await SyncBackup.data(from: pair.phone)
        let text = String(decoding: data, as: UTF8.self)
        XCTAssertFalse(text.contains("secret-address"), "the state is sealed")
        XCTAssertFalse(text.contains("Secret title"))
    }

    func testAPhoneThatHasNotBootstrappedHasNothingToBackUp() async throws {
        let pair = try await PairedPhone.make(bootstrap: false)
        do { _ = try await SyncBackup.data(from: pair.phone); XCTFail("a backup of nothing") } catch { /* expected */ }
    }
}
