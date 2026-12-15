import CrescentCore
import CryptoKit
import Foundation
import Security

/// This phone's identity: a P-256 key that never leaves the device. It signs envelopes, membership
/// records and requests, and it receives the vault key wrapped to it (key agreement), so it needs
/// both operations from one key.
///
/// On hardware it lives in the Secure Enclave, so even this app cannot read it, only ask it to sign
/// or to agree on a secret (CryptoKit's Secure Enclave types are separate key types for signing and
/// for agreement, so the key is a `SecKey`, which does both). Where there is no Secure Enclave
/// (the Simulator, sometimes) a software key is kept in the Keychain instead. Either way the Keychain
/// item is `ThisDeviceOnly`: it is not in iCloud Keychain and it is not moved to a different device by a
/// backup restore or a device transfer, so a copy of the phone cannot carry its identity (#67). (A restore
/// onto the *same* phone can bring the item back; that is the same device, so it is the same identity.)
/// A new phone simply pairs again.
struct DeviceKey: P256Identity {
    enum Storage: String, Sendable { case secureEnclave, software }

    let storage: Storage
    let publicKey: P256.Signing.PublicKey
    private let signer: @Sendable (Data) throws -> Data
    private let agreer: @Sendable (Data) throws -> Data

    fileprivate init(storage: Storage, publicKey: P256.Signing.PublicKey,
                     signer: @escaping @Sendable (Data) throws -> Data,
                     agreer: @escaping @Sendable (Data) throws -> Data) {
        self.storage = storage
        self.publicKey = publicKey
        self.signer = signer
        self.agreer = agreer
    }

    /// ECDSA P-256 / SHA-256 over `message`, raw `r || s` (64 bytes).
    func sign(_ message: Data) throws -> Data { try signer(message) }

    /// ECDH with a peer's uncompressed public key: the 32-byte x coordinate.
    func ecdh(peerPublicX963: Data) throws -> Data { try agreer(peerPublicX963) }

    /// Uncompressed point (04 || X || Y), the form a Hub pins.
    var publicKeyX963: Data { publicKey.x963Representation }

    /// Short, stable name for the key to show a person comparing two screens.
    var fingerprint: String {
        SHA256.hash(data: publicKeyX963).prefix(8).map { String(format: "%02x", $0) }.joined()
    }
}

final class DeviceKeyStore: @unchecked Sendable {
    enum KeyError: Error, Equatable {
        case keychain(OSStatus)
        case corrupt
        /// This device has a Secure Enclave but creating a key in it failed. We do **not**
        /// fall back to a software key: that would quietly weaken the identity for good.
        case secureEnclaveFailed(String)
    }

    private let service: String
    private let account = "device-signing-key"
    private let allowSecureEnclave: Bool
    /// One lookup-or-create at a time in the whole process, whichever store object asks (a background refresh and the app can both be first):
    /// two permanent Secure Enclave keys with the same tag would make "the" key ambiguous.
    private static let creationLock = NSLock()

    /// - Parameter allowSecureEnclave: tests turn it off to force the software path.
    init(service: String = "com.crescentbrowser.ios.device-key", allowSecureEnclave: Bool = SecureEnclave.isAvailable) {
        self.service = service
        self.allowSecureEnclave = allowSecureEnclave && SecureEnclave.isAvailable
    }

    /// Returns the existing key, or creates and stores one.
    func loadOrCreate() throws -> DeviceKey {
        Self.creationLock.lock(); defer { Self.creationLock.unlock() }
        if let key = try readSecureEnclaveKey() { return key }
        if let stored = try readSoftware() { return try Self.softwareKey(from: stored) }
        do { return try create() }
        catch KeyError.keychain(let status) where status == errSecDuplicateItem {
            // Another process created it between our read and our add: use theirs.
            if let key = try readSecureEnclaveKey() { return key }
            if let stored = try readSoftware() { return try Self.softwareKey(from: stored) }
            throw KeyError.keychain(status)
        }
    }

    /// Removes both forms of the key. `true` when neither is left (one that was never there counts as gone).
    @discardableResult
    func delete() -> Bool {
        let software = SecItemDelete(softwareQuery as CFDictionary)
        let enclave = SecItemDelete(enclaveQuery as CFDictionary)
        return [software, enclave].allSatisfy { $0 == errSecSuccess || $0 == errSecItemNotFound }
    }

    // MARK: Software key: a generic password holding the raw scalar

    private var softwareQuery: [CFString: Any] {
        [kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account, kSecAttrSynchronizable: false]
    }

    private func readSoftware() throws -> Data? {
        var query = softwareQuery
        query[kSecReturnData] = true
        query[kSecReturnAttributes] = true
        query[kSecMatchLimit] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess else { throw KeyError.keychain(status) }
        guard let item = result as? [String: Any], let data = item[kSecValueData as String] as? Data,
              let label = item[kSecAttrLabel as String] as? String else { throw KeyError.corrupt }
        if label == "secureEnclave" {
            // A pre-release key made with CryptoKit's signing-only Secure Enclave type. It cannot do key agreement,
            // and no phone was paired with it, so it is replaced rather than kept.
            SecItemDelete(softwareQuery as CFDictionary)
            return nil
        }
        guard label == DeviceKey.Storage.software.rawValue else { throw KeyError.corrupt }
        return data
    }

