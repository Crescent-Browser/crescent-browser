import Foundation

/// Reads and writes the browser model as one JSON file, atomically.
///
/// A crash mid-write leaves the previous file intact. A file that cannot be
/// decoded is moved aside (not deleted) so a bug never silently erases a
/// person's tabs, and the app starts from a fresh model.
struct SnapshotFile: Sendable {
    let url: URL

    static var standard: SnapshotFile {
        SnapshotFile(url: AppGroup.directory("state").appendingPathComponent("model.json"))
    }

    enum LoadResult {
        case missing
        case loaded(ModelSnapshot)
        /// Could not be read; `kept` says whether it was set aside for recovery.
        case unreadable(kept: Bool)
        /// Written by a newer version of the app. Left exactly as it is.
        case newerVersion
        /// There, and not readable **yet**: the phone has not been unlocked since it started (the app was started in the background). The file is the person's and
        /// is not touched; it is read when the phone is unlocked (`AppEnvironment.savedModelIsReadable`).
        case locked
    }

    /// - Parameter protectedDataAvailable: whether the phone has been unlocked since it started (`UIApplication.isProtectedDataAvailable`).
    /// - Parameter settingAside: whether a file that cannot be read or decoded is moved aside (the app's own start: it also sets its Snapshot folder aside with it). A
    ///   reader that is not the app (the Share extension's list of Spaces) must not: the app would then find no file and no one to tell it a model was damaged, and
    ///   would prune the Snapshots the damaged model referred to.
    func loadResult(protectedDataAvailable: Bool = true, settingAside: Bool = true) -> LoadResult {
        guard let data = try? Data(contentsOf: url) else {
            // No file is a first launch.
            guard FileManager.default.fileExists(atPath: url.path) else { return .missing }
            // A file that is there and cannot be read while the phone has not been unlocked since it restarted (the app was started in the background) is the
            // person's, and the lock will pass: it is left alone, and the app reads it when the phone is unlocked. One that cannot be read with the phone
            // unlocked will not be readable by waiting (a folder in its place, no permission): it is set aside like one that cannot be decoded.
            guard protectedDataAvailable else { return .locked }
            return settingAside ? setAside() : .unreadable(kept: false)
        }
        if let probe = try? JSONDecoder.crescent.decode(VersionProbe.self, from: data), probe.version > ModelSnapshot.currentVersion {
            return .newerVersion
        }
        if let snapshot = try? JSONDecoder.crescent.decode(ModelSnapshot.self, from: data), let repaired = snapshot.repaired() {
            return .loaded(repaired)
        }
        return settingAside ? setAside() : .unreadable(kept: false)
    }

    private func setAside() -> LoadResult {
        let aside = url.deletingLastPathComponent()
            .appendingPathComponent("model.unreadable-\(Int(Date().timeIntervalSince1970)).json")
        do { try FileManager.default.moveItem(at: url, to: aside); return .unreadable(kept: true) }
        catch { return .unreadable(kept: false) }
    }

    private struct VersionProbe: Decodable { var version: Int }

    func load() -> ModelSnapshot? {
        if case .loaded(let snapshot) = loadResult() { return snapshot }
        return nil
    }

    /// The model, if it can be read, for a reader that is not the app: a file that cannot be read is left exactly where it is.
    func loadWithoutSettingAside() -> ModelSnapshot? {
        if case .loaded(let snapshot) = loadResult(settingAside: false) { return snapshot }
        return nil
    }

    func save(_ snapshot: ModelSnapshot) throws {
        let data = try JSONEncoder.crescent.encode(snapshot)
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(),
                                                withIntermediateDirectories: true)
        try data.write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
    }
}

/// Saves the model shortly after it changes, and immediately when asked.
@MainActor
final class DebouncedSaver {
    private let file: SnapshotFile
    private let delay: Duration
    private var pending: Task<Void, Never>?
    private let provider: () -> ModelSnapshot?
    /// Off when the file on disk must not be overwritten (it is from a newer app, or could not be set aside).
    var isEnabled = true

    init(file: SnapshotFile, delay: Duration = .milliseconds(400), provider: @escaping () -> ModelSnapshot?) {
        self.file = file
        self.delay = delay
        self.provider = provider
    }

    func schedule() {
        pending?.cancel()
        pending = Task { [weak self] in
            guard let self else { return }
            try? await Task.sleep(for: delay)
            guard !Task.isCancelled else { return }
            flushNow()
        }
    }

    /// Writes now. Returns whether the snapshot is on disk, so a caller that is about to
    /// delete its own copy of a change can keep it when the write failed.
    @discardableResult
    func flushNow() -> Bool {
        pending?.cancel()
        pending = nil
        guard isEnabled, let snapshot = provider() else { return false }
        do { try file.save(snapshot); return true } catch { return false }
    }
}

extension JSONEncoder {
    static let crescent: JSONEncoder = {
        let e = JSONEncoder()
        e.dateEncodingStrategy = .millisecondsSince1970
        e.outputFormatting = [.sortedKeys]
        return e
    }()
}

extension JSONDecoder {
    static let crescent: JSONDecoder = {
        let d = JSONDecoder()
        d.dateDecodingStrategy = .millisecondsSince1970
        return d
    }()
}

/// Per-tab page state (back/forward list and scroll), saved as a file so a relaunch restores a
/// tab without a network reload where WebKit allows it. A file belongs to one Profile **and** one
/// tab, and records the page it was captured at, so it can never be applied to another Profile
/// or to a newer page.
struct InteractionStateStore: Sendable {
    let directory: URL

    static var standard: InteractionStateStore {
        InteractionStateStore(directory: AppGroup.directory("tab-state"))
    }

    private func base(_ node: UUID, _ profile: UUID) -> URL {
        directory.appendingPathComponent("\(profile.uuidString).\(node.uuidString)")
    }

    func save(_ data: Data, for node: UUID, profile: UUID, url: URL?) {
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let file = base(node, profile)
        // The state first, and the address it was captured at only once the state is down: if the state cannot be written the old pair stays as it was (an old state and its own
        // address), where writing the new address over an old state would restore the previous page's history into the tab.
        do { try data.write(to: file.appendingPathExtension("state"), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication]) } catch { return }
        try? Data((url?.absoluteString ?? "").utf8).write(to: file.appendingPathExtension("url"), options: .atomic)
    }

    /// The state for this tab in this Profile, only if it was captured at `url`.
    func load(_ node: UUID, profile: UUID, matching url: URL?) -> Data? {
        let file = base(node, profile)
        guard let data = try? Data(contentsOf: file.appendingPathExtension("state")) else { return nil }
        let saved = (try? String(contentsOf: file.appendingPathExtension("url"), encoding: .utf8)) ?? ""
        guard saved == (url?.absoluteString ?? "") else { return nil }
        return data
    }

    /// Removes every Profile's state for a tab.
    func remove(_ node: UUID) {
        let files = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        for file in files where file.deletingPathExtension().lastPathComponent.hasSuffix(".\(node.uuidString)") {
            try? FileManager.default.removeItem(at: file)
        }
    }

    /// Deletes state for tabs that no longer exist, or that now belong to another Profile.
    /// `live` maps each page to its current Profile.
    func prune(keeping live: [UUID: UUID]) {
        let files = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        for file in files {
            let parts = file.deletingPathExtension().lastPathComponent.split(separator: ".")
            guard parts.count == 2, let profile = UUID(uuidString: String(parts[0])), let node = UUID(uuidString: String(parts[1])),
                  live[node] == profile else {
                try? FileManager.default.removeItem(at: file)
                continue
            }
        }
    }
}
