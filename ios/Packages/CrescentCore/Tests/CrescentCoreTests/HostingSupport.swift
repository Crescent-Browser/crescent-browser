import CryptoKit
import Foundation
@testable import CrescentCore

// The protocol's vectors of a library that moves, and a place that answers as a Hub, used by the tests of this package and by the app's (ios/project.yml
// lists this file for the app's).

/// `vectors/hosting-transfer.json`: a vault on the computer `desktop` with this phone (`phone1`) in it, which goes to the service `cloud` (the receipt `up`)
/// and back to the computer (the receipt `home`).
struct HostingVectors {
    let json: JSON

    static func load() throws -> HostingVectors {
        var url = URL(fileURLWithPath: #filePath)
        while url.path != "/" {
            url.deleteLastPathComponent()
            let file = url.appendingPathComponent("packages/protocol/vectors/hosting-transfer.json")
            if FileManager.default.fileExists(atPath: file.path) { return HostingVectors(json: try JSON(parsing: Data(contentsOf: file))) }
        }
        fatalError("packages/protocol/vectors not found above \(#filePath)")
    }

    var vault: String { json["vault"]!.string! }
    var chain: [JSON] { json["chains"]!["base"]!.array! }
    var up: JSON { json["records"]!["up"]! }
    var home: JSON { json["records"]!["home"]! }

    private static func bytes(_ hex: String) -> Data {
        var data = Data()
        var rest = Substring(hex)
        while !rest.isEmpty { data.append(UInt8(rest.prefix(2), radix: 16)!); rest = rest.dropFirst(2) }
        return data
    }

    /// The public key of `desktop`, `phone1`, `cloud` or `cloud2`.
    func key(_ name: String) -> Data { Self.bytes(json["secretKeys"]![name]!["publicKey"]!.string!) }
    func scalar(_ name: String) -> Data { Self.bytes(json["secretKeys"]![name]!["privateKey"]!.string!) }
    func privateKey(_ name: String) -> P256.Signing.PrivateKey { try! P256.Signing.PrivateKey(rawRepresentation: scalar(name)) }

    /// The record that made `phone1` a device of the vault: what an approval hands a phone.
    var phoneRecord: JSON { chain.first { $0["device"]?.string == DeviceID.of(publicKey: key("phone1")) }! }

    /// A move the vectors do not have: from `source` to `destination` after `previous`, signed by both ends and by the computer `member`.
    func move(after previous: JSON, from source: String, to destination: String, member: String) throws -> JSON {
        var payload = previous["payload"]!.object!
        payload["index"] = .int(payload["index"]!.int! + 1)
        payload["prev"] = .string(SHA256.hash(data: previous.serialized()).map { String(format: "%02x", $0) }.joined())
        payload["moveId"] = .string(UUID().uuidString.lowercased())
        payload["source"] = .string(key(source).base64EncodedString())
        payload["destination"] = .string(key(destination).base64EncodedString())
        payload["member"] = .string(DeviceID.of(publicKey: key(member)))
        let signed = JSON.object(payload).serialized()
        func signature(_ role: String, _ name: String) throws -> JSON {
            let text = Data("crescent/v2/hosting-transfer/\(role)".utf8) + Data([0]) + signed
            return .string(try privateKey(name).signature(for: text).rawRepresentation.base64EncodedString())
        }
        return .object(["payload": .object(payload), "memberSignature": try signature("member", member),
                        "sourceSignature": try signature("source", source), "destinationSignature": try signature("destination", destination)])
    }
}

/// A Hub as far as a test of following needs one: an empty journal that takes what is sent, every answer signed with its key. `prefix` is the path its
/// vault is under: `/v2/vaults/<vault>` for Crescent Cloud, nothing for a computer.
final class ScriptedPlace: HubHTTP, @unchecked Sendable {
    private let signer: P256.Signing.PrivateKey
    private let prefix: String
    private let lock = NSLock()
    private var stored: [HTTPRequest] = []
    private var accepted: [HTTPRequest] = []
    private var flags = (gone: false, moved: false)
    private var records: [JSON] = []

    init(signer: P256.Signing.PrivateKey, prefix: String) { self.signer = signer; self.prefix = prefix }

    private func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
    var requests: [HTTPRequest] { locked { stored } }
    /// The commands it took.
    var sent: [HTTPRequest] { locked { accepted } }
    /// Retired: it answers, and signs nothing.
    var gone: Bool { get { locked { flags.gone } } set { locked { flags.gone = newValue } } }
    /// Handed on: every answer is a signed HUB_MOVED.
    var moved: Bool { get { locked { flags.moved } } set { locked { flags.moved = newValue } } }
    var chain: [JSON] { get { locked { records } } set { locked { records = newValue } } }

    private func signed(_ status: Int, _ body: JSON, for request: HTTPRequest) -> HTTPResponse {
        let data = body.serialized()
        let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        let text = ["crescent/v2/response", request.headers["Crescent-Signature"] ?? "", String(status), digest].joined(separator: "\n")
        let signature = try! signer.signature(for: Data(text.utf8)).rawRepresentation.base64EncodedString()
        return HTTPResponse(status: status, headers: ["crescent-hub-signature": signature], body: data)
    }

    func send(_ request: HTTPRequest) async -> HTTPResponse {
        locked { stored.append(request) }
        if gone { return HTTPResponse(status: 404, headers: [:], body: Data(#"{"ok":false,"error":"NOT_FOUND"}"#.utf8)) }
        if moved { return signed(410, ["ok": false, "error": "HUB_MOVED"], for: request) }
        guard request.path.hasPrefix(prefix) else { return .unreachable }
        let call = String(request.path.dropFirst(prefix.count))
        switch (request.method, call.split(separator: "?").first.map(String.init) ?? call) {
        case ("GET", "/v2/bootstrap"): return signed(200, ["ok": true, "membership": .array(chain), "head": 0, "after": 0, "snapshot": .null], for: request)
        case ("GET", "/v2/handover"): return signed(200, ["ok": true, "v": 2, "moves": [], "membership": .array(chain)], for: request)
        case ("GET", "/v2/ops"): return signed(200, ["ok": true, "entries": [], "head": 0], for: request)
        case ("POST", "/v2/ack"): return signed(200, ["ok": true], for: request)
        case ("POST", "/v2/ops"):
            locked { accepted.append(request) }
            return signed(200, ["seq": .int(Int64(sent.count)), "duplicate": false], for: request)
        default: return signed(404, ["ok": false, "error": "NOT_FOUND"], for: request)
        }
    }
}
