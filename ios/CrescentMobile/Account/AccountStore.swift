import Foundation
import Security

/// Where the account's session token is kept: one Keychain item per accounts origin (production and dev never share a token), readable after
/// the first unlock, **this device only** and never synchronized, so a backup or another device never carries it. The name and email are kept
/// with it for the Account screen to show offline. Never written to defaults, files, logs or URLs.
struct AccountStore: Sendable {
    struct Stored: Codable, Equatable, Sendable {
        var token: String
        var account: AccountInfo
    }

    static let service = "com.crescentbrowser.ios.account"
    let origin: URL

    private var key: String { origin.absoluteString }

    private var query: [CFString: Any] {
        [kSecClass: kSecClassGenericPassword, kSecAttrService: Self.service, kSecAttrAccount: key, kSecAttrSynchronizable: false]
    }

    func load() -> Stored? {
        var q = query
        q[kSecReturnData] = true
        q[kSecMatchLimit] = kSecMatchLimitOne
        var item: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &item) == errSecSuccess, let data = item as? Data else { return nil }
        return try? JSONDecoder().decode(Stored.self, from: data)
    }

    /// `false` if the Keychain refused it (the caller says so: a token that cannot be kept is not a sign-in).
    @discardableResult
    func save(_ stored: Stored) -> Bool {
        guard let data = try? JSONEncoder().encode(stored) else { return false }
        let update = SecItemUpdate(query as CFDictionary, [kSecValueData: data] as CFDictionary)
        if update == errSecSuccess { return true }
        guard update == errSecItemNotFound else { return false }
        var add = query
        add[kSecValueData] = data
        add[kSecAttrAccessible] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(add as CFDictionary, nil) == errSecSuccess
    }

    func delete() { SecItemDelete(query as CFDictionary) }

    /// Every account item of this app (a test reset, and a new install clearing what the one before it left).
    static func deleteAll(service: String = AccountStore.service) {
        SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: service] as CFDictionary)
    }
}
