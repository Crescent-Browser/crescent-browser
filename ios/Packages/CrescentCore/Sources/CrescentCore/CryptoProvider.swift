import CCrescentCore
import CryptoKit
import Foundation
import Security

/// A P-256 key that lives outside this process's memory, typically in the Secure Enclave. The core
/// never sees the private key: it asks for a signature or a key agreement through the handle.
public protocol P256Identity: Sendable {
    /// SEC1 uncompressed point, 65 bytes.
    var publicKeyX963: Data { get }
    /// ECDSA P-256 / SHA-256 over `message`, raw `r || s` (64 bytes).
    func sign(_ message: Data) throws -> Data
    /// ECDH with a peer's uncompressed public key; the 32-byte x coordinate.
    func ecdh(peerPublicX963: Data) throws -> Data
}

/// The `crescent_crypto` table of the sync core on CryptoKit: SHA-256, HMAC-SHA-256, AES-GCM, and P-256
/// signing, verification and key agreement. Private keys are opaque 64-bit handles. The core builds
/// HKDF and HPKE on top of these.
public final class CryptoProvider: @unchecked Sendable {
    private enum Key {
        case software(P256.Signing.PrivateKey)
        case identity(any P256Identity)
    }

    private let lock = NSLock()
    private var keys: [UInt64: Key] = [:]
    private var next: UInt64 = 1

    /// Tests may fix the random source for nonces and pairing secrets (`random_bytes`). Fixed at construction: it is read from
    /// whatever thread the core calls from.
    private let randomSource: (@Sendable (Int) -> Data)?

    public init(randomSource: (@Sendable (Int) -> Data)? = nil) { self.randomSource = randomSource }

    /// Registers a key that lives elsewhere (the Secure Enclave) and returns its handle.
    public func register(_ identity: any P256Identity) -> UInt64 {
        lock.lock(); defer { lock.unlock() }
        let handle = next; next += 1
        keys[handle] = .identity(identity)
        return handle
    }

    /// A software key from a 32-byte scalar (tests, the Recovery Kit key).
    public func importScalar(_ scalar: Data) throws -> (handle: UInt64, publicKey: Data) {
        let key = try P256.Signing.PrivateKey(rawRepresentation: scalar)
        return (store(.software(key)), key.publicKey.x963Representation)
    }

    /// A fresh software key (tests; a device key belongs in the Secure Enclave, see `P256Identity`).
    public func generateSoftwareKey() -> (handle: UInt64, publicKey: Data) {
        let key = P256.Signing.PrivateKey()
        return (store(.software(key)), key.publicKey.x963Representation)
    }

    public func release(handle: UInt64) {
        lock.lock(); defer { lock.unlock() }
        keys[handle] = nil
    }

    public var liveKeyCount: Int { lock.lock(); defer { lock.unlock() }; return keys.count }

    private func store(_ key: Key) -> UInt64 {
        lock.lock(); defer { lock.unlock() }
        let handle = next; next += 1
        keys[handle] = key
        return handle
    }

    private func key(_ handle: UInt64) -> Key? {
        lock.lock(); defer { lock.unlock() }
        return keys[handle]
    }

    // MARK: Primitives (also used directly by the app)

    public func sign(handle: UInt64, message: Data) throws -> Data {
        switch key(handle) {
        case .software(let key): return try key.signature(for: message).rawRepresentation
        case .identity(let identity): return try identity.sign(message)
        case nil: throw CryptoError.unknownKey
        }
    }

    public func ecdh(handle: UInt64, peerPublic: Data) throws -> Data {
        switch key(handle) {
        case .software(let key):
            let agreement = try P256.KeyAgreement.PrivateKey(rawRepresentation: key.rawRepresentation)
            let peer = try P256.KeyAgreement.PublicKey(x963Representation: peerPublic)
            let secret = try agreement.sharedSecretFromKeyAgreement(with: peer)
            return secret.withUnsafeBytes { Data($0) }
        case .identity(let identity): return try identity.ecdh(peerPublicX963: peerPublic)
        case nil: throw CryptoError.unknownKey
        }
    }

    public static func verify(publicKey: Data, message: Data, signature: Data) -> Bool {
        guard let key = try? P256.Signing.PublicKey(x963Representation: publicKey),
              let signature = try? P256.Signing.ECDSASignature(rawRepresentation: signature) else { return false }
        return key.isValidSignature(signature, for: message)
    }

    public static func isValidPublicKey(_ data: Data) -> Bool {
        data.count == 65 && data.first == 0x04 && (try? P256.Signing.PublicKey(x963Representation: data)) != nil
    }

    public enum CryptoError: Error { case unknownKey, badLength }

    // MARK: The C table

