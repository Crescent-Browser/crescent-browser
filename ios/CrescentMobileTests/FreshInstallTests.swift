import Security
import XCTest
@testable import Crescent

/// A reinstall starts signed out (owner, 2026-12-01): the Keychain keeps an app's items when the app is deleted, so a new install clears them, and an update does not.
final class FreshInstallTests: XCTestCase {
    private func defaults() -> UserDefaults { UserDefaults(suiteName: "crescent-fresh-\(UUID().uuidString)")! }

    func testAnInstallWithNothingOfItsOwnIsNewOnceAndNeverAgain() {
        let d = defaults()
        let nothing = [makeTempDirectory().appendingPathComponent("model.json")]
        XCTAssertTrue(FreshInstall.isNewInstall(defaults: d, evidence: nothing), "no marker, no data: a new install")
        XCTAssertFalse(FreshInstall.isNewInstall(defaults: d, evidence: nothing), "asked again at the next launch: it is not new any more")
    }

    func testAnUpdateOfAnInstallThatHasItsDataIsNotNew() throws {
        let model = makeTempDirectory().appendingPathComponent("model.json")
        try Data("{}".utf8).write(to: model)
        XCTAssertFalse(FreshInstall.isNewInstall(defaults: defaults(), evidence: [model]), "a build from before the marker, updated: its tabs are there, so nothing is cleared")
    }

    func testAnInstallThatShowedTheWelcomeIsNotNewEitherWayOfAskingToo() {
        let d = defaults()
        d.set(true, forKey: "onboardingDone")
        XCTAssertFalse(FreshInstall.isNewInstall(defaults: d, evidence: [makeTempDirectory().appendingPathComponent("model.json")]))
    }

    func testTheSyncDatabaseCountsAsDataToo() throws {
        let database = makeTempDirectory().appendingPathComponent("core.sqlite")
        try Data("x".utf8).write(to: database)
        XCTAssertFalse(FreshInstall.isNewInstall(defaults: defaults(), evidence: [database]), "a phone that was paired is not new")
    }

    private func put(_ service: String, _ account: String) {
        SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account] as CFDictionary)
        let status = SecItemAdd([kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account,
                                 kSecValueData: Data("secret".utf8), kSecAttrAccessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly] as CFDictionary, nil)
        XCTAssertEqual(status, errSecSuccess)
    }

    private func has(_ service: String, _ account: String) -> Bool {
        SecItemCopyMatching([kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account] as CFDictionary, nil) == errSecSuccess
    }

    func testClearingRemovesTheSessionTheDeviceKeyAndTheSealKeyAndNothingElse() {
        let tag = UUID().uuidString
        let account = "test.account.\(tag)", keys = "test.keys.\(tag)", seal = "test.seal.\(tag)", other = "test.other.\(tag)"
        put(account, "https://accounts.example/"); put(account, "https://dev.example/")
        put(keys, "device-signing-key"); put(seal, "store-seal-key"); put(other, "unrelated")
        defer { for service in [account, keys, seal, other] { SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: service] as CFDictionary) } }

        let configuration = SyncEngine.Configuration(directory: makeTempDirectory(), keyService: keys, sealService: seal, allowSecureEnclave: false)
        FreshInstall.clearKeychainLeftovers(configuration: configuration, accountService: account)

        XCTAssertFalse(has(account, "https://accounts.example/"), "the session of the earlier install is gone")
        XCTAssertFalse(has(account, "https://dev.example/"), "whichever accounts origin it was for")
        XCTAssertFalse(has(keys, "device-signing-key"), "the earlier phone's sync key is gone: this install is a new device")
        XCTAssertFalse(has(seal, "store-seal-key"), "and the key of the database that is gone")
        XCTAssertTrue(has(other, "unrelated"), "what is not the app's account or sync items is left alone")
    }

    func testANewFolderIsCalledWhatWasTypedOrNewFolder() {
        XCTAssertEqual(TabStore.folderTitle(typed: "Ideas"), "Ideas")
        XCTAssertEqual(TabStore.folderTitle(typed: "  Reading list \n"), "Reading list", "the edges are trimmed")
        XCTAssertEqual(TabStore.folderTitle(typed: ""), "New Folder")
        XCTAssertEqual(TabStore.folderTitle(typed: "   "), "New Folder", "spaces alone are nothing")
    }
}