    private func writeSoftware(_ scalar: Data) throws {
        var attributes = softwareQuery
        attributes[kSecValueData] = scalar
        attributes[kSecAttrLabel] = DeviceKey.Storage.software.rawValue
        // Readable by a background refresh after the first unlock, never copied off this device.
        attributes[kSecAttrAccessible] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        let status = SecItemAdd(attributes as CFDictionary, nil)
        guard status == errSecSuccess else { throw KeyError.keychain(status) }
    }

    private static func softwareKey(from scalar: Data) throws -> DeviceKey {
        guard let key = try? P256.Signing.PrivateKey(rawRepresentation: scalar),
              let agreement = try? P256.KeyAgreement.PrivateKey(rawRepresentation: scalar) else { throw KeyError.corrupt }
        return DeviceKey(storage: .software, publicKey: key.publicKey,
                         signer: { try key.signature(for: $0).rawRepresentation },
                         agreer: { peer in
                             let shared = try agreement.sharedSecretFromKeyAgreement(with: P256.KeyAgreement.PublicKey(x963Representation: peer))
                             return shared.withUnsafeBytes { Data($0) }
                         })
    }

    // MARK: Secure Enclave key: a permanent key item, used through SecKey

    private var tag: Data { Data("\(service).enclave".utf8) }

    private var enclaveQuery: [CFString: Any] {
        [kSecClass: kSecClassKey, kSecAttrApplicationTag: tag, kSecAttrKeyType: kSecAttrKeyTypeECSECPrimeRandom]
    }

    private func readSecureEnclaveKey() throws -> DeviceKey? {
        var query = enclaveQuery
        query[kSecReturnRef] = true
        query[kSecMatchLimit] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let result else { throw KeyError.keychain(status) }
        return try Self.enclaveKey(result as! SecKey)
    }

    private static func enclaveKey(_ key: SecKey) throws -> DeviceKey {
        guard let publicKey = SecKeyCopyPublicKey(key),
              let external = SecKeyCopyExternalRepresentation(publicKey, nil) as Data?,
              let cryptoKitKey = try? P256.Signing.PublicKey(x963Representation: external) else { throw KeyError.corrupt }
        // SecKey is not `Sendable`; the key reference is immutable and thread-safe.
        nonisolated(unsafe) let key = key
        return DeviceKey(storage: .secureEnclave, publicKey: cryptoKitKey,
                         signer: { message in
                             var error: Unmanaged<CFError>?
                             guard let der = SecKeyCreateSignature(key, .ecdsaSignatureMessageX962SHA256, message as CFData, &error) as Data? else {
                                 throw error?.takeRetainedValue() ?? KeyError.corrupt
                             }
                             return try P256.Signing.ECDSASignature(derRepresentation: der).rawRepresentation
                         },
                         agreer: { peer in
                             var error: Unmanaged<CFError>?
                             let attributes: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeyClass: kSecAttrKeyClassPublic,
                                                                kSecAttrKeySizeInBits: 256]
                             guard let peerKey = SecKeyCreateWithData(peer as CFData, attributes as CFDictionary, &error),
                                   let secret = SecKeyCopyKeyExchangeResult(key, .ecdhKeyExchangeStandard, peerKey, [:] as CFDictionary, &error) as Data? else {
                                 throw error?.takeRetainedValue() ?? KeyError.corrupt
                             }
                             return secret
                         })
    }

    private func create() throws -> DeviceKey {
        if allowSecureEnclave {
            var error: Unmanaged<CFError>?
            guard let access = SecAccessControlCreateWithFlags(nil, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
                                                               .privateKeyUsage, &error) else {
                throw KeyError.secureEnclaveFailed(error?.takeRetainedValue().localizedDescription ?? "access control")
            }
            let attributes: [CFString: Any] = [
                kSecAttrKeyType: kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeySizeInBits: 256, kSecAttrTokenID: kSecAttrTokenIDSecureEnclave,
                kSecPrivateKeyAttrs: [kSecAttrIsPermanent: true, kSecAttrApplicationTag: tag, kSecAttrAccessControl: access] as [CFString: Any],
            ]
            guard let key = SecKeyCreateRandomKey(attributes as CFDictionary, &error) else {
                // (the retained error is taken once: a second `takeRetainedValue` on it would release it twice)
                let cfError = error?.takeRetainedValue()
                if let cfError, (cfError as Error as NSError).code == Int(errSecDuplicateItem) {
                    throw KeyError.keychain(errSecDuplicateItem)   // `loadOrCreate` reloads the key that is there
                }
                throw KeyError.secureEnclaveFailed(cfError.map { ($0 as Error).localizedDescription } ?? "SecKeyCreateRandomKey")
            }
            return try Self.enclaveKey(key)
        }
        // Reached only where there is no Secure Enclave, or a test turned it off.
        let key = P256.Signing.PrivateKey()
        try writeSoftware(key.rawRepresentation)
        return try Self.softwareKey(from: key.rawRepresentation)
    }
}