    /// The table to hand to `crescent_core_open`. It stores `self` unretained: keep this provider alive
    /// as long as the core.
    func makeTable() -> crescent_crypto {
        var t = crescent_crypto()
        t.struct_size = MemoryLayout<crescent_crypto>.size
        t.user = Unmanaged.passUnretained(self).toOpaque()
        t.random_bytes = { user, out, len in
            guard let out else { return len == 0 ? 0 : 1 }
            return CryptoProvider.from(user).fillRandom(out, len) ? 0 : 1
        }
        t.sha256 = { _, data, len, out in
            guard let out else { return 1 }
            let digest = SHA256.hash(data: UnsafeRawBufferPointer(start: data, count: len))
            digest.withUnsafeBytes { out.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: 32) }
            return 0
        }
        t.hmac_sha256 = { _, key, keyLen, data, len, out in
            guard let out else { return 1 }
            let symmetric = SymmetricKey(data: UnsafeRawBufferPointer(start: key, count: keyLen))
            let mac = HMAC<SHA256>.authenticationCode(for: Data(bytes: data ?? UnsafePointer(bitPattern: 1)!, count: len), using: symmetric)
            mac.withUnsafeBytes { out.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: 32) }
            return 0
        }
        t.aead_seal = { _, key, keyLen, nonce, aad, aadLen, pt, ptLen, out in
            guard let key, let nonce, let out, keyLen == 16 || keyLen == 32 else { return 1 }
            do {
                let sealed = try AES.GCM.seal(Data(bytes: pt ?? UnsafePointer(bitPattern: 1)!, count: ptLen),
                                              using: SymmetricKey(data: UnsafeRawBufferPointer(start: key, count: keyLen)),
                                              nonce: AES.GCM.Nonce(data: Data(bytes: nonce, count: 12)),
                                              authenticating: Data(bytes: aad ?? UnsafePointer(bitPattern: 1)!, count: aadLen))
                let combined = sealed.ciphertext + sealed.tag
                combined.withUnsafeBytes { out.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: combined.count) }
                return 0
            } catch { return 1 }
        }
        t.aead_open = { _, key, keyLen, nonce, aad, aadLen, ct, ctLen, out in
            // A tag-only ciphertext (empty plaintext) needs no output; the core may pass a null pointer for it.
            guard let key, let nonce, let ct, keyLen == 16 || keyLen == 32, ctLen >= 16, out != nil || ctLen == 16 else { return 1 }
            do {
                let body = Data(bytes: ct, count: ctLen - 16)
                let tag = Data(bytes: ct + (ctLen - 16), count: 16)
                let box = try AES.GCM.SealedBox(nonce: AES.GCM.Nonce(data: Data(bytes: nonce, count: 12)), ciphertext: body, tag: tag)
                let plain = try AES.GCM.open(box, using: SymmetricKey(data: UnsafeRawBufferPointer(start: key, count: keyLen)),
                                             authenticating: Data(bytes: aad ?? UnsafePointer(bitPattern: 1)!, count: aadLen))
                plain.withUnsafeBytes { if $0.count > 0, let out { out.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: $0.count) } }
                return 0
            } catch { return 1 }
        }
        t.p256_generate = { user, handle, publicKey in
            guard let handle, let publicKey else { return 1 }
            let provider = CryptoProvider.from(user)
            let key = P256.Signing.PrivateKey()
            publicKey.update(from: Array(key.publicKey.x963Representation), count: 65)
            handle.pointee = provider.store(.software(key))
            return 0
        }
        t.p256_import_scalar = { user, scalar, handle, publicKey in
            guard let scalar, let handle, let publicKey else { return 1 }
            guard let key = try? P256.Signing.PrivateKey(rawRepresentation: Data(bytes: scalar, count: 32)) else { return 1 }
            publicKey.update(from: Array(key.publicKey.x963Representation), count: 65)
            handle.pointee = CryptoProvider.from(user).store(.software(key))
            return 0
        }
        t.p256_sign = { user, handle, msg, len, signature in
            guard let signature else { return 1 }
            guard let raw = try? CryptoProvider.from(user).sign(handle: handle, message: Data(bytes: msg ?? UnsafePointer(bitPattern: 1)!, count: len)),
                  raw.count == 64 else { return 1 }
            signature.update(from: Array(raw), count: 64)
            return 0
        }
        t.p256_ecdh = { user, handle, peer, shared in
            guard let peer, let shared else { return 1 }
            guard let secret = try? CryptoProvider.from(user).ecdh(handle: handle, peerPublic: Data(bytes: peer, count: 65)),
                  secret.count == 32 else { return 1 }
            shared.update(from: Array(secret), count: 32)
            return 0
        }
        t.p256_verify = { _, publicKey, msg, len, signature in
            guard let publicKey, let signature else { return 1 }
            let ok = CryptoProvider.verify(publicKey: Data(bytes: publicKey, count: 65),
                                           message: Data(bytes: msg ?? UnsafePointer(bitPattern: 1)!, count: len),
                                           signature: Data(bytes: signature, count: 64))
            return ok ? 0 : 1
        }
        t.p256_release = { user, handle in CryptoProvider.from(user).release(handle: handle) }
        t.p256_validate_public = { _, publicKey in
            guard let publicKey else { return 1 }
            return CryptoProvider.isValidPublicKey(Data(bytes: publicKey, count: 65)) ? 0 : 1
        }
        return t
    }

    private static func from(_ user: UnsafeMutableRawPointer?) -> CryptoProvider {
        Unmanaged<CryptoProvider>.fromOpaque(user!).takeUnretainedValue()
    }

    private func fillRandom(_ out: UnsafeMutablePointer<UInt8>, _ len: Int) -> Bool {
        if let source = randomSource {
            let bytes = source(len)
            guard bytes.count == len else { return false }
            bytes.withUnsafeBytes { if len > 0 { out.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: len) } }
            return true
        }
        return len == 0 || SecRandomCopyBytes(kSecRandomDefault, len, out) == errSecSuccess
    }
}
