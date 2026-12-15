import Foundation

/// What a phone keeps of its private tabs so that they are still there after the app is closed or the phone restarts (owner, 2026-11-27): the address
/// and title of each, and nothing else, in a file of its own in the app's private folder. It is not the model file, so it is never synced to the
/// computer, never in the Archive, never told to the extensions and never part of a backup. A tab that is closed is gone from it at once, and
/// with no private tab left there is no file. Their cookies and site data are not kept: they are in memory only and go with the app, so a site
/// that was signed in asks again. The pages they showed are not recorded anywhere else either (the phone has no browsing history).
struct PrivateTabsFile: Sendable {
    let url: URL

    static var standard: PrivateTabsFile {
        let support = (try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true))
            ?? FileManager.default.temporaryDirectory
        return PrivateTabsFile(url: support.appendingPathComponent("PrivateTabs", isDirectory: true).appendingPathComponent("private-tabs.json"))
    }

    struct Entry: Codable, Equatable, Sendable {
        var id: UUID
        var profileID: UUID
        var url: URL
        var title: String
        var createdAt: Date
        var lastActiveAt: Date
    }

    private struct Contents: Codable {
        var version = 1
        var tabs: [Entry]
    }

    /// The tabs kept, none when there is no file or it is not a list this version knows (it is removed: it is only a list of tabs). `nil`: there is a
    /// file that could not be read now (the phone is locked after a restart and the app was started in the background): it is left exactly as it is, and
    /// nothing may be written over it.
    func load() -> [Entry]? {
        let fm = FileManager.default
        guard fm.fileExists(atPath: url.path) else { return [] }
        guard let data = try? Data(contentsOf: url) else { return nil }
        guard let contents = try? JSONDecoder.crescent.decode(Contents.self, from: data), contents.version == 1 else {
            try? fm.removeItem(at: url)
            return []
        }
        return contents.tabs
    }

    /// Writes the list; an empty one removes the file. Returns whether the file now says what was asked.
    @discardableResult
    func save(_ entries: [Entry]) -> Bool {
        let fm = FileManager.default
        guard !entries.isEmpty else {
            if !fm.fileExists(atPath: url.path) { return true }
            return (try? fm.removeItem(at: url)) != nil
        }
        do {
            var folder = url.deletingLastPathComponent()
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            var keep = URLResourceValues()           // never in a backup of the phone: the folder is excluded before anything is written into it
            keep.isExcludedFromBackup = true
            try folder.setResourceValues(keep)
            let data = try JSONEncoder.crescent.encode(Contents(tabs: entries))
            try data.write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            var written = url                        // (and the file itself: an atomic write makes a new one)
            try? written.setResourceValues(keep)
            return true
        } catch {
            return false
        }
    }
}

/// Saves the private tabs shortly after they change, and at once when asked (the app going to the background).
@MainActor
final class PrivateTabsSaver {
    private let file: PrivateTabsFile
    private let provider: () -> [PrivateTabsFile.Entry]
    private var pending: Task<Void, Never>?
    private var written: [PrivateTabsFile.Entry]?
    /// Called after the list was written (it changed: a tab came, went or moved on).
    var onWritten: (() -> Void)?
    /// Off when nothing may be written (the model on disk is from a newer app, or could not be set aside: this run keeps everything in memory).
    var isEnabled = true

    init(file: PrivateTabsFile, provider: @escaping () -> [PrivateTabsFile.Entry]) {
        self.file = file
        self.provider = provider
    }

    func schedule() {
        pending?.cancel()
        pending = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.flushNow()
        }
    }

    func flushNow() {
        pending?.cancel()
        pending = nil
        guard isEnabled else { return }
        let entries = provider()
        guard entries != written else { return }
        if file.save(entries) { written = entries; onWritten?() }
    }
}
