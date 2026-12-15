import CCrescentCore
import CryptoKit
import XCTest
@testable import CrescentCore

/// The CryptoKit table, called through the same C function pointers the core uses, against known answers.
final class CryptoTableTests: XCTestCase {
    private let provider = CryptoProvider()
    private var table: crescent_crypto { provider.makeTable() }

    private func sha256(_ data: Data) -> Data {
        var out = [UInt8](repeating: 0, count: 32)
        let t = table
        let status = data.withUnsafeBytes { t.sha256(t.user, $0.bindMemory(to: UInt8.self).baseAddress, data.count, &out) }
        XCTAssertEqual(status, 0)
        return Data(out)
    }

    func testSHA256KnownAnswer() {
        XCTAssertEqual(TestSupport.hex(sha256(Data("abc".utf8))), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        XCTAssertEqual(TestSupport.hex(sha256(Data())), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
    }

    /// RFC 4231, test case 2.
    func testHMACKnownAnswer() {
        let t = table
        var out = [UInt8](repeating: 0, count: 32)
        let key = Data("Jefe".utf8), message = Data("what do ya want for nothing?".utf8)
        let status = key.withUnsafeBytes { k in message.withUnsafeBytes { m in
            t.hmac_sha256(t.user, k.bindMemory(to: UInt8.self).baseAddress, key.count, m.bindMemory(to: UInt8.self).baseAddress, message.count, &out)
        } }
        XCTAssertEqual(status, 0)
        XCTAssertEqual(TestSupport.hex(Data(out)), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843")
    }

    private func seal(key: Data, nonce: Data, aad: Data, plaintext: Data) -> Data? {
        let t = table
        var out = [UInt8](repeating: 0, count: plaintext.count + 16)
        let status = key.withUnsafeBytes { k in nonce.withUnsafeBytes { n in aad.withUnsafeBytes { a in plaintext.withUnsafeBytes { p in
            t.aead_seal(t.user, k.bindMemory(to: UInt8.self).baseAddress, key.count, n.bindMemory(to: UInt8.self).baseAddress,
                        a.bindMemory(to: UInt8.self).baseAddress, aad.count, p.bindMemory(to: UInt8.self).baseAddress, plaintext.count, &out)
        } } } }
        return status == 0 ? Data(out) : nil
    }

    private func open(key: Data, nonce: Data, aad: Data, sealed: Data) -> Data? {
        let t = table
        var out = [UInt8](repeating: 0, count: max(sealed.count - 16, 1))
        let status = key.withUnsafeBytes { k in nonce.withUnsafeBytes { n in aad.withUnsafeBytes { a in sealed.withUnsafeBytes { c in
            t.aead_open(t.user, k.bindMemory(to: UInt8.self).baseAddress, key.count, n.bindMemory(to: UInt8.self).baseAddress,
                        a.bindMemory(to: UInt8.self).baseAddress, aad.count, c.bindMemory(to: UInt8.self).baseAddress, sealed.count, &out)
        } } } }
        return status == 0 ? Data(out.prefix(sealed.count - 16)) : nil
    }

    /// NIST GCM test case 1 (AES-128, empty plaintext) and 2 (one block), and the 32-byte key the protocol uses.
    func testAESGCMKnownAnswersAndTamper() {
        let zeroKey = Data(count: 16), zeroNonce = Data(count: 12)
        XCTAssertEqual(TestSupport.hex(seal(key: zeroKey, nonce: zeroNonce, aad: Data(), plaintext: Data())!), "58e2fccefa7e3061367f1d57a4e7455a")
        XCTAssertEqual(TestSupport.hex(seal(key: zeroKey, nonce: zeroNonce, aad: Data(), plaintext: Data(count: 16))!),
                       "0388dace60b6a392f328c2b971b2fe78" + "ab6e47d42cec13bdf53a67b21257bddf")
        let key = Data((0..<32).map { UInt8($0) }), nonce = Data((0..<12).map { UInt8($0 + 100) })
        let aad = Data("crescent/v2/aad".utf8), message = Data("a command, sealed".utf8)
        let sealed = seal(key: key, nonce: nonce, aad: aad, plaintext: message)!
        XCTAssertEqual(open(key: key, nonce: nonce, aad: aad, sealed: sealed), message)
        var flipped = sealed; flipped[0] ^= 1
        XCTAssertNil(open(key: key, nonce: nonce, aad: aad, sealed: flipped), "a flipped ciphertext bit")
        XCTAssertNil(open(key: key, nonce: nonce, aad: Data("other".utf8), sealed: sealed), "other associated data")
        XCTAssertNil(open(key: Data(count: 32), nonce: nonce, aad: aad, sealed: sealed), "another key")
        XCTAssertNil(seal(key: Data(count: 24), nonce: nonce, aad: aad, plaintext: message), "only 16- and 32-byte keys")
        XCTAssertEqual(open(key: key, nonce: nonce, aad: aad, sealed: seal(key: key, nonce: nonce, aad: aad, plaintext: Data())!), Data(), "empty plaintext")
    }

    /// The core opens an empty plaintext with the output pointer of an empty vector, which may be null: the tag is still checked.
    func testAESGCMOpenAcceptsANullOutputForAnEmptyPlaintextAndStillChecksTheTag() {
        let t = table
        let key = Data((0..<32).map { UInt8($0) }), nonce = Data(count: 12)
        let sealed = seal(key: key, nonce: nonce, aad: Data("a".utf8), plaintext: Data())!
        XCTAssertEqual(sealed.count, 16)
        func open(_ ct: Data, out: UnsafeMutablePointer<UInt8>?) -> Int32 {
            key.withUnsafeBytes { k in nonce.withUnsafeBytes { n in Data("a".utf8).withUnsafeBytes { a in ct.withUnsafeBytes { c in
                t.aead_open(t.user, k.bindMemory(to: UInt8.self).baseAddress, 32, n.bindMemory(to: UInt8.self).baseAddress,
                            a.bindMemory(to: UInt8.self).baseAddress, 1, c.bindMemory(to: UInt8.self).baseAddress, ct.count, out)
            } } } }
        }
        XCTAssertEqual(open(sealed, out: nil), 0)
        var forged = sealed; forged[3] ^= 1
        XCTAssertNotEqual(open(forged, out: nil), 0, "a forged tag is refused even with no output")
        var one = [UInt8](repeating: 0, count: 17)
        XCTAssertNotEqual(open(sealed + Data([1]), out: nil), 0, "a non-empty plaintext needs an output buffer")
        _ = one.withUnsafeMutableBufferPointer { _ in 0 }
    }

    /// The envelope vector: the device's public key verifies the signature over the stated signing bytes.
    func testECDSAVerifiesTheVectorSignatureAndRefusesAChangedMessage() throws {
        let v = try TestSupport.vector("envelope.json")
        let publicKey = TestSupport.hex(v["keys"]!["desktop"]!["publicKey"]!.string!)
        let signingBytes = TestSupport.hex(v["signingBytesHex"]!.string!)
        let signature = Data(base64Encoded: v["envelope"]!["signature"]!.string!)!
        let t = table
        func verify(_ message: Data, _ signature: Data, _ publicKey: Data) -> Int32 {
            publicKey.withUnsafeBytes { p in message.withUnsafeBytes { m in signature.withUnsafeBytes { s in
                t.p256_verify(t.user, p.bindMemory(to: UInt8.self).baseAddress, m.bindMemory(to: UInt8.self).baseAddress, message.count, s.bindMemory(to: UInt8.self).baseAddress)
            } } }
        }
        XCTAssertEqual(verify(signingBytes, signature, publicKey), 0)
        var other = signingBytes; other[other.count - 1] ^= 1
        XCTAssertNotEqual(verify(other, signature, publicKey), 0)
        var badSignature = signature; badSignature[10] ^= 1
        XCTAssertNotEqual(verify(signingBytes, badSignature, publicKey), 0)
        let stranger = provider.generateSoftwareKey().publicKey
        XCTAssertNotEqual(verify(signingBytes, signature, stranger), 0, "a different key")
    }

    func testSigningThroughAHandleVerifiesAndEveryKeyAgreesOnTheSecret() throws {
        let a = provider.generateSoftwareKey(), b = provider.generateSoftwareKey()
        let message = Data("crescent/v2/request\nGET\n/v2/ops".utf8)
        let signature = try provider.sign(handle: a.handle, message: message)
        XCTAssertEqual(signature.count, 64)
        XCTAssertTrue(CryptoProvider.verify(publicKey: a.publicKey, message: message, signature: signature))
        XCTAssertFalse(CryptoProvider.verify(publicKey: b.publicKey, message: message, signature: signature))
        XCTAssertEqual(try provider.ecdh(handle: a.handle, peerPublic: b.publicKey), try provider.ecdh(handle: b.handle, peerPublic: a.publicKey))
        XCTAssertEqual(try provider.ecdh(handle: a.handle, peerPublic: b.publicKey).count, 32)
        provider.release(handle: a.handle)
        XCTAssertThrowsError(try provider.sign(handle: a.handle, message: message), "a released handle is gone")
    }

    /// RFC 9180 Appendix A.3.1 (the HPKE suite's published vector): the scalars import to the stated public keys, and ECDH
    /// agrees from both sides; the core builds the rest of HPKE on these two operations.
    func testRFC9180KeysAndAgreement() throws {
        let v = try TestSupport.vector("hpke.json")["rfc9180"]!
        let skE = TestSupport.hex(v["skE"]!.string!), skR = TestSupport.hex(v["skR"]!.string!)
        let enc = TestSupport.hex(v["enc"]!.string!), pkR = TestSupport.hex(v["pkR"]!.string!)
        let e = try provider.importScalar(skE), r = try provider.importScalar(skR)
        XCTAssertEqual(e.publicKey, enc)
        XCTAssertEqual(r.publicKey, pkR)
        let fromSender = try provider.ecdh(handle: e.handle, peerPublic: pkR)
        let fromRecipient = try provider.ecdh(handle: r.handle, peerPublic: enc)
        XCTAssertEqual(fromSender, fromRecipient)
        XCTAssertEqual(fromSender.count, 32)
    }

    func testPublicKeyValidation() {
        let good = provider.generateSoftwareKey().publicKey
        XCTAssertTrue(CryptoProvider.isValidPublicKey(good))
        var compressedPrefix = good; compressedPrefix[0] = 0x02
        XCTAssertFalse(CryptoProvider.isValidPublicKey(compressedPrefix))
        var offCurve = good; offCurve[64] ^= 1
        XCTAssertFalse(CryptoProvider.isValidPublicKey(offCurve), "a point that is not on the curve")
        XCTAssertFalse(CryptoProvider.isValidPublicKey(Data(count: 65)))
        XCTAssertFalse(CryptoProvider.isValidPublicKey(good.dropLast()))
        let t = table
        XCTAssertEqual(good.withUnsafeBytes { t.p256_validate_public(t.user, $0.bindMemory(to: UInt8.self).baseAddress) }, 0)
        XCTAssertNotEqual(offCurve.withUnsafeBytes { t.p256_validate_public(t.user, $0.bindMemory(to: UInt8.self).baseAddress) }, 0)
    }

    func testRandomBytesDifferAndAFixedSourceIsHonoured() {
        let t = table
        var a = [UInt8](repeating: 0, count: 16), b = [UInt8](repeating: 0, count: 16)
        XCTAssertEqual(t.random_bytes(t.user, &a, 16), 0)
        XCTAssertEqual(t.random_bytes(t.user, &b, 16), 0)
        XCTAssertNotEqual(a, b)
        let fixed = CryptoProvider(randomSource: { Data(repeating: 7, count: $0) })
        let ft = fixed.makeTable()
        XCTAssertEqual(ft.random_bytes(ft.user, &a, 16), 0)
        XCTAssertEqual(a, [UInt8](repeating: 7, count: 16))
    }
}
