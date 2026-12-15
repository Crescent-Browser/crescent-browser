import Foundation

/// An extension installed in one Profile. The desktop syncs only the ID and the
/// enabled state (plan.json syncScope); everything else here is this device's own.
struct ExtensionRecord: Codable, Identifiable, Equatable, Sendable {
    enum Origin: String, Codable, Sendable { case manual, synced }

    /// Chrome extension ID: 32 letters a–p.
    var id: String
    var profileID: UUID
    var name: String
    var version: String
    var enabled: Bool
    var origin: Origin
    /// Folder name under `Extensions/<profile>/`.
    var directoryName: String
    var installedAt: Date
    /// Plain-language compatibility notes shown to the person.
    var notes: [String]
    /// What the person approved. WebKit does not keep grants, so we reapply them at launch.
    var grantedPermissions: [String]
    var grantedHosts: [String]
    /// `false` for an extension that arrived from the desktop's list: nothing is granted and it
    /// stays off until the person reviews what it asks for on this phone.
    var approved: Bool = true

    /// One Profile's copy of an extension, as a single key.
    var key: String { "\(profileID.uuidString)/\(id)" }
}

/// The list of installed extensions, kept as one JSON file.
final class ExtensionRegistry {
    private(set) var records: [ExtensionRecord]
    private let file: URL

    init(file: URL) {
        self.file = file
        if let data = try? Data(contentsOf: file),
           let decoded = try? JSONDecoder.crescent.decode([ExtensionRecord].self, from: data) {
            // A damaged or hand-edited record must never steer a file-system operation.
            records = decoded.filter { CRXPackage.isValidID($0.id) && $0.directoryName == $0.id }
        } else {
            records = []
        }
    }

    func records(for profileID: UUID) -> [ExtensionRecord] { records.filter { $0.profileID == profileID } }
    func record(id: String, profileID: UUID) -> ExtensionRecord? { records.first { $0.id == id && $0.profileID == profileID } }

    /// Saves first and publishes second: if the write fails, memory and disk still agree.
    func upsert(_ record: ExtensionRecord) throws {
        var updated = records
        if let index = updated.firstIndex(where: { $0.key == record.key }) { updated[index] = record } else { updated.append(record) }
        try save(updated)
        records = updated
    }

    func remove(id: String, profileID: UUID) throws {
        let updated = records.filter { !($0.id == id && $0.profileID == profileID) }
        try save(updated)
        records = updated
    }

    func removeAll(profileID: UUID) throws {
        let updated = records.filter { $0.profileID != profileID }
        try save(updated)
        records = updated
    }

    private func save(_ list: [ExtensionRecord]) throws {
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder.crescent.encode(list).write(to: file, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
    }
}

/// Where extension packages come from.
protocol ExtensionPackageSource: Sendable {
    func fetch(id: String) async throws -> Data
}

/// The Chrome Web Store update endpoint. Packages are verified against the
/// requested ID after download, so the route is not trusted for integrity.
struct WebStoreSource: ExtensionPackageSource {
    static let defaultMaxBytes = 100 * 1024 * 1024
    var base = URL(string: "https://clients2.google.com/service/update2/crx")!
    var maxBytes = WebStoreSource.defaultMaxBytes

    enum FetchError: Error, Equatable { case badID, http(Int), tooLarge, empty, network }

    func url(for id: String) throws -> URL {
        guard CRXPackage.isValidID(id) else { throw FetchError.badID }
        var components = URLComponents(url: base, resolvingAgainstBaseURL: false)!
        components.queryItems = [
            .init(name: "response", value: "redirect"),
            .init(name: "prodversion", value: "130.0.0.0"),
            .init(name: "acceptformat", value: "crx3"),
            .init(name: "x", value: "id=\(id)&installsource=ondemand&uc"),
        ]
        return components.url!
    }

