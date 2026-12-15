import Foundation

/// The Snapshots kept on this phone: one file each, named by the id in its tab's `SnapshotCapture`. Either the page as the shared core wrote it
/// (`<id>.html`: a snapshot only this phone has), or, once a snapshot has a place on the Hub, the sealed file the Hub keeps (`<id>.sealed`, SPEC 6.9): the
/// one that was uploaded or fetched, kept as it is so the phone can put it back if the Hub loses it, and opened with the file's key when it is shown.
///
/// They live in Application Support, not Caches, so iOS never removes one without a word (docs/page-snapshots-ios.md, section 4). Nothing here
/// reads a file: the page was written by the shared core (`SnapshotCore`), and what a snapshot says about itself is checked by the core before it
/// is shown. A file nothing refers to any more goes (`prune`).
struct SnapshotStore: Sendable {
    let directory: URL

    /// `directory` lets tests use a throwaway folder.
    init(directory: URL? = nil) {
        self.directory = directory ?? Self.standardDirectory
    }

    static var standardDirectory: URL {
        let support = (try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true))
            ?? FileManager.default.temporaryDirectory
        return support.appendingPathComponent("Snapshots", isDirectory: true)
    }

    func url(for id: UUID) -> URL { directory.appendingPathComponent("\(id.uuidString.lowercased()).html", isDirectory: false) }
    func sealedURL(for id: UUID) -> URL { directory.appendingPathComponent("\(id.uuidString.lowercased()).sealed", isDirectory: false) }

    /// Keeps a snapshot's file (atomically: a crash mid-write leaves nothing half-written under its name).
    func write(_ html: Data, id: UUID) throws {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        try html.write(to: url(for: id), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
    }

    /// The page's bytes, or nil when this phone has no such page as written (a sealed copy is `readSealed`).
    func read(_ id: UUID) -> Data? { try? Data(contentsOf: url(for: id)) }

    /// Keeps the sealed file of a snapshot (atomically, like `write`).
    func writeSealed(_ sealed: Data, id: UUID) throws {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        try sealed.write(to: sealedURL(for: id), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
    }

    /// The sealed file's bytes, or nil when this phone has none.
    func readSealed(_ id: UUID) -> Data? { try? Data(contentsOf: sealedURL(for: id)) }

    /// Whether this phone keeps a copy of the snapshot, in either form.
    func contains(_ id: UUID) -> Bool {
        FileManager.default.fileExists(atPath: url(for: id).path) || FileManager.default.fileExists(atPath: sealedURL(for: id).path)
    }

    func remove(_ id: UUID) {
        try? FileManager.default.removeItem(at: url(for: id))
        try? FileManager.default.removeItem(at: sealedURL(for: id))
    }

    // A sealed file made to replace another (a snapshot sealed again for a new vault) waits beside it until the model that names it is saved, so a stop never leaves
    // a reference to a file that is not there, or a file whose key is nowhere.
    func pendingSealedURL(for id: UUID) -> URL { directory.appendingPathComponent("\(id.uuidString.lowercased()).sealed.new", isDirectory: false) }

    func writePendingSealed(_ sealed: Data, id: UUID) throws {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        try sealed.write(to: pendingSealedURL(for: id), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
    }

    func readPendingSealed(_ id: UUID) -> Data? { try? Data(contentsOf: pendingSealedURL(for: id)) }

    func removePendingSealed(_ id: UUID) { try? FileManager.default.removeItem(at: pendingSealedURL(for: id)) }

    /// Puts the waiting sealed file in place of the one it replaces.
    @discardableResult
    func promotePendingSealed(_ id: UUID) -> Bool {
        guard FileManager.default.fileExists(atPath: pendingSealedURL(for: id).path) else { return false }
        return (try? FileManager.default.replaceItemAt(sealedURL(for: id), withItemAt: pendingSealedURL(for: id))) != nil
    }

    /// Drops only the page as written (once the sealed copy stands in for it).
    func removeWritten(_ id: UUID) { try? FileManager.default.removeItem(at: url(for: id)) }

    /// Drops only the sealed copy (a damaged one, to be fetched again).
    func removeSealed(_ id: UUID) { try? FileManager.default.removeItem(at: sealedURL(for: id)) }

    /// Deletes every file whose id is not in `keeping`. Returns how many went.
    @discardableResult
    func prune(keeping: Set<UUID>) -> Int {
        guard let files = try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil) else { return 0 }
        var removed = 0
        for file in files where ["html", "sealed", "new"].contains(file.pathExtension) {
            // (`<id>.html`, `<id>.sealed`, `<id>.sealed.new`)
            guard let id = UUID(uuidString: String(file.lastPathComponent.prefix(36))), keeping.contains(id) else {
                try? FileManager.default.removeItem(at: file)
                removed += 1
                continue
            }
        }
        return removed
    }

    /// Moves the whole folder next to itself under another name (`Snapshots.unreadable-<stamp>`), when it holds anything: the files that went with a model
    /// that was set aside for recovery (`SnapshotFile.loadResult`), which nothing in the model that replaces it names. Returns whether the folder holds no files
    /// any more (it had none, or it was moved): `false` when the move failed, and then nothing may be pruned.
    @discardableResult
    func setAside(stamp: Int) -> Bool {
        let files = (try? FileManager.default.contentsOfDirectory(atPath: directory.path)) ?? []
        guard !files.isEmpty else { return true }
        let aside = directory.deletingLastPathComponent().appendingPathComponent("\(directory.lastPathComponent).unreadable-\(stamp)", isDirectory: true)
        return (try? FileManager.default.moveItem(at: directory, to: aside)) != nil
    }

    /// What the snapshots on this phone add up to, in bytes (for Settings).
    var totalBytes: Int {
        let files = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: [.fileSizeKey])) ?? []
        return files.reduce(0) { $0 + ((try? $1.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0) }
    }

    /// Where the UI-test reset clears.
    static var standardLocations: [URL] { [standardDirectory] }
}
