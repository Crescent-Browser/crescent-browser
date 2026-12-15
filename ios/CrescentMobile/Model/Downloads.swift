import Foundation
import Observation
import WebKit

/// Files the person downloads from pages (`WKDownload`), kept in `Documents/Downloads` so the Files app shows them under
/// On My iPhone › Crescent › Downloads, and listed in Settings › Downloads.
///
/// The name a site suggests is only a suggestion: `safeFilename` makes it a single, visible, reasonably long file name, and a name the
/// list or the folder already has gets " (2)", " (3)"… so a download never replaces another file, and no two rows share one.
@MainActor
@Observable
final class DownloadCenter: NSObject {
    struct Item: Identifiable, Codable, Equatable {
        enum State: String, Codable { case running, finished, failed }
        var id: UUID
        var filename: String
        /// Where it came from (web addresses only; a `data:` or `blob:` source is not kept).
        var source: URL?
        var date: Date
        var bytes: Int64 = 0
        var state: State = .running
        /// What went wrong, for a failed download.
        var problem: String?
    }

    /// What happened to a download, for the window showing its page (a toast).
    enum Event { case started, finished, failed }

    static let cancelled = "Cancelled"
    /// The most the list keeps; the oldest finished rows go from the list. Their files stay in the Downloads folder (the person's: Files shows them);
    /// only Remove and Remove All delete a file.
    static let limit = 500

    /// The newest first, as the list shows them.
    private(set) var items: [Item] = []
    /// Progress of the running downloads, 0…1 (not saved).
    private(set) var progress: [UUID: Double] = [:]
    let directory: URL
    @ObservationIgnored private let listFile: URL
    @ObservationIgnored private var running: [ObjectIdentifier: (id: UUID, download: WKDownload, page: UUID?)] = [:]
    /// Downloads started from a private tab: the file is the person's to keep, but where it came from is not written down.
    @ObservationIgnored private var unrecorded: Set<ObjectIdentifier> = []
    @ObservationIgnored private var observations: [UUID: NSKeyValueObservation] = [:]
    /// Called for every start, finish and failure, with the page the download came from.
    @ObservationIgnored var onEvent: ((Item, Event, UUID?) -> Void)?

    init(directory: URL? = nil, listFile: URL? = nil) {
        let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        self.directory = directory ?? documents.appendingPathComponent("Downloads", isDirectory: true)
        let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        self.listFile = listFile ?? support.appendingPathComponent("downloads.json")
        super.init()
        load()
    }

    /// Where `Settings › Downloads` and the folder live for the app (the UI-test reset clears both).
    nonisolated static var standardLocations: [URL] {
        let fm = FileManager.default
        return [fm.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("Downloads", isDirectory: true),
                fm.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("downloads.json")]
    }

    // MARK: Tracking

    /// Takes over a download WebKit started for a page.
    func track(_ download: WKDownload, page: UUID?, isPrivate: Bool = false) {
        download.delegate = self
        running[ObjectIdentifier(download)] = (UUID(), download, page)
        if isPrivate { unrecorded.insert(ObjectIdentifier(download)) }
    }

    /// Stops a running download. WebKit only calls the completion handler (not `didFail`), so the clean-up happens here.
    func cancel(_ id: UUID) {
        guard let (key, entry) = running.first(where: { $0.value.id == id }) else { return }
        entry.download.cancel { [weak self] _ in
            Task { @MainActor in self?.end(key, problem: Self.cancelled) }
        }
    }

    /// Removes a download from the list and its file from the phone (a running one is stopped first).
    func remove(_ id: UUID) {
        cancel(id)
        guard let index = items.firstIndex(where: { $0.id == id }) else { return }
        let item = items.remove(at: index)
        if item.state != .failed { try? FileManager.default.removeItem(at: fileURL(item)) }    // a failed one left no file
        save()
    }

