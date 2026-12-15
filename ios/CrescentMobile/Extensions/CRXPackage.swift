import CryptoKit
import Foundation
import Security

/// A Chrome extension package (CRX3): a signed header, then a ZIP.
///
/// Verification binds the package to its extension ID. The header carries the
/// publisher's public keys and signatures over the ZIP; the extension ID is the
/// first 16 bytes of the SHA-256 of the publisher's key. Checking that the
/// signatures verify *and* that the ID matches the one we asked for means a
/// different package cannot be passed off under that ID, whatever the route.
struct CRXPackage: Sendable {
    enum CRXError: Error, Equatable {
        case notACRX
        case unsupportedVersion(UInt32)
        case malformedHeader
        case idMismatch(expected: String, actual: String)
        case noPublisherKey
        case badSignature
    }

    static let maxHeaderBytes = 256 * 1024
    static let maxProofs = 16

    let extensionID: String
    let archive: ZipArchive

    /// - Parameter expectedID: the 32-letter ID (a–p) the package must belong to.
    init(data: Data, expectedID: String) throws {
        let bytes = [UInt8](data)
        guard bytes.count > 12, Array(bytes[0..<4]) == Array("Cr24".utf8) else { throw CRXError.notACRX }
        let version = Self.le32(bytes, 4)
        guard version == 3 else { throw CRXError.unsupportedVersion(version) }
        let headerLength = Int(Self.le32(bytes, 8))
        // Real headers are a few hundred bytes. Bounding it bounds the work signature checking can be made to do.
        guard headerLength > 0, headerLength <= Self.maxHeaderBytes, 12 + headerLength < bytes.count else { throw CRXError.malformedHeader }
        let header = Array(bytes[12..<(12 + headerLength)])
        let zip = Data(bytes[(12 + headerLength)...])

        var rsaProofs: [(key: [UInt8], signature: [UInt8])] = []
        var ecdsaProofs: [(key: [UInt8], signature: [UInt8])] = []
        var signedHeaderData: [UInt8]?
        var reader = ProtoReader(header)
        while let field = try reader.next() {
            switch (field.number, field.payload) {
            case (2, .bytes(let value)): rsaProofs.append(try Self.proof(value))
            case (3, .bytes(let value)): ecdsaProofs.append(try Self.proof(value))
            case (10000, .bytes(let value)): signedHeaderData = value
            default: break
            }
        }
        guard let signedHeaderData, rsaProofs.count + ecdsaProofs.count <= Self.maxProofs else { throw CRXError.malformedHeader }
        var signedReader = ProtoReader(signedHeaderData)
        var crxID: [UInt8]?
        while let field = try signedReader.next() {
            if field.number == 1, case .bytes(let value) = field.payload { crxID = value }
        }
        guard let crxID, crxID.count == 16 else { throw CRXError.malformedHeader }

        let actual = Self.extensionID(fromHash: crxID)
        guard actual == expectedID else { throw CRXError.idMismatch(expected: expectedID, actual: actual) }

        // The signed message: context, length of the signed header, the header, the ZIP.
        var message = Data("CRX3 SignedData".utf8)
        message.append(0)
        var length = UInt32(signedHeaderData.count).littleEndian
        message.append(Data(bytes: &length, count: 4))
        message.append(contentsOf: signedHeaderData)
        message.append(zip)

        var publisherProven = false
        for proof in rsaProofs {
            try Self.verifyRSA(key: proof.key, signature: proof.signature, message: message)
            if Array(SHA256.hash(data: proof.key).prefix(16)) == crxID { publisherProven = true }
        }
        for proof in ecdsaProofs {
            try Self.verifyECDSA(key: proof.key, signature: proof.signature, message: message)
            if Array(SHA256.hash(data: proof.key).prefix(16)) == crxID { publisherProven = true }
        }
        guard publisherProven else { throw CRXError.noPublisherKey }

        self.extensionID = actual
        self.archive = try ZipArchive(data: zip)
    }

    // MARK: IDs

    /// Chrome shows the 16-byte hash as 32 hex digits mapped 0-f → a-p.
    static func extensionID(fromHash hash: [UInt8]) -> String {
        hash.map { byte in
            String(UnicodeScalar(UInt8(ascii: "a") + (byte >> 4))) + String(UnicodeScalar(UInt8(ascii: "a") + (byte & 0xF)))
        }.joined()
    }

    static func isValidID(_ id: String) -> Bool {
        id.count == 32 && id.utf8.allSatisfy { $0 >= UInt8(ascii: "a") && $0 <= UInt8(ascii: "p") }
    }

    // MARK: Signatures

    private static func proof(_ bytes: [UInt8]) throws -> (key: [UInt8], signature: [UInt8]) {
        var reader = ProtoReader(bytes)
        var key: [UInt8]?, signature: [UInt8]?
        while let field = try reader.next() {
            guard case .bytes(let value) = field.payload else { continue }
            if field.number == 1 { key = value } else if field.number == 2 { signature = value }
        }
        guard let key, let signature else { throw CRXError.malformedHeader }
        return (key, signature)
    }

