import Foundation

/// Why a call about a snapshot's file did not give the person what they asked for (SPEC 8.8). Only what the phone can tell apart, and what it
/// does differently for, is a case of its own.
public enum FileFailure: Sendable, Equatable {
    /// No answer, or one that is not signed by the Hub this phone paired with; `why` is what the transport could tell.
    case unreachable(HTTPFailure?)
    /// The Hub answered but could not sign it (a 401 or 426: usually this phone's clock). Never believed.
    case rejected
    /// The desktop removed this phone (`DEVICE_REVOKED`).
    case revoked
    /// The Hub does not have that file (`NOT_FOUND`): it has not arrived yet, or it is gone.
    case notFound
    /// The Hub answered other bytes than the file the hash names, or refused the bytes as not their hash (`BLOB_MISMATCH`).
    case mismatch
    /// `TOO_LARGE`: over the 12 MiB a file may be.
    case tooLarge
    /// `STORAGE_FULL`: the Hub's room for files is used up.
    case storageFull
    /// The Hub is there and said to try again (`RATE_LIMITED`, `UNAVAILABLE`, a server error).
    case busy
    /// Any other protocol error: its code.
    case refused(String)
}

public enum FileFetch: Sendable, Equatable {
    /// The file's sealed bytes, whose SHA-256 is the hash that was asked for.
    case bytes(Data)
    case failed(FileFailure)
}

public enum FilePut: Sendable, Equatable {
    /// The Hub has the file now. `stored` is false when it already had it.
    case stored(Bool)
    case failed(FileFailure)
}

/// One entry of `GET /v2/blobs`.
public struct FileEntry: Sendable, Equatable {
    public var hash: String
    public var bytes: Int
    public init(hash: String, bytes: Int) { self.hash = hash; self.bytes = bytes }
}

enum FileHash {
    /// 64 lower-case hex characters: SHA-256 of the sealed file (SPEC 6.9).
    static func isValid(_ hash: String) -> Bool {
        hash.utf8.count == 64 && hash.utf8.allSatisfy { ($0 >= 0x30 && $0 <= 0x39) || ($0 >= 0x61 && $0 <= 0x66) }
    }
}

/// `FileFailure` as an `Error`, for the calls that return a `Result`.
public struct FileFailureError: Error, Sendable, Equatable {
    public var failure: FileFailure
    public init(_ failure: FileFailure) { self.failure = failure }
}
