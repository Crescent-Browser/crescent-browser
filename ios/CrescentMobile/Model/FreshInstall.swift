import CrescentCore
import Foundation
import Security

/// A reinstall starts signed out and unpaired. Deleting an iPhone app removes its files and settings but **not its Keychain items**: the account's session token, the
/// phone's sync key and the key that seals its sync database stay, so a phone that had the app deleted and installed again was still signed in to the Crescent account
/// (owner, 2026-12-01, with a Sign in with Apple private-relay account). An install with no earlier data of its own (no marker, no tabs, no sync database, no record that the
/// welcome was shown) is new, and the leftovers of the install before it are removed. An update of a build from before this check has its data, so it is left alone.
enum FreshInstall {
    static let markerKey = "installMarker"

    /// The files an install that has been used has (the tab model, the sync database): their presence says the app is not new on this phone.
    static var standardEvidence: [URL] {
        [SnapshotFile.standard.url] + syncConfigurations.map { $0.directory.appendingPathComponent("core.sqlite") }
    }

    /// The sync state of the service in use and of the development one, which is kept apart.
    static var syncConfigurations: [SyncEngine.Configuration] { [.standard, .standard(for: HostedRealm.development)] }

    /// Whether this is the first launch of a new install; asked once (the marker is left in the app's shared defaults, which a deleted app takes with it).
    static func isNewInstall(defaults: UserDefaults = AppGroup.defaults, evidence: [URL] = standardEvidence) -> Bool {
        if defaults.object(forKey: markerKey) != nil { return false }
        defaults.set(true, forKey: markerKey)
        if defaults.object(forKey: "onboardingDone") != nil { return false }
        return !evidence.contains { FileManager.default.fileExists(atPath: $0.path) }
    }

    /// Removes the Keychain items an earlier install left: every account session, the phone's sync device key (both forms) and the sync database's seal key.
    static func clearKeychainLeftovers(configuration: SyncEngine.Configuration? = nil, accountService: String = AccountStore.service) {
        AccountStore.deleteAll(service: accountService)
        for configuration in configuration.map({ [$0] }) ?? syncConfigurations {
            DeviceKeyStore(service: configuration.keyService, allowSecureEnclave: configuration.allowSecureEnclave).delete()
            SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: configuration.sealService, kSecAttrAccount: "store-seal-key"] as CFDictionary)
        }
    }
}
