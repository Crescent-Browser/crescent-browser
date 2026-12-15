import XCTest
@testable import CrescentCore

/// The conformance vectors of `packages/protocol/vectors`, run through the C interface on the CryptoKit table.
/// Which files, and what part of them, the C interface can reach is stated per test.
final class VectorTests: XCTestCase {
    private let crypto = CryptoProvider()

    func testManifestHashesMatchTheFiles() throws {
        let manifest = try TestSupport.vector("manifest.json")
        let files = manifest["files"]?.object ?? manifest.object ?? [:]
        var checked = 0
        for (name, entry) in files where name.hasSuffix(".json") {
            let expected = entry.string ?? entry["sha256"]?.string
            guard let expected else { continue }
            let bytes = try Data(contentsOf: TestSupport.repoRoot.appendingPathComponent("packages/protocol/vectors/\(name)"))
            XCTAssertFalse(bytes.contains(13), "\(name) has a carriage return: check the vectors out with LF")
            XCTAssertEqual(sha256Hex(bytes), expected, name)
            checked += 1
        }
        XCTAssertGreaterThanOrEqual(checked, 11, "all eleven vector files are hashed")
    }

    private func sha256Hex(_ data: Data) -> String {
        var out = [UInt8](repeating: 0, count: 32)
        let t = crypto.makeTable()
        _ = data.withUnsafeBytes { t.sha256(t.user, $0.bindMemory(to: UInt8.self).baseAddress, data.count, &out) }
        return TestSupport.hex(Data(out))
    }

    /// canonical-json.json: every `encode` case gives the stated bytes and hash, every `reject` case is refused.
    func testCanonicalJSON() throws {
        let v = try TestSupport.vector("canonical-json.json")
        for c in v["encode"]!.array! {
            let name = c["name"]!.string!
            let canonical = try SyncCore.canonicalJSON(c["input"]!.string!)
            XCTAssertEqual(canonical, c["canonical"]!.string!, name)
            XCTAssertEqual(sha256Hex(Data(canonical.utf8)), c["sha256"]!.string!, name)
        }
        for c in v["reject"]!.array! {
            let name = c["name"]!.string!
            let input = c["input"]?.string ?? String(decoding: TestSupport.hex(c["inputHex"]!.string!), as: UTF8.self)
            XCTAssertThrowsError(try SyncCore.canonicalJSON(input), "\(name) must be refused") { error in
                guard case CoreError.refused(let code, _) = error else { return XCTFail("\(name): \(error)") }
                XCTAssertTrue(["BAD_JSON", "BAD_REQUEST"].contains(code), "\(name): \(code)")
            }
        }
    }

    /// positions.json: the `pos` cases (between two whole positions) and the `exhausted` cases. The midpoint, spread
    /// and reindex tables are internal to the core and are checked by the desktop's runner.
    func testPositions() throws {
        let v = try TestSupport.vector("positions.json")
        for c in v["pos"]!.array! {
            let r = try SyncCore.posBetween(before: c["before"]?.string, after: c["after"]?.string, suffix: c["suffix"]!.string!)
            XCTAssertEqual(r["pos"]?.string, c["pos"]!.string!, "between \(String(describing: c["before"])) and \(String(describing: c["after"]))")
        }
        for c in v["exhausted"]!.array! {
            let r = try SyncCore.posBetween(before: c["before"]?.string, after: c["after"]?.string, suffix: c["suffix"]!.string!)
            XCTAssertEqual(r.errorCode, c["expect"]!.string!, c["name"]!.string!)
        }
    }

    /// reducer.json: every scenario ends in the stated serialized state, state hash and conflict log.
    func testReducerScenarios() throws {
        let v = try TestSupport.vector("reducer.json")
        let scenarios = v["scenarios"]!.array!
        XCTAssertEqual(scenarios.count, 21)
        for s in scenarios {
            let name = s["name"]!.string!
            let r = try SyncCore.reduceScenario(crypto: crypto, scenario: s)
            let expect = s["expect"]!
            XCTAssertEqual(r["stateHash"]?.string, expect["stateHash"]!.string!, "\(name): state hash")
            XCTAssertEqual(r["state"], expect["state"], "\(name): serialized state")
            XCTAssertEqual(r["conflicts"], expect["conflicts"], "\(name): conflict log")
        }
    }

