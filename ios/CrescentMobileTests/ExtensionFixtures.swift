import Compression
import CryptoKit
import Foundation
import Security
@testable import Crescent

/// Builds ZIP and CRX3 files in memory so tests can exercise the real parsers
/// with valid, tampered and hostile packages.
enum Fixtures {
    // MARK: ZIP

    struct File { var name: String; var data: Data; var deflate = false; var unixMode: UInt32? = nil }

    static func zip(_ files: [File]) -> Data {
        var out = Data()
        var central = Data()
        for file in files {
            let name = Data(file.name.utf8)
            var body = file.data
            var method: UInt16 = 0
            if file.deflate, !file.data.isEmpty {
                var buffer = [UInt8](repeating: 0, count: file.data.count + 1024)
                let written = file.data.withUnsafeBytes { src in
                    compression_encode_buffer(&buffer, buffer.count, src.bindMemory(to: UInt8.self).baseAddress!, file.data.count, nil, COMPRESSION_ZLIB)
                }
                body = Data(buffer[0..<written]); method = 8
            }
            let offset = UInt32(out.count)
            let crc = ZipArchive.crc32(file.data)
            out.append(le32: 0x0403_4b50); out.append(le16: 20); out.append(le16: 0); out.append(le16: method)
            out.append(le16: 0); out.append(le16: 0x21); out.append(le32: crc)
            out.append(le32: UInt32(body.count)); out.append(le32: UInt32(file.data.count))
            out.append(le16: UInt16(name.count)); out.append(le16: 0); out.append(name); out.append(body)
            central.append(le32: 0x0201_4b50); central.append(le16: 20 | (3 << 8)); central.append(le16: 20); central.append(le16: 0)
            central.append(le16: method); central.append(le16: 0); central.append(le16: 0x21); central.append(le32: crc)
            central.append(le32: UInt32(body.count)); central.append(le32: UInt32(file.data.count))
            central.append(le16: UInt16(name.count)); central.append(le16: 0); central.append(le16: 0)
            central.append(le16: 0); central.append(le16: 0)
            central.append(le32: (file.unixMode ?? 0o100644) << 16); central.append(le32: offset); central.append(name)
        }
        let directoryOffset = UInt32(out.count)
        out.append(central)
        out.append(le32: 0x0605_4b50); out.append(le16: 0); out.append(le16: 0)
        out.append(le16: UInt16(files.count)); out.append(le16: UInt16(files.count))
        out.append(le32: UInt32(central.count)); out.append(le32: directoryOffset); out.append(le16: 0)
        return out
    }

    // MARK: CRX3

    struct Keys {
        let privateKey: SecKey
        let spki: Data
        var id: String { CRXPackage.extensionID(fromHash: Array(SHA256.hash(data: spki).prefix(16))) }
        var hash16: Data { Data(SHA256.hash(data: spki).prefix(16)) }
    }

    static func rsaKeys() -> Keys {
        let attrs: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeRSA, kSecAttrKeySizeInBits: 2048]
        let priv = SecKeyCreateRandomKey(attrs as CFDictionary, nil)!
        let pkcs1 = SecKeyCopyExternalRepresentation(SecKeyCopyPublicKey(priv)!, nil)! as Data
        let algorithm = Data([0x30, 0x0D, 0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01, 0x05, 0x00])
        return Keys(privateKey: priv, spki: der(0x30, algorithm + der(0x03, Data([0]) + pkcs1)))
    }

    static func ecKeys() -> Keys {
        let attrs: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeySizeInBits: 256]
        let priv = SecKeyCreateRandomKey(attrs as CFDictionary, nil)!
        let point = SecKeyCopyExternalRepresentation(SecKeyCopyPublicKey(priv)!, nil)! as Data
        let algorithm = Data([0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01, 0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07])
        return Keys(privateKey: priv, spki: der(0x30, algorithm + der(0x03, Data([0]) + point)))
    }

    /// A CRX3 for `zip`, signed by `signer`. `idKey` is the key whose hash is declared as the
    /// extension ID (normally the signer); a different one models a forged ID.
    static func crx3(zip: Data, signer: Keys, ecdsa: Bool = false, idKey: Keys? = nil) -> Data {
        let declared = (idKey ?? signer).hash16
        let signedHeader = proto(field: 1, bytes: declared)
        var message = Data("CRX3 SignedData".utf8) + Data([0])
        message.append(le32: UInt32(signedHeader.count)); message.append(signedHeader); message.append(zip)
        let algorithm: SecKeyAlgorithm = ecdsa ? .ecdsaSignatureMessageX962SHA256 : .rsaSignatureMessagePKCS1v15SHA256
        let signature = SecKeyCreateSignature(signer.privateKey, algorithm, message as CFData, nil)! as Data
        let proofBody = proto(field: 1, bytes: signer.spki) + proto(field: 2, bytes: signature)
        let header = proto(field: ecdsa ? 3 : 2, bytes: proofBody) + proto(field: 10000, bytes: signedHeader)
        var out = Data("Cr24".utf8)
        out.append(le32: 3); out.append(le32: UInt32(header.count)); out.append(header); out.append(zip)
        return out
    }

    // MARK: Encoding helpers

    static func der(_ tag: UInt8, _ content: Data) -> Data {
        var out = Data([tag])
        if content.count < 128 { out.append(UInt8(content.count)) }
        else if content.count < 256 { out.append(contentsOf: [0x81, UInt8(content.count)]) }
        else { out.append(contentsOf: [0x82, UInt8(content.count >> 8), UInt8(content.count & 0xFF)]) }
        return out + content
    }

    static func proto(field: Int, bytes: Data) -> Data {
        var out = Data()
        out.append(varint: UInt64(field << 3 | 2)); out.append(varint: UInt64(bytes.count)); out.append(bytes)
        return out
    }
}

extension Data {
    mutating func append(le16 value: UInt16) { append(contentsOf: [UInt8(value & 0xFF), UInt8(value >> 8)]) }
    mutating func append(le32 value: UInt32) { for shift in stride(from: 0, to: 32, by: 8) { append(UInt8((value >> UInt32(shift)) & 0xFF)) } }
    mutating func append(varint value: UInt64) {
        var v = value
        while v >= 0x80 { append(UInt8(v & 0x7F) | 0x80); v >>= 7 }
        append(UInt8(v))
    }
}
