import Compression
import Foundation

/// A small, strict ZIP reader for extension packages.
///
/// Extension packages come from the network, so this reader refuses anything
/// unusual instead of trying to cope: ZIP64, encryption, symlinks, names that
/// climb out of the destination, and archives that would unpack to an
/// unreasonable size. Every entry's CRC-32 is checked.
struct ZipArchive: Sendable {
    enum ZipError: Error, Equatable {
        case notAnArchive
        case unsupported(String)
        case unsafePath(String)
        case tooLarge
        case corrupt(String)
    }

    struct Entry: Sendable, Equatable {
        var name: String
        var method: UInt16
        var crc32: UInt32
        var compressedSize: Int
        var size: Int
        var localHeaderOffset: Int
        var isDirectory: Bool { name.hasSuffix("/") }
    }

    static let maxEntries = 10_000
    static let maxFileSize = 64 * 1024 * 1024
    static let maxTotalSize = 256 * 1024 * 1024

    let data: Data
    let entries: [Entry]
    /// The archive's bytes, copied once. Reading an entry must not copy the whole archive.
    private let bytes: [UInt8]

    init(data: Data) throws {
        self.data = data
        let bytes = [UInt8](data)
        self.bytes = bytes
        self.entries = try Self.readDirectory(bytes)
    }

    // MARK: Directory

    private static func readDirectory(_ bytes: [UInt8]) throws -> [Entry] {
        guard bytes.count >= 22 else { throw ZipError.notAnArchive }
        // End of central directory: scan back over a possible comment.
        var eocd = -1
        var index = bytes.count - 22
        let lowest = max(0, bytes.count - 22 - 65_535)
        while index >= lowest {
            if bytes[index] == 0x50, bytes[index + 1] == 0x4b, bytes[index + 2] == 0x05, bytes[index + 3] == 0x06 {
                eocd = index
                break
            }
            index -= 1
        }
        guard eocd >= 0 else { throw ZipError.notAnArchive }
        let total = Int(le16(bytes, eocd + 10))
        let directorySize = Int(le32(bytes, eocd + 12))
        let directoryOffset = Int(le32(bytes, eocd + 16))
        if total == 0xFFFF || directorySize == 0xFFFF_FFFF || directoryOffset == 0xFFFF_FFFF {
            throw ZipError.unsupported("ZIP64")
        }
        guard total <= maxEntries else { throw ZipError.tooLarge }
        guard directoryOffset >= 0, directoryOffset + directorySize <= eocd else { throw ZipError.corrupt("directory bounds") }

        var entries: [Entry] = []
        var cursor = directoryOffset
        var totalSize = 0
        for _ in 0..<total {
            guard cursor + 46 <= bytes.count, le32(bytes, cursor) == 0x0201_4b50 else { throw ZipError.corrupt("directory entry") }
            let flags = le16(bytes, cursor + 8)
            let method = le16(bytes, cursor + 10)
            let crc = le32(bytes, cursor + 16)
            let compressed = Int(le32(bytes, cursor + 20))
            let size = Int(le32(bytes, cursor + 24))
            let nameLength = Int(le16(bytes, cursor + 28))
            let extraLength = Int(le16(bytes, cursor + 30))
            let commentLength = Int(le16(bytes, cursor + 32))
            let attributes = le32(bytes, cursor + 38)
            let offset = Int(le32(bytes, cursor + 42))
            guard cursor + 46 + nameLength + extraLength + commentLength <= bytes.count else { throw ZipError.corrupt("entry bounds") }
            if flags & 0x1 != 0 { throw ZipError.unsupported("encryption") }
            if compressed == 0xFFFF_FFFF || size == 0xFFFF_FFFF { throw ZipError.unsupported("ZIP64") }
            // Unix mode in the high 16 bits: refuse symbolic links.
            if (attributes >> 16) & 0o170000 == 0o120000 { throw ZipError.unsupported("symbolic link") }
            let nameBytes = Array(bytes[(cursor + 46)..<(cursor + 46 + nameLength)])
            guard let name = String(bytes: nameBytes, encoding: .utf8) else { throw ZipError.unsafePath("not UTF-8") }
            try validate(name)
            guard size <= maxFileSize else { throw ZipError.tooLarge }
            totalSize += size
            guard totalSize <= maxTotalSize else { throw ZipError.tooLarge }
            entries.append(Entry(name: name, method: method, crc32: crc, compressedSize: compressed,
                                 size: size, localHeaderOffset: offset))
            cursor += 46 + nameLength + extraLength + commentLength
        }
        try validateLayout(entries, bytes: bytes, directoryOffset: directoryOffset)
        return entries
    }

    /// One name means one thing: no duplicate paths (including case-folded ones, as on iOS's
    /// default file system), no path that is both a file and a folder, and no two entries whose
    /// stored bytes overlap or run into the directory.
    private static func validateLayout(_ entries: [Entry], bytes: [UInt8], directoryOffset: Int) throws {
        var seen: Set<String> = []
        var files: Set<String> = []
        var folders: Set<String> = []
        for entry in entries {
            let key = entry.name.precomposedStringWithCanonicalMapping.lowercased()
            guard seen.insert(key).inserted else { throw ZipError.unsafePath("duplicate \(entry.name)") }
            let trimmed = entry.isDirectory ? String(key.dropLast()) : key
            if entry.isDirectory { folders.insert(trimmed) } else { files.insert(trimmed) }
            // Every parent folder implied by the path.
            var parts = trimmed.split(separator: "/").dropLast()
            while !parts.isEmpty { folders.insert(parts.joined(separator: "/")); parts = parts.dropLast() }
        }
        if !files.isDisjoint(with: folders) { throw ZipError.unsafePath("a path is both a file and a folder") }
        var ranges: [(Int, Int)] = []
        for entry in entries {
            let header = entry.localHeaderOffset
            guard header >= 0, header + 30 <= bytes.count, le32(bytes, header) == 0x0403_4b50 else { throw ZipError.corrupt("local header") }
            let end = header + 30 + Int(le16(bytes, header + 26)) + Int(le16(bytes, header + 28)) + entry.compressedSize
            guard end <= directoryOffset else { throw ZipError.corrupt("entry runs into the directory") }
            ranges.append((header, end))
        }
        ranges.sort { $0.0 < $1.0 }
        for (previous, next) in zip(ranges, ranges.dropFirst()) where next.0 < previous.1 { throw ZipError.corrupt("overlapping entries") }
    }