    func fetch(id: String) async throws -> Data {
        try await BoundedDownload(limit: maxBytes).run(try url(for: id))
    }
}

/// Downloads at most `limit` bytes and stops the transfer the moment it is exceeded, so a hostile
/// server cannot fill the phone's storage before a size check gets to run.
private final class BoundedDownload: NSObject, URLSessionDataDelegate, @unchecked Sendable {
    private let limit: Int
    private var buffer = Data()
    private var continuation: CheckedContinuation<Data, Error>?
    private let lock = NSLock()

    init(limit: Int) { self.limit = limit }

    func run(_ url: URL) async throws -> Data {
        try await withCheckedThrowingContinuation { continuation in
            self.continuation = continuation
            let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
            session.dataTask(with: url).resume()
            session.finishTasksAndInvalidate()
        }
    }

    private func finish(_ result: Result<Data, Error>) {
        lock.lock(); defer { lock.unlock() }
        guard let continuation else { return }
        self.continuation = nil
        continuation.resume(with: result)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
        if let http = response as? HTTPURLResponse, http.statusCode != 200 {
            finish(.failure(WebStoreSource.FetchError.http(http.statusCode))); completionHandler(.cancel); return
        }
        if response.expectedContentLength > Int64(limit) {
            finish(.failure(WebStoreSource.FetchError.tooLarge)); completionHandler(.cancel); return
        }
        completionHandler(.allow)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
        buffer.append(data)
        if buffer.count > limit {
            finish(.failure(WebStoreSource.FetchError.tooLarge))
            dataTask.cancel()
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if error != nil { finish(.failure(WebStoreSource.FetchError.network)); return }
        finish(buffer.isEmpty ? .failure(WebStoreSource.FetchError.empty) : .success(buffer))
    }
}

/// Pulls a 32-letter ID out of what a person pasted: an ID or a Web Store URL.
enum ExtensionIDParser {
    static func id(from input: String) -> String? {
        let trimmed = input.trimmingCharacters(in: .whitespacesAndNewlines)
        if CRXPackage.isValidID(trimmed) { return trimmed }
        // https, and exactly a Web Store host: a look-alike such as "evilchromewebstore.google.com.example" is not one.
        guard let url = URL(string: trimmed), url.scheme == "https",
              let host = url.host()?.lowercased(), ["chromewebstore.google.com", "chrome.google.com"].contains(host) else { return nil }
        return url.pathComponents.reversed().first { CRXPackage.isValidID($0) }
    }
}

/// What WebKit's extension engine is known not to run, so the person is told
/// before they depend on it. This is advice, not a gate: WebKit's own parse
/// errors are shown too, and an extension that loads is allowed to run.
enum ExtensionCompatibility {
    private static let permissionNotes: [String: String] = [
        "webRequestBlocking": "blocks network requests, which Safari’s engine does not allow",
        "sidePanel": "uses a side panel, which iOS has no place for",
        "offscreen": "uses offscreen documents",
        "debugger": "uses the debugger",
        "proxy": "changes proxy settings",
        "identity": "signs in through the browser",
        "desktopCapture": "captures the screen",
        "tabCapture": "captures tab audio and video",
        "pageCapture": "saves pages as MHTML",
        "nativeMessaging": "talks to a program on the computer",
        "system.cpu": "reads system information", "system.memory": "reads system information", "system.storage": "reads system information",
        "vpnProvider": "provides a VPN", "printing": "prints", "ttsEngine": "provides speech",
    ]

    static func notes(manifest: [String: Any]) -> [String] {
        var notes: [String] = []
        let permissions = (manifest["permissions"] as? [String] ?? []) + (manifest["optional_permissions"] as? [String] ?? [])
        for permission in permissions.sorted() {
            if let why = permissionNotes[permission] { notes.append("Needs “\(permission)”, which \(why). Parts of it may not work on iOS.") }
        }
        if manifest["devtools_page"] != nil { notes.append("Adds a developer-tools panel, which iOS does not show.") }
        if (manifest["manifest_version"] as? Int ?? 3) < 2 { notes.append("Uses an old manifest format that Safari’s engine may reject.") }
        return notes
    }
}
