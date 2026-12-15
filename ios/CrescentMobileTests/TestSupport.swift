import CrescentCore
import Foundation
import Network
@testable import Crescent

/// A throwaway directory for one test.
func makeTempDirectory(_ name: String = #function) -> URL {
    let url = FileManager.default.temporaryDirectory
        .appendingPathComponent("crescent-tests-\(UUID().uuidString)", isDirectory: true)
    try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
    return url
}

@MainActor
func makeEnvironment(directory: URL = makeTempDirectory(), snapshotURL: URL? = nil, rulesReady: Bool = true, sync: SyncEngine = SyncEngine(),
                     authenticator: DeviceOwnerAuthenticating? = nil, protectedDataAvailable: Bool = true, blocker: ContentBlocker? = nil,
                     siteBlocking: SiteBlocking? = nil, readProtectedData: (() -> Bool)? = nil,
                     removeAddressIndex: @escaping LocalIndexDeletion.RemoveFile = { try FileManager.default.removeItem(at: $0) },
                     account: AccountModel? = nil) -> AppEnvironment {
    let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
    let env = AppEnvironment(snapshotFile: SnapshotFile(url: snapshotURL ?? directory.appendingPathComponent("model.json")),
                          snapshotFiles: SnapshotStore(directory: directory.appendingPathComponent("Snapshots")),
                          settings: AppSettings(defaults: defaults),
                          outbox: Outbox(directory: directory.appendingPathComponent("outbox")),
                          sync: sync,
                          states: InteractionStateStore(directory: directory.appendingPathComponent("tab-state")),
                          blocker: blocker ?? ContentBlocker(bundle: .main,
                                                             overrideDirectory: directory.appendingPathComponent("blocking")),
                          extensionsRoot: directory.appendingPathComponent("Extensions"),
                          legacyQueue: directory.appendingPathComponent("sync-queue"),
                          tabSnapshots: TabSnapshots(directory: directory.appendingPathComponent("tab-snapshots")),
                          account: account,
                          downloads: DownloadCenter(directory: directory.appendingPathComponent("Downloads"),
                                                    listFile: directory.appendingPathComponent("downloads.json")),
                          authenticator: authenticator ?? FakeAuthenticator(),
                          readProtectedData: readProtectedData ?? { protectedDataAvailable },
                          siteBlocking: siteBlocking ?? SiteBlocking(defaults: UserDefaults(suiteName: "crescent-siteblocking-\(UUID().uuidString)")!),
                          removeAddressIndex: removeAddressIndex)
    if rulesReady { env.engine.markRulesReady() }
    return env
}

/// A tiny HTTP server on localhost for tests that need a real origin:
///   GET /set?name=value   sets a cookie and says so
///   GET /echo             returns the Cookie header the page sent
///   GET /file?name=x      a file to save (`Content-Disposition: attachment; filename="x"`)
///   anything else         returns a page titled with its path
final class LocalServer: @unchecked Sendable {
    private let listener: NWListener
    private let queue = DispatchQueue(label: "crescent.tests.server")
    private(set) var port: UInt16 = 0
    private let hitsLock = NSLock()
    private var hitPaths: [String] = []
    /// The paths asked for so far (a test that must see no request checks that this is empty).
    var hits: [String] { hitsLock.withLock { hitPaths } }

    /// `port` 0 picks a free one; a given port lets a test bring a server back where an earlier one was.
    init(port: UInt16 = 0) throws {
        let parameters = NWParameters.tcp
        parameters.allowLocalEndpointReuse = true
        listener = try NWListener(using: parameters, on: port == 0 ? .any : NWEndpoint.Port(rawValue: port)!)
    }