    /// A name must stay inside the destination folder.
    static func validate(_ name: String) throws {
        if name.isEmpty || name.hasPrefix("/") || name.contains("\\") || name.contains("\0") { throw ZipError.unsafePath(name) }
        for part in name.split(separator: "/", omittingEmptySubsequences: false).dropLast(name.hasSuffix("/") ? 1 : 0) {
            if part == ".." || part == "." || part.isEmpty { throw ZipError.unsafePath(name) }
        }
    }

    // MARK: Reading

    func contents(of entry: Entry) throws -> Data {
        let header = entry.localHeaderOffset
        guard header >= 0, header + 30 <= bytes.count, Self.le32(bytes, header) == 0x0403_4b50 else { throw ZipError.corrupt("local header") }
        let nameLength = Int(Self.le16(bytes, header + 26))
        let extraLength = Int(Self.le16(bytes, header + 28))
        let start = header + 30 + nameLength + extraLength
        guard start >= 0, start + entry.compressedSize <= bytes.count else { throw ZipError.corrupt("entry data") }
        let raw = Data(bytes[start..<(start + entry.compressedSize)])
        let result: Data
        switch entry.method {
        case 0:
            result = raw
        case 8:
            result = try Self.inflate(raw, expectedSize: entry.size)
        default:
            throw ZipError.unsupported("compression method \(entry.method)")
        }
        guard result.count == entry.size else { throw ZipError.corrupt("size mismatch in \(entry.name)") }
        guard Self.crc32(result) == entry.crc32 else { throw ZipError.corrupt("checksum mismatch in \(entry.name)") }
        return result
    }

    func data(named name: String) throws -> Data? {
        guard let entry = entries.first(where: { $0.name == name }) else { return nil }
        return try contents(of: entry)
    }

    /// Writes every entry under `destination`, which must be empty or absent.
    func extract(to destination: URL) throws {
        let fm = FileManager.default
        try fm.createDirectory(at: destination, withIntermediateDirectories: true)
        let root = destination.standardizedFileURL.path
        for entry in entries {
            let target = destination.appendingPathComponent(entry.name).standardizedFileURL
            guard target.path == root || target.path.hasPrefix(root + "/") else { throw ZipError.unsafePath(entry.name) }
            if entry.isDirectory {
                try fm.createDirectory(at: target, withIntermediateDirectories: true)
            } else {
                try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
                try contents(of: entry).write(to: target, options: .atomic)
            }
        }
    }

    // MARK: Primitives

    private static func inflate(_ input: Data, expectedSize: Int) throws -> Data {
        if expectedSize == 0 {
            // An empty file's deflate stream is a few bytes; any real output means the size was a lie.
            var one = [UInt8](repeating: 0, count: 1)
            let produced = input.withUnsafeBytes { source -> Int in
                guard let base = source.bindMemory(to: UInt8.self).baseAddress else { return 0 }
                return compression_decode_buffer(&one, 1, base, input.count, nil, COMPRESSION_ZLIB)
            }
            guard produced == 0 else { throw ZipError.corrupt("declared empty but not empty") }
            return Data()
        }
        // One byte of slack: if the stream holds more than it declared, we see it instead of
        // silently truncating.
        var output = [UInt8](repeating: 0, count: expectedSize + 1)
        let written = input.withUnsafeBytes { source -> Int in
            guard let base = source.bindMemory(to: UInt8.self).baseAddress else { return 0 }
            return compression_decode_buffer(&output, expectedSize + 1, base, input.count, nil, COMPRESSION_ZLIB)
        }
        guard written == expectedSize else { throw ZipError.corrupt("inflate") }
        return Data(output[0..<expectedSize])
    }

    private static let crcTable: [UInt32] = (0..<256).map { n -> UInt32 in
        var c = UInt32(n)
        for _ in 0..<8 { c = c & 1 != 0 ? 0xEDB8_8320 ^ (c >> 1) : c >> 1 }
        return c
    }

    static func crc32(_ data: Data) -> UInt32 {
        var crc: UInt32 = 0xFFFF_FFFF
        for byte in data { crc = crcTable[Int((crc ^ UInt32(byte)) & 0xFF)] ^ (crc >> 8) }
        return crc ^ 0xFFFF_FFFF
    }

    private static func le16(_ b: [UInt8], _ i: Int) -> UInt16 { UInt16(b[i]) | UInt16(b[i + 1]) << 8 }
    private static func le32(_ b: [UInt8], _ i: Int) -> UInt32 {
        UInt32(b[i]) | UInt32(b[i + 1]) << 8 | UInt32(b[i + 2]) << 16 | UInt32(b[i + 3]) << 24
    }
}