    /// Stops everything, empties the list and the Downloads folder.
    func removeAll() {
        for id in running.values.map(\.id) { cancel(id) }
        items.removeAll()
        progress.removeAll()
        if let files = try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil) {
            for file in files { try? FileManager.default.removeItem(at: file) }
        }
        save()
    }

    func fileURL(_ item: Item) -> URL { directory.appendingPathComponent(item.filename, isDirectory: false) }

    // MARK: File names

    /// A name the phone can store as one visible file: no folders, no control or direction-changing characters, no leading dot, at most
    /// 255 bytes with its extension kept, and never empty.
    nonisolated static func safeFilename(_ suggested: String, fallback: URL? = nil) -> String {
        var name = suggested
        if name.trimmingCharacters(in: .whitespaces).isEmpty { name = fallback?.lastPathComponent ?? "" }
        let unsafe = CharacterSet(charactersIn: "/\\:")
        let invisible = CharacterSet.controlCharacters
            .union(CharacterSet(charactersIn: "\u{200E}\u{200F}\u{202A}\u{202B}\u{202C}\u{202D}\u{202E}\u{2066}\u{2067}\u{2068}\u{2069}\u{FEFF}"))
        name = String(String.UnicodeScalarView(name.unicodeScalars.compactMap { scalar in
            if invisible.contains(scalar) { return nil }
            return unsafe.contains(scalar) ? "_" : scalar
        }))
        name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        while name.hasPrefix(".") { name.removeFirst() }                 // not hidden
        while name.hasSuffix(".") || name.hasSuffix(" ") { name.removeLast() }
        if name.isEmpty || name == "_" { name = "download" }
        return limit(name, bytes: 255)
    }

    /// Shortens a name to `bytes` UTF-8 bytes, keeping its extension when it has a short one.
    nonisolated static func limit(_ name: String, bytes: Int, suffix: String = "") -> String {
        let ext = (name as NSString).pathExtension
        let keep = ext.isEmpty || ext.utf8.count > 16 ? "" : "." + ext
        var stem = keep.isEmpty ? name : String(name.dropLast(keep.count))
        while !stem.isEmpty, stem.utf8.count + suffix.utf8.count + keep.utf8.count > bytes { stem.removeLast() }
        return stem + suffix + keep
    }

    /// `name`, or "name (2).ext", "name (3).ext"… the first that no file in `directory` and no name in `taken` has.
    nonisolated static func unique(_ name: String, in directory: URL, taken: Set<String> = []) -> String {
        func free(_ candidate: String) -> Bool {
            !taken.contains(candidate) && !FileManager.default.fileExists(atPath: directory.appendingPathComponent(candidate).path)
        }
        if free(name) { return name }
        for n in 2...9999 {
            let candidate = limit(name, bytes: 255, suffix: " (\(n))")      // the number survives shortening
            if free(candidate) { return candidate }
        }
        return limit(name, bytes: 255, suffix: " \(UUID().uuidString)")
    }

    /// Puts a new download first in the list, and keeps the list to `limit` rows: the oldest that are not running go (not their files).
    func record(_ item: Item) {
        items.insert(item, at: 0)
        var surplus = items.count - Self.limit
        for index in items.indices.reversed() where surplus > 0 && items[index].state != .running {
            items.remove(at: index)
            surplus -= 1
        }
        save()
    }

    // MARK: Saving the list

    private func load() {
        guard let data = try? Data(contentsOf: listFile), let saved = try? JSONDecoder().decode([Item].self, from: data) else { return }
        let fm = FileManager.default
        items = saved.compactMap { item in
            var item = item
            let size = (try? fileURL(item).resourceValues(forKeys: [.fileSizeKey]).fileSize).flatMap { $0 }
            if item.state == .running {
                // Running when the app quit: WebKit may have finished it while the app was away. A file of the expected size is kept as
                // finished; anything else is a partial file and goes.
                if let size, item.bytes > 0, Int64(size) == item.bytes {
                    item.state = .finished
                } else {
                    try? fm.removeItem(at: fileURL(item))
                    item.state = .failed
                    item.problem = "Stopped when Crescent closed"
                }
                return item
            }
            if item.state == .finished, size == nil { return nil }          // deleted in the Files app
            return item
        }
        save()
    }

    private func save() {
        guard let data = try? JSONEncoder().encode(items) else { return }
        try? FileManager.default.createDirectory(at: listFile.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? data.write(to: listFile, options: .atomic)
    }

    /// A running download ended: finished (`problem` nil) or not.
    private func end(_ key: ObjectIdentifier, problem: String?) {
        guard let entry = running.removeValue(forKey: key) else { return }        // once only (cancel and didFail may both come)
        observations[entry.id] = nil
        progress[entry.id] = nil
        guard let index = items.firstIndex(where: { $0.id == entry.id }) else { return }
        if let problem {
            try? FileManager.default.removeItem(at: fileURL(items[index]))
            items[index].state = .failed
            items[index].problem = problem
        } else {
            items[index].state = .finished
            if let size = try? fileURL(items[index]).resourceValues(forKeys: [.fileSizeKey]).fileSize { items[index].bytes = Int64(size) }
        }
        save()
        onEvent?(items[index], problem == nil ? .finished : .failed, entry.page)
    }
}

extension DownloadCenter: WKDownloadDelegate {
    func download(_ download: WKDownload, decideDestinationUsing response: URLResponse, suggestedFilename: String) async -> URL? {
        guard let entry = running[ObjectIdentifier(download)] else { return nil }
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        // Every name in the list counts as taken, a failed one's too: deleting that row must never touch another download's file.
        let name = Self.unique(Self.safeFilename(suggestedFilename, fallback: response.url), in: directory, taken: Set(items.map(\.filename)))
        let origin = download.originalRequest?.url ?? response.url
        let source = origin.flatMap { ["http", "https"].contains($0.scheme?.lowercased() ?? "") ? $0 : nil }
        let item = Item(id: entry.id, filename: name, source: unrecorded.remove(ObjectIdentifier(download)) != nil ? nil : source, date: Date(),
                        bytes: max(0, response.expectedContentLength))
        record(item)
        progress[entry.id] = 0
        observations[entry.id] = download.progress.observe(\.fractionCompleted) { [weak self] progress, _ in
            let fraction = progress.fractionCompleted
            Task { @MainActor in if self?.progress[entry.id] != nil { self?.progress[entry.id] = fraction } }
        }
        onEvent?(item, .started, entry.page)
        return directory.appendingPathComponent(name, isDirectory: false)
    }

    func downloadDidFinish(_ download: WKDownload) {
        end(ObjectIdentifier(download), problem: nil)
    }

    func download(_ download: WKDownload, didFailWithError error: Error, resumeData: Data?) {
        let cancelled = (error as NSError).domain == NSURLErrorDomain && (error as NSError).code == NSURLErrorCancelled
        end(ObjectIdentifier(download), problem: cancelled ? Self.cancelled : error.localizedDescription)
    }
}