    private static func verifyRSA(key spki: [UInt8], signature: [UInt8], message: Data) throws {
        // SecKey wants the PKCS#1 key inside the SubjectPublicKeyInfo wrapper.
        let pkcs1 = try DER.bitStringPayload(ofSubjectPublicKeyInfo: spki)
        let attributes: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeRSA, kSecAttrKeyClass: kSecAttrKeyClassPublic]
        guard let secKey = SecKeyCreateWithData(Data(pkcs1) as CFData, attributes as CFDictionary, nil),
              SecKeyVerifySignature(secKey, .rsaSignatureMessagePKCS1v15SHA256, message as CFData, Data(signature) as CFData, nil)
        else { throw CRXError.badSignature }
    }

    private static func verifyECDSA(key spki: [UInt8], signature: [UInt8], message: Data) throws {
        let point = try DER.bitStringPayload(ofSubjectPublicKeyInfo: spki)
        let attributes: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeyClass: kSecAttrKeyClassPublic]
        guard let secKey = SecKeyCreateWithData(Data(point) as CFData, attributes as CFDictionary, nil),
              SecKeyVerifySignature(secKey, .ecdsaSignatureMessageX962SHA256, message as CFData, Data(signature) as CFData, nil)
        else { throw CRXError.badSignature }
    }

    private static func le32(_ b: [UInt8], _ i: Int) -> UInt32 {
        UInt32(b[i]) | UInt32(b[i + 1]) << 8 | UInt32(b[i + 2]) << 16 | UInt32(b[i + 3]) << 24
    }
}

// MARK: - Minimal protobuf and DER readers (only what a CRX header needs)

struct ProtoReader {
    enum Payload { case varint(UInt64), bytes([UInt8]), other }
    struct Field { var number: Int; var payload: Payload }

    private let bytes: [UInt8]
    private var index = 0
    init(_ bytes: [UInt8]) { self.bytes = bytes }

    mutating func next() throws -> Field? {
        guard index < bytes.count else { return nil }
        let key = try varint()
        let number = Int(key >> 3)
        switch key & 7 {
        case 0: return Field(number: number, payload: .varint(try varint()))
        case 2:
            // Compare as UInt64 first: converting a huge length to Int, or adding it to the index,
            // would trap before the bounds check could refuse it.
            let wanted = try varint()
            guard wanted <= UInt64(bytes.count - index) else { throw CRXPackage.CRXError.malformedHeader }
            let length = Int(wanted)
            defer { index += length }
            return Field(number: number, payload: .bytes(Array(bytes[index..<(index + length)])))
        case 1: index += 8; guard index <= bytes.count else { throw CRXPackage.CRXError.malformedHeader }; return Field(number: number, payload: .other)
        case 5: index += 4; guard index <= bytes.count else { throw CRXPackage.CRXError.malformedHeader }; return Field(number: number, payload: .other)
        default: throw CRXPackage.CRXError.malformedHeader
        }
    }

    private mutating func varint() throws -> UInt64 {
        var result: UInt64 = 0
        var shift: UInt64 = 0
        while index < bytes.count, shift < 64 {
            let byte = bytes[index]
            index += 1
            result |= UInt64(byte & 0x7F) << shift
            if byte & 0x80 == 0 { return result }
            shift += 7
        }
        throw CRXPackage.CRXError.malformedHeader
    }
}

enum DER {
    /// The key bytes inside a SubjectPublicKeyInfo: `SEQUENCE { SEQUENCE alg, BIT STRING key }`.
    static func bitStringPayload(ofSubjectPublicKeyInfo spki: [UInt8]) throws -> [UInt8] {
        var cursor = 0
        func readHeader() throws -> (tag: UInt8, length: Int) {
            guard cursor + 2 <= spki.count else { throw CRXPackage.CRXError.malformedHeader }
            let tag = spki[cursor]
            var length = Int(spki[cursor + 1])
            cursor += 2
            if length & 0x80 != 0 {
                let count = length & 0x7F
                guard count > 0, count <= 3, cursor + count <= spki.count else { throw CRXPackage.CRXError.malformedHeader }
                length = 0
                for _ in 0..<count { length = length << 8 | Int(spki[cursor]); cursor += 1 }
            }
            return (tag, length)
        }
        let outer = try readHeader()
        guard outer.tag == 0x30 else { throw CRXPackage.CRXError.malformedHeader }
        let algorithm = try readHeader()
        guard algorithm.tag == 0x30, cursor + algorithm.length <= spki.count else { throw CRXPackage.CRXError.malformedHeader }
        cursor += algorithm.length
        let bits = try readHeader()
        guard bits.tag == 0x03, bits.length > 1, cursor + bits.length <= spki.count, spki[cursor] == 0 else { throw CRXPackage.CRXError.malformedHeader }
        return Array(spki[(cursor + 1)..<(cursor + bits.length)])
    }
}
