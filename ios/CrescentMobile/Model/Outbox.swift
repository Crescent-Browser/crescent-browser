import Foundation

/// One change the person made on this phone that the desktop has not seen yet.
///
/// The Share extension and the app both write here. Each command is its own
/// file named by a time-ordered key, so two processes can append without a lock
/// and a crash can lose at most the command being written (writes are atomic).
/// When the sync core (#64/#65) lands, the app drains this directory into the
/// core's own outbox; until then it is the durable queue.
struct OutboxCommand: Codable, Equatable, Sendable, Identifiable {
    enum Kind: String, Codable, Sendable {
        /// Pin a URL into a Space (from the Share sheet or the app).
        case pinURL
    }

    /// Idempotency key: the Hub deduplicates by it, so retries are safe.
    var id: UUID
    var kind: Kind
    var createdAt: Date
    var url: URL
    var title: String?
    /// Target Space. `nil` means "the person's default Space when this is applied".
    var spaceID: UUID?
    var profileID: UUID?
    /// Where the command came from, for the command layer (#69).
    var origin: String

    static let maxTitleLength = 500
    static let maxTitleBytes = 2_000
    /// The largest command file read: the extension writes a few KB (a bounded title and address), the importer bounds anything bigger than that which still decodes (up to
    /// here), and a file larger than this is not a command (it is left where it is, never read into memory).
    static let maxFileBytes = 1024 * 1024
    static let maxURLLength = 8_192

    /// A copy whose free-text fields are bounded, so a hostile or accidental giant title
    /// cannot bloat the queue and every later scan of it.
    func bounded() -> OutboxCommand {
        var copy = self
        if let title, title.count > Self.maxTitleLength || title.utf8.count > Self.maxTitleBytes {
            // (characters, and bytes: one character can be many bytes, so 500 of them can fill a file)
            var kept = "", bytes = 0
            for character in title.prefix(Self.maxTitleLength) {
                let size = String(character).utf8.count
                if bytes + size > Self.maxTitleBytes { break }
                kept.append(character); bytes += size
            }
            copy.title = kept
        }
        return copy
    }

    /// `true` for the web addresses a pin may hold.
    var isAcceptable: Bool {
        ["http", "https"].contains(url.scheme?.lowercased() ?? "") && url.absoluteString.count <= Self.maxURLLength
    }
}

struct Outbox: Sendable {
    let directory: URL

    init(directory: URL) {
        self.directory = directory
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
    }

    /// The queue the app and its Share extension share. `nil` when there is no shared
    /// container, in which case nothing may be reported as saved.
    static var sharedWithApp: Outbox? {
        guard let root = AppGroup.sharedContainerURL else { return nil }
        return Outbox(directory: root.appendingPathComponent("outbox", isDirectory: true))
    }

    static var shared: Outbox { Outbox(directory: AppGroup.directory("outbox")) }

    private func names() -> [String] {
        ((try? FileManager.default.contentsOfDirectory(atPath: directory.path)) ?? [])
            .filter { $0.hasSuffix(".json") }
            .sorted()
    }

    /// Appends a command, once per id. A second append of the same id returns the first
    /// file, so a retry or a replay after a crash cannot queue it twice. The file name
    /// sorts by creation time (ms), then id.
    @discardableResult
    func append(_ command: OutboxCommand) throws -> URL {
        let suffix = "-\(command.id.uuidString).json"
        if let existing = names().first(where: { $0.hasSuffix(suffix) }) {
            return directory.appendingPathComponent(existing)
        }
        let stamp = String(format: "%020.0f", command.createdAt.timeIntervalSince1970 * 1000)
        let file = directory.appendingPathComponent("\(stamp)\(suffix)")
        // Readable by the app after first unlock, including from a background refresh.
        try JSONEncoder.crescent.encode(command).write(to: file, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        return file
    }

    /// Pending commands, oldest first, at most `limit` of them. Unreadable files are
    /// skipped, never deleted.
    func pending(limit: Int = .max) -> [(command: OutboxCommand, file: URL)] {
        var result: [(OutboxCommand, URL)] = []
        for name in names() {
            if result.count >= limit { break }
            let file = directory.appendingPathComponent(name)
            if let size = (try? FileManager.default.attributesOfItem(atPath: file.path))?[.size] as? Int, size > OutboxCommand.maxFileBytes { continue }
            guard let data = try? Data(contentsOf: file),
                  let command = try? JSONDecoder.crescent.decode(OutboxCommand.self, from: data) else { continue }
            result.append((command, file))
        }
        return result
    }

    /// How many files are waiting, without reading them.
    func pendingCount() -> Int { names().count }

    /// Removes a command once it has been durably applied elsewhere. A file that is
    /// already gone counts as removed; any other failure is reported.
    func remove(_ file: URL) throws {
        do { try FileManager.default.removeItem(at: file) }
        catch let error as CocoaError where error.code == .fileNoSuchFile || error.code == .fileReadNoSuchFile { return }
    }
}
