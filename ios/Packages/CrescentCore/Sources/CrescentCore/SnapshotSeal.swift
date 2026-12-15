import CCrescentCore
import Foundation

/// A snapshot's reference as the synced tree carries it (SPEC 6.9, the `capture` group): which sealed file on the Hub, how to open it, and when
/// and how it was taken. The key is the file's own, drawn when the file was sealed; it travels only inside the encrypted sync data.
public struct SnapshotReference: Sendable, Equatable, Codable, Hashable {
    /// SHA-256 of the sealed file, 64 lower-case hex.
    public var hash: String
    /// The sealed file's length (1 to 12 MiB).
    public var bytes: Int
    /// The file's AES-256-GCM key, 32 bytes as base64.
    public var key: String
    /// Milliseconds since the Unix epoch.
    public var capturedAt: Int64
    /// `page` or `reader`.
    public var mode: String

    public init(hash: String, bytes: Int, key: String, capturedAt: Int64, mode: String) {
        self.hash = hash; self.bytes = bytes; self.key = key; self.capturedAt = capturedAt; self.mode = mode
    }

    /// What a node's `capture` group says, or `nil` when it is not a well-formed capture (a reader of the core's view skips what it cannot read).
    public init?(json: JSON) {
        guard let hash = json["hash"]?.string, FileHash.isValid(hash), let bytes = json["bytes"]?.int, (1...(12 << 20)).contains(bytes),
              let key = json["key"]?.string, Data(base64Encoded: key)?.count == 32, let at = json["capturedAt"]?.int, at > 0,
              let mode = json["mode"]?.string, mode == "page" || mode == "reader" else { return nil }
        self.init(hash: hash, bytes: Int(bytes), key: key, capturedAt: at, mode: mode)
    }

    /// The `capture` group, for a command that sets it.
    public var json: JSON {
        ["hash": .string(hash), "bytes": .int(Int64(bytes)), "key": .string(key), "capturedAt": .int(capturedAt), "mode": .string(mode)]
    }
}

/// A file sealed for the Hub: the bytes to upload, and the reference's fields the caller completes with `capturedAt` and `mode`.
public struct SealedFile: Sendable, Equatable {
    public var sealed: Data
    public var hash: String
    public var bytes: Int
    public var key: String

    public init(sealed: Data, hash: String, bytes: Int, key: String) { self.sealed = sealed; self.hash = hash; self.bytes = bytes; self.key = key }
}

public enum FileSealError: Error, Equatable {
    /// Over 12 MiB once sealed (`TOO_LARGE`).
    case tooLarge
    /// Not a vault id, or not a capture (`BAD_REQUEST`).
    case badRequest
    /// Not the file this capture names: the length or the hash differs (`BLOB_MISMATCH`). Ask again, or put yours back.
    case mismatch
    /// It does not open with this key in this vault (`BAD_CIPHERTEXT`).
    case damaged
    case core(String)
}

/// Sealing and opening a snapshot's file with the shared core (`crescent_file_seal`, `crescent_file_open`, SPEC 6.9): `nonce ‖ AES-256-GCM(key, nonce,
/// aad = "crescent/v2/blob" 0x00 ‖ vault, file)`, with a key of the file's own. Swift never does this by itself: one sealer, the core's.
public enum SnapshotSeal {
    /// Seals `file` for the vault with a fresh random key and nonce.
    public static func seal(_ file: Data, vault: String, crypto: CryptoProvider) throws -> SealedFile {
        guard !vault.utf8.contains(0) else { throw FileSealError.badRequest }
        var table = crypto.makeTable()
        var sealed = crescent_buffer(data: nil, size: 0)
        var info = crescent_buffer(data: nil, size: 0)
        defer { crescent_buffer_free(&sealed); crescent_buffer_free(&info) }
        let status: crescent_status = withExtendedLifetime(crypto) {
            file.withUnsafeBytes { raw in
                vault.withCString { vaultText in
                    crescent_file_seal(&table, vaultText, raw.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!, raw.count, &sealed, &info)
                }
            }
        }
        guard status == CRESCENT_OK else { throw FileSealError.core(CoreError.name(Int32(status.rawValue))) }
        guard let answer = try? JSON(parsing: bytes(of: info)) else { throw FileSealError.core("BAD_ANSWER") }
        guard answer.isOK, let hash = answer["hash"]?.string, let count = answer["bytes"]?.int, let key = answer["key"]?.string else {
            switch answer.errorCode {
            case "TOO_LARGE": throw FileSealError.tooLarge
            case "BAD_REQUEST": throw FileSealError.badRequest
            default: throw FileSealError.core(answer.errorCode ?? "UNKNOWN")
            }
        }
        return SealedFile(sealed: bytes(of: sealed), hash: hash, bytes: Int(count), key: key)
    }

    /// Opens a file the Hub returned (or this phone kept) for `reference`. It checks the length and the hash before it decrypts.
    public static func open(_ sealed: Data, vault: String, reference: SnapshotReference, crypto: CryptoProvider) throws -> Data {
        guard !vault.utf8.contains(0) else { throw FileSealError.badRequest }
        var table = crypto.makeTable()
        var file = crescent_buffer(data: nil, size: 0)
        var info = crescent_buffer(data: nil, size: 0)
        defer { crescent_buffer_free(&file); crescent_buffer_free(&info) }
        let capture = reference.json.text
        let status: crescent_status = withExtendedLifetime(crypto) {
            sealed.withUnsafeBytes { raw in
                vault.withCString { vaultText in
                    capture.withCString { captureText in
                        crescent_file_open(&table, vaultText, captureText, raw.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!, raw.count, &file, &info)
                    }
                }
            }
        }
        guard status == CRESCENT_OK else { throw FileSealError.core(CoreError.name(Int32(status.rawValue))) }
        guard let answer = try? JSON(parsing: bytes(of: info)) else { throw FileSealError.core("BAD_ANSWER") }
        guard answer.isOK else {
            switch answer.errorCode {
            case "BLOB_MISMATCH": throw FileSealError.mismatch
            case "BAD_CIPHERTEXT": throw FileSealError.damaged
            case "BAD_REQUEST": throw FileSealError.badRequest
            default: throw FileSealError.core(answer.errorCode ?? "UNKNOWN")
            }
        }
        return bytes(of: file)
    }

    private static func bytes(of buffer: crescent_buffer) -> Data { buffer.data.map { Data(bytes: $0, count: buffer.size) } ?? Data() }
}