    // MARK: hub.json, the steps (the client flows need the core's internal bootstrap driver and are run by the desktop's runner)

    private func resolve(_ fixtures: JSON, _ value: JSON) -> JSON {
        switch value {
        case .object(let o):
            if let ref = o["$ref"]?.string {
                var node: JSON? = fixtures
                for part in ref.split(separator: ".") { node = node?[String(part)] }
                return node ?? .null
            }
            return .object(o.mapValues { resolve(fixtures, $0) })
        case .array(let a): return .array(a.map { resolve(fixtures, $0) })
        default: return value
        }
    }

    private func summarize(_ call: String, _ r: JSON) -> JSON {
        guard r.isOK else { return r }
        if call == "pull" {
            return ["ok": true, "head": r["head"] ?? .null, "compactedThrough": r["compactedThrough"] ?? .null,
                    "entries": .array((r["entries"]?.array ?? []).map { [$0["seq"] ?? .null, $0["kind"] ?? .null] })]
        }
        if call == "bootstrap" {
            return ["ok": true, "epoch": r["epoch"] ?? .null, "head": r["head"] ?? .null, "compactedThrough": r["compactedThrough"] ?? .null,
                    "after": r["after"] ?? .null, "membership": .int(Int64(r["membership"]?.array?.count ?? 0)),
                    "wrapEpochs": .array((r["wraps"]?.array ?? []).map { $0["epoch"] ?? .null }),
                    "snapshotUpTo": (r["snapshot"].flatMap { $0.isNull ? nil : $0["upTo"] }) ?? .null]
        }
        return r
    }

    private func matches(_ actual: JSON?, _ expect: JSON) -> Bool {
        switch expect {
        case .array(let e):
            guard case .array(let a)? = actual, a.count == e.count else { return false }
            return zip(a, e).allSatisfy { matches($0, $1) }
        case .object(let e):
            guard case .object(let a)? = actual else { return false }
            return e.allSatisfy { matches(a[$0.key], $0.value) }
        default: return actual == expect
        }
    }

    func testHubScenarioSteps() async throws {
        let v = try TestSupport.vector("hub.json")
        let fixtures = v["fixtures"]!
        var steps = 0
        var skippedBlobScenario = false
        for scenario in v["scenarios"]!.array! {
            let name = scenario["name"]!.string!
            // The files of SPEC 8.8 are the desktop's Hub's: this in-process Hub keeps none (`crescent_hub_call` answers UNAVAILABLE for a file call, by design),
            // so that scenario runs in the desktop's runner (with a `MemoryBlobStore`) and, for this phone's side of the same calls, against `crescent_dev_hub`
            // in `DevHubIntegrationTests` and against a scripted Hub in `HubClientTests`.
            if name == "blobs" { skippedBlobScenario = true; continue }
            let hub = try SyncHub(crypto: crypto, store: TestSupport.memoryStore(sealed: false))
            for (i, step) in scenario["steps"]!.array!.enumerated() {
                let call = step["call"]!.string!
                let args = resolve(fixtures, step["args"] ?? .array([]))
                let actual = summarize(call, try await hub.call(call, args: args, now: step["now"]?.int ?? 0))
                XCTAssertTrue(matches(actual, step["expect"]!), "\(name) step \(i) \(call): expected \(step["expect"]!.text), got \(actual.text)")
                steps += 1
            }
        }
        XCTAssertTrue(skippedBlobScenario, "the `blobs` scenario is still in hub.json (and still skipped here)")
        XCTAssertGreaterThan(steps, 200, "every scenario ran its steps")
    }

    /// transport.json `bonjour`: the vault hint, and the Hub's device id from its public key (envelope.json's desktop key is the vectors' Hub).
    func testBonjourHintAndDeviceIdMatchTheVectors() throws {
        let v = try TestSupport.vector("transport.json")["bonjour"]!
        XCTAssertEqual(BonjourHint.hint(vault: v["hintOf"]!["vault"]!.string!), v["hintOf"]!["vh"]!.string!)
        XCTAssertEqual(v["txt"]!["vh"]!.string!, v["hintOf"]!["vh"]!.string!)
        let key = TestSupport.hex(try TestSupport.vector("envelope.json")["keys"]!["desktop"]!["publicKey"]!.string!)
        XCTAssertEqual(DeviceID.of(publicKey: key), v["txt"]!["h"]!.string!, "the Hub's `h` is its device id")
    }
}
