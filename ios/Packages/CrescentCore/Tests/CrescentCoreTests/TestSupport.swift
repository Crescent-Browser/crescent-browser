import CryptoKit
import Foundation
@testable import CrescentCore

enum TestSupport {
    /// The repository root: the first ancestor of this file that has `packages/protocol/vectors`.
    static let repoRoot: URL = {
        var url = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        while url.path != "/" {
            if FileManager.default.fileExists(atPath: url.appendingPathComponent("packages/protocol/vectors/manifest.json").path) { return url }
            url.deleteLastPathComponent()
        }
        fatalError("packages/protocol/vectors not found above \(#filePath)")
    }()

    static func vector(_ name: String) throws -> JSON {
        try JSON(parsing: Data(contentsOf: repoRoot.appendingPathComponent("packages/protocol/vectors/\(name)")))
    }

    static func hex(_ text: String) -> Data {
        var data = Data()
        var index = text.startIndex
        while index < text.endIndex {
            let next = text.index(index, offsetBy: 2)
            data.append(UInt8(text[index..<next], radix: 16)!)
            index = next
        }
        return data
    }

    static func hex(_ data: Data) -> String { data.map { String(format: "%02x", $0) }.joined() }

    static func memoryStore(sealed: Bool = true) throws -> SQLiteStore {
        try SQLiteStore(inMemory: sealed ? MemorySealer() : nil)
    }

    static func now() -> Int64 { Int64(Date().timeIntervalSince1970 * 1000) }
}

/// A phone paired with an in-memory desktop and Hub through the C interface (no sockets): the phone core is a member and has bootstrapped,
/// or (`bootstrap: false`) has been approved and not yet bootstrapped. `desktop` signs as the Hub would.
struct PairedFixture {
    let phone: SyncCore
    let phoneCrypto: CryptoProvider
    let phoneHandle: UInt64
    let phoneID: String
    let desktop: SyncCore
    let desktopCrypto: CryptoProvider
    let desktopHandle: UInt64
    let desktopPublicKey: Data
    let hub: SyncHub

    static func make(bootstrap: Bool = true) async throws -> PairedFixture {
        let dcrypto = CryptoProvider(), pcrypto = CryptoProvider()
        let dkey = dcrypto.generateSoftwareKey(), pkey = pcrypto.generateSoftwareKey()
        let desktop = try await SyncCore.open(crypto: dcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        let phone = try await SyncCore.open(crypto: pcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await desktop.setDeviceKey(handle: dkey.handle, publicKey: dkey.publicKey)
        let set = try await phone.setDeviceKey(handle: pkey.handle, publicKey: pkey.publicKey)
        let hub = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        func call(_ name: String, _ args: JSON) async throws -> JSON { let r = try await hub.call(name, args: args, now: 1_000_000); precondition(r.isOK, "\(name) \(r.text)"); return r }
        func syncDesktop() async throws {
            let status = try await desktop.status()
            let pulled = try await hub.call("pull", args: [status["device"]!, status["cursor"] ?? 0, 1000], now: 1_000_000)
            _ = try await desktop.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
        }
        let created = try await desktop.createVault()
        _ = try await call("createVault", [created["record"]!])
        let kit = try await desktop.createRecoveryKit()
        _ = try await call("appendMember", [kit["record"]!])
        try await syncDesktop()
        _ = try await desktop.confirmKitSaved()
        let begun = try await desktop.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        let made = try await phone.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Phone", platform: "ios")
        let requested = try await desktop.pairingRequest(made["request"]!.text, now: 1_000_100)
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.pairingDecide(id: id, approve: true, now: 1_000_200)
        _ = try await call("appendMember", [decided["record"]!])
        _ = try await desktop.pairingPublish(id: id)
        _ = try await phone.pairingAccept(response: try await desktop.pairingStatus(id: id)["response"]!.text)
        if bootstrap {
            let boot = try await call("bootstrap", [set["device"]!])
            _ = try await phone.bootstrap(boot.text)
        }
        try await syncDesktop()
        return PairedFixture(phone: phone, phoneCrypto: pcrypto, phoneHandle: pkey.handle, phoneID: set["device"]!.string!, desktop: desktop,
                             desktopCrypto: dcrypto, desktopHandle: dkey.handle, desktopPublicKey: dkey.publicKey, hub: hub)
    }
}

/// A stand-in Hub: answers each request with what a closure says, signed (or not, or signed by another key) the way SPEC 10.2 describes.
final class ScriptedHub: HubHTTP, @unchecked Sendable {
    enum Signing { case by(CryptoProvider, UInt64), unsigned }
    /// What the Hub does with one request: answers (a status and the body's bytes), or the network fails.
    enum Outcome { case answer(Int, Data), failed(HTTPFailure) }
    let signing: Signing
    let handler: @Sendable (HTTPRequest) -> Outcome
    private let lock = NSLock()
    private var stored: [HTTPRequest] = []
    var requests: [HTTPRequest] { lock.lock(); defer { lock.unlock() }; return stored }
    private var cancelCalls = 0
    /// How many times the client gave up on what was in flight (the network path changed).
    var cancelledInFlight: Int { lock.lock(); defer { lock.unlock() }; return cancelCalls }
    func cancelInFlight() { lock.lock(); cancelCalls += 1; lock.unlock() }

    init(signing: Signing, handler: @escaping @Sendable (HTTPRequest) -> (status: Int, body: String)) {
        self.signing = signing
        self.handler = { request in let answer = handler(request); return .answer(answer.status, Data(answer.body.utf8)) }
    }

    /// For the calls whose answer is not JSON (a snapshot's file), or that fail.
    init(signing: Signing, outcome: @escaping @Sendable (HTTPRequest) -> Outcome) { self.signing = signing; self.handler = outcome }

    private func record(_ request: HTTPRequest) { lock.lock(); stored.append(request); lock.unlock() }

    func send(_ request: HTTPRequest) async -> HTTPResponse {
        record(request)
        switch handler(request) {
        case .failed(let failure): return .failed(failure)
        case .answer(let status, let body):
            var headers: [String: String] = [:]
            if case .by(let crypto, let handle) = signing, let requestSignature = request.headers["Crescent-Signature"] {
                let digest = SHA256.hash(data: body).map { String(format: "%02x", $0) }.joined()
                let text = ["crescent/v2/response", requestSignature, String(status), digest].joined(separator: "\n")
                headers["crescent-hub-signature"] = (try? crypto.sign(handle: handle, message: Data(text.utf8)))?.base64EncodedString()
            }
            // a file is told as it arrives, in two pieces, so a caller's progress can be seen
            if let progress = request.progress, !body.isEmpty { progress(Int64(body.count / 2), Int64(body.count)); progress(Int64(body.count), Int64(body.count)) }
            return HTTPResponse(status: status, headers: headers, body: body)
        }
    }
}