    func start() async throws {
        listener.newConnectionHandler = { [weak self] connection in self?.serve(connection) }
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            nonisolated(unsafe) var resumed = false
            listener.stateUpdateHandler = { [weak self] state in
                guard let self, !resumed else { return }
                switch state {
                case .ready:
                    resumed = true
                    self.port = self.listener.port?.rawValue ?? 0
                    cont.resume()
                case .failed(let error):
                    resumed = true
                    cont.resume(throwing: error)
                default: break
                }
            }
            listener.start(queue: queue)
        }
    }

    func stop() { listener.cancel() }

    func url(_ path: String) -> URL { URL(string: "http://127.0.0.1:\(port)\(path)")! }

    /// Paths that are never answered: the connection is held open and nothing comes back (a picture that never arrives).
    var neverAnswers: Set<String> = []
    private var heldConnections: [NWConnection] = []

    /// Answers some paths itself (a test's own pages): the type and the bytes, or nil to leave the path to the built-in answers.
    var route: (@Sendable (String) -> (contentType: String, body: Data)?)?

    private func serve(_ connection: NWConnection) {
        connection.start(queue: queue)
        connection.receive(minimumIncompleteLength: 1, maximumLength: 16384) { [self] data, _, _, _ in
            let request = String(decoding: data ?? Data(), as: UTF8.self)
            let lines = request.components(separatedBy: "\r\n")
            let target = lines.first?.split(separator: " ").dropFirst().first.map(String.init) ?? "/"
            self.hitsLock.withLock { self.hitPaths.append(target) }
            let cookie = lines.first { $0.lowercased().hasPrefix("cookie:") }?
                .dropFirst("cookie:".count).trimmingCharacters(in: .whitespaces) ?? ""
            if self.neverAnswers.contains(target.split(separator: "?").first.map(String.init) ?? target) {
                self.hitsLock.withLock { self.heldConnections.append(connection) }
                return
            }
            if let custom = self.route?(target) {
                let response = "HTTP/1.1 200 OK\r\nContent-Type: \(custom.contentType)\r\nConnection: close\r\nContent-Length: \(custom.body.count)\r\n\r\n"
                connection.send(content: Data(response.utf8) + custom.body, completion: .contentProcessed { _ in connection.cancel() })
                return
            }
            var headers = ["Content-Type: text/html; charset=utf-8", "Connection: close"]
            var title = target
            var body = "<p>\(target)</p>"
            if target.hasPrefix("/set?") {
                let pair = target.dropFirst("/set?".count)
                headers.append("Set-Cookie: \(pair); Path=/; Max-Age=3600")
                title = "set"
                body = "<p>cookie set \(pair)</p>"
            } else if target.hasPrefix("/blob") {
                let blob = String(repeating: "x", count: 2048)
                let response = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nConnection: close\r\nContent-Length: \(blob.utf8.count)\r\n\r\n" + blob
                connection.send(content: Data(response.utf8), completion: .contentProcessed { _ in connection.cancel() })
                return
            } else if target.hasPrefix("/file?name=") {
                // a file the page offers to save: `Content-Disposition: attachment` with the name asked for (percent-decoded)
                let name = String(target.dropFirst("/file?name=".count)).removingPercentEncoding ?? "file"
                let content = "hello from \(name)"
                let response = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Disposition: attachment; filename=\"\(name)\"\r\n"
                    + "Connection: close\r\nContent-Length: \(content.utf8.count)\r\n\r\n" + content
                connection.send(content: Data(response.utf8), completion: .contentProcessed { _ in connection.cancel() })
                return
            } else if target.hasPrefix("/echo") {
                title = "cookies:\(cookie)"
                body = "<p id=c>\(cookie)</p>"
            }
            let html = "<html><head><title>\(title)</title></head><body>\(body)</body></html>"
            let response = "HTTP/1.1 200 OK\r\n" + headers.joined(separator: "\r\n")
                + "\r\nContent-Length: \(html.utf8.count)\r\n\r\n" + html
            connection.send(content: Data(response.utf8), completion: .contentProcessed { _ in connection.cancel() })
        }
    }
}

/// Ends a test's use of a Profile: let go of its web views first, then delete its data. WebKit holds
/// the store open while any web view uses it, so deleting first would wait on ourselves.
@MainActor
func wipe(_ env: AppEnvironment, profile: UUID) async {
    for id in Array(env.engine.sessions.keys) { env.engine.discard(id, keepState: false) }
    // Not `destroy`: removing a store by identifier can stall WebKit for the tests that follow.
    await env.engine.profileStores.clearData(profileIDs: [profile])
}

/// A real Crescent Snapshot file (the shared writer's) of one paragraph, for tests that need a copy to show.
func makeSnapshotFile(text: String = "the copy", url: String = "https://example.com/live") throws -> Data {
    let json = #"{"v":1,"mode":"page","url":"\#(url)","title":"The page","capturedAt":1764151200000,"blocks":[{"t":"p","c":["\#(text)"]}]}"#
    return try SnapshotCore.write(extract: Data(json.utf8), images: []).html
}
