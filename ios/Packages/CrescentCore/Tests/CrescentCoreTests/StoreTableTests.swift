import CCrescentCore
import CryptoKit
import XCTest
@testable import CrescentCore

final class StoreTableTests: XCTestCase {
    private func makeStore(url: URL? = nil, sealer: any StoreSealer = MemorySealer()) throws -> (SQLiteStore, crescent_store) {
        let store = try url.map { try SQLiteStore(url: $0, sealer: sealer) } ?? SQLiteStore(inMemory: sealer)
        return (store, store.makeTable())
    }

    private func put(_ t: crescent_store, _ space: String, _ key: String, _ value: String) -> Int32 {
        let k = Array(key.utf8), v = Array(value.utf8)
        return t.put(t.user, space, k, k.count, v, v.count)
    }

    private func get(_ t: crescent_store, _ space: String, _ key: String) -> String? {
        let k = Array(key.utf8)
        var out = crescent_buffer(data: nil, size: 0)
        XCTAssertEqual(t.get(t.user, space, k, k.count, &out), 0)
        guard let data = out.data else { return nil }
        defer { free(data) }
        XCTAssertEqual(data[out.size], 0, "the buffer is NUL-terminated, like the reference store's")
        return String(decoding: UnsafeBufferPointer(start: data, count: out.size), as: UTF8.self)
    }

    private func scan(_ t: crescent_store, _ space: String, _ prefix: String, stopAfter: Int = .max) -> [String] {
        final class Box { var keys: [String] = []; var stopAfter = 0 }
        let box = Box(); box.stopAfter = stopAfter
        let p = Array(prefix.utf8)
        let status = t.scan(t.user, space, p, p.count, { ctx, key, keyLen, _, _ in
            let box = Unmanaged<Box>.fromOpaque(ctx!).takeUnretainedValue()
            box.keys.append(String(decoding: UnsafeBufferPointer(start: key, count: keyLen), as: UTF8.self))
            return box.keys.count >= box.stopAfter ? 1 : 0
        }, Unmanaged.passUnretained(box).toOpaque())
        _ = status
        return box.keys
    }

    func testTransactionsCommitAndRollBack() throws {
        let (store, t) = try makeStore()
        withExtendedLifetime(store) {
            XCTAssertNotEqual(put(t, "outbox", "a", "1"), 0, "a write outside a transaction is refused")
            XCTAssertEqual(t.begin(t.user), 0)
            XCTAssertNotEqual(t.begin(t.user), 0, "no nesting")
            XCTAssertEqual(put(t, "outbox", "a", "1"), 0)
            XCTAssertEqual(get(t, "outbox", "a"), "1", "a write is visible inside its transaction")
            XCTAssertEqual(t.rollback(t.user), 0)
            XCTAssertNil(get(t, "outbox", "a"), "rolled back")
            XCTAssertEqual(t.begin(t.user), 0)
            XCTAssertEqual(put(t, "outbox", "a", "2"), 0)
            XCTAssertEqual(t.commit(t.user), 0)
            XCTAssertEqual(get(t, "outbox", "a"), "2")
            XCTAssertNotEqual(t.commit(t.user), 0, "nothing to commit")
            XCTAssertEqual(t.begin(t.user), 0)
            XCTAssertEqual(t.del(t.user, "outbox", Array("a".utf8), 1), 0)
            XCTAssertEqual(t.commit(t.user), 0)
            XCTAssertNil(get(t, "outbox", "a"))
        }
    }

    func testScanVisitsAPrefixInByteOrderWithinOneSpace() throws {
        let (store, t) = try makeStore()
        withExtendedLifetime(store) {
            XCTAssertEqual(t.begin(t.user), 0)
            for key in ["b2", "a1", "b1", "b10", "c", "b"] { XCTAssertEqual(put(t, "s", key, key.uppercased()), 0) }
            XCTAssertEqual(put(t, "other", "b9", "x"), 0)
            XCTAssertEqual(t.commit(t.user), 0)
            XCTAssertEqual(scan(t, "s", "b"), ["b", "b1", "b10", "b2"])
            XCTAssertEqual(scan(t, "s", ""), ["a1", "b", "b1", "b10", "b2", "c"])
            XCTAssertEqual(scan(t, "s", "zz"), [])
            XCTAssertEqual(scan(t, "s", "b", stopAfter: 2), ["b", "b1"], "the callback can stop a scan")
            XCTAssertEqual(scan(t, "missing", ""), [])
        }
    }

    func testBinaryKeysAndValuesAndHighBytePrefixes() throws {
        let store = try SQLiteStore(inMemory: nil)
        let t = store.makeTable()
        XCTAssertEqual(t.begin(t.user), 0)
        let key: [UInt8] = [0x00, 0xFF, 0x01], value: [UInt8] = [0, 0, 7, 0]
        XCTAssertEqual(t.put(t.user, "bin", key, 3, value, 4), 0)
        XCTAssertEqual(t.put(t.user, "bin", [0xFF, 0xFF], 2, [1], 1), 0)
        XCTAssertEqual(t.put(t.user, "bin", [0xFF, 0xFF, 0x00], 3, [2], 1), 0)
        XCTAssertEqual(t.commit(t.user), 0)
        var out = crescent_buffer(data: nil, size: 0)
        XCTAssertEqual(t.get(t.user, "bin", key, 3, &out), 0)
        XCTAssertEqual(out.size, 4)
        XCTAssertEqual(Array(UnsafeBufferPointer(start: out.data, count: 4)), value)
        free(out.data)
        XCTAssertEqual(SQLiteStore.upperBound(of: Data([0x61, 0xFF])), Data([0x62]))
        XCTAssertNil(SQLiteStore.upperBound(of: Data([0xFF, 0xFF])))
        var seen = 0
        let status = t.scan(t.user, "bin", [0xFF, 0xFF], 2, { ctx, _, _, _, _ in ctx!.assumingMemoryBound(to: Int.self).pointee += 1; return 0 }, &seen)
        XCTAssertEqual(status, 0)
        XCTAssertEqual(seen, 2, "a prefix of all 0xFF bytes has no upper bound and still scans")
    }

    func testSealedNamespacesAreNotPlaintextOnDisk() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)/core.sqlite")
        defer { try? FileManager.default.removeItem(at: url.deletingLastPathComponent()) }
        let secret = "vault-key-PLAINTEXT-MARKER", open = "outbox-PLAINTEXT-MARKER"
        do {
            let (store, t) = try makeStore(url: url)
            withExtendedLifetime(store) {
                XCTAssertEqual(t.begin(t.user), 0)
                XCTAssertEqual(put(t, "core.keys", "1", secret), 0)
                XCTAssertEqual(put(t, "core.meta", "kit", secret), 0)
                XCTAssertEqual(put(t, "outbox", "1", open), 0)
                XCTAssertEqual(t.commit(t.user), 0)
                XCTAssertEqual(get(t, "core.keys", "1"), secret, "read back through the store")
            }
        }
        var bytes = Data()
        for suffix in ["", "-wal", "-shm"] { bytes += (try? Data(contentsOf: URL(fileURLWithPath: url.path + suffix))) ?? Data() }
        XCTAssertNil(bytes.range(of: Data(secret.utf8)), "the vault key is not in the file or its journal")
        XCTAssertNotNil(bytes.range(of: Data(open.utf8)), "the namespaces that need no secrecy are stored as they are")
        // a different seal key cannot read it back
        let (other, t2) = try makeStore(url: url, sealer: MemorySealer())
        withExtendedLifetime(other) {
            var out = crescent_buffer(data: nil, size: 0)
            XCTAssertNotEqual(t2.get(t2.user, "core.keys", Array("1".utf8), 1, &out), 0, "another key fails to open it")
        }
    }

    func testDataSurvivesReopeningAndACrashBeforeCommitLosesOnlyTheOpenTransaction() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)/core.sqlite")
        defer { try? FileManager.default.removeItem(at: url.deletingLastPathComponent()) }
        let sealer = MemorySealer()
        do {
            let (store, t) = try makeStore(url: url, sealer: sealer)
            withExtendedLifetime(store) {
                XCTAssertEqual(t.begin(t.user), 0)
                XCTAssertEqual(put(t, "outbox", "committed", "yes"), 0)
                XCTAssertEqual(t.commit(t.user), 0)
                XCTAssertEqual(t.begin(t.user), 0)
                XCTAssertEqual(put(t, "outbox", "unfinished", "no"), 0)
                // the process "dies" here: the store goes away with the transaction open
            }
        }
        let (again, t) = try makeStore(url: url, sealer: sealer)
        withExtendedLifetime(again) {
            XCTAssertEqual(get(t, "outbox", "committed"), "yes")
            XCTAssertNil(get(t, "outbox", "unfinished"))
        }
    }

    func testSourcesListMatchesThePackage() throws {
        let sources = try String(contentsOf: TestSupport.repoRoot.appendingPathComponent("native/core/sync/sources.txt"), encoding: .utf8)
            .split(separator: "\n").map(String.init).filter { !$0.hasPrefix("#") && !$0.isEmpty }
        let manifest = try String(contentsOf: TestSupport.repoRoot.appendingPathComponent("ios/Packages/CrescentCore/Package.swift"), encoding: .utf8)
        XCTAssertEqual(sources.count, 21, "sources.txt changed: update Package.swift")
        for source in sources { XCTAssertTrue(manifest.contains("\"native/core/sync/\(source)\""), "Package.swift does not compile \(source)") }
        let listed = manifest.split(separator: "\n").filter { $0.trimmingCharacters(in: .whitespaces).hasPrefix("\"native/core/sync/") && $0.hasSuffix(".cc\",") }.count
        XCTAssertEqual(listed, sources.count, "Package.swift compiles files that sources.txt does not list")
    }

    func testSnapshotSourcesListMatchesThePackage() throws {
        let sources = try String(contentsOf: TestSupport.repoRoot.appendingPathComponent("native/core/snapshot/sources.txt"), encoding: .utf8)
            .split(separator: "\n").map(String.init).filter { !$0.hasPrefix("#") && !$0.isEmpty }
        let manifest = try String(contentsOf: TestSupport.repoRoot.appendingPathComponent("ios/Packages/CrescentCore/Package.swift"), encoding: .utf8)
        XCTAssertEqual(sources, ["snapshot.cc", "webp.cc", "crescent_snapshot.cc"], "snapshot sources.txt changed: update Package.swift")
        for source in sources { XCTAssertTrue(manifest.contains("\"native/core/snapshot/\(source)\""), "Package.swift does not compile \(source)") }
        let listed = manifest.split(separator: "\n").filter { $0.trimmingCharacters(in: .whitespaces).hasPrefix("\"native/core/snapshot/") && $0.hasSuffix(".cc\",") }.count
        XCTAssertEqual(listed, sources.count, "Package.swift compiles files that snapshot sources.txt does not list")
    }

    // MARK: Ownership and sealing (review findings)

    func testADatabaseHasOneOwnerAtATimeAndItCanBeReopenedAfterClose() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)/core.sqlite")
        defer { try? FileManager.default.removeItem(at: url.deletingLastPathComponent()) }
        let first = try SQLiteStore(url: url, sealer: MemorySealer())
        XCTAssertThrowsError(try SQLiteStore(url: url, sealer: MemorySealer()), "a second open of the same file is refused") {
            XCTAssertEqual($0 as? StoreError, .locked)
        }
        first.close()
        XCTAssertNoThrow(try SQLiteStore(url: url, sealer: MemorySealer()))
    }

    func testAFileStoreSealsTheVaultKeysUnlessTheCallerAsksForNothingSealed() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        XCTAssertTrue(try SQLiteStore(url: dir.appendingPathComponent("a.sqlite"), sealer: MemorySealer()).sealsSensitiveNamespaces)
        XCTAssertFalse(try SQLiteStore(unsealedFile: dir.appendingPathComponent("b.sqlite")).sealsSensitiveNamespaces, "only the explicit initializer leaves them in the clear")
        XCTAssertFalse(try SQLiteStore(inMemory: nil).sealsSensitiveNamespaces)
    }

    func testOnlyTheStoresFilesAreExcludedFromBackupNotTheirDirectory() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let url = dir.appendingPathComponent("core.sqlite")
        _ = try SQLiteStore(url: url, sealer: MemorySealer())
        XCTAssertEqual(try url.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
        XCTAssertNotEqual(try dir.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true, "the directory may hold other things")
    }

    func testOneStoreBelongsToOneCoreAndAnUnreadableStoreFailsWithoutCrashing() async throws {
        let crypto = CryptoProvider()
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-store-\(UUID().uuidString)/core.sqlite")
        defer { try? FileManager.default.removeItem(at: url.deletingLastPathComponent()) }
        let sealer = MemorySealer()
        let store = try SQLiteStore(url: url, sealer: sealer)
        let core = try await SyncCore.open(crypto: crypto, store: store)
        do {
            _ = try await SyncCore.open(crypto: crypto, store: store)
            XCTFail("two cores on one store")
        } catch { XCTAssertEqual(error as? StoreError, .inUse) }
        let key = crypto.generateSoftwareKey()
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let created = try await core.createVault()
        XCTAssertTrue(created.isOK, created.text)
        await core.close()
        // The seal key is lost (a new phone restored the file without the Keychain item): opening reports a storage error, once, and does not crash.
        let wrong = try SQLiteStore(url: url, sealer: MemorySealer())
        do {
            _ = try await SyncCore.open(crypto: CryptoProvider(), store: wrong)
            XCTFail("a store that cannot be unsealed must not open")
        } catch { XCTAssertEqual((error as? CoreError), .status(4, "STORAGE"), "\(error)") }
        // and the right key still opens it afterwards
        wrong.close()
        let again = try SQLiteStore(url: url, sealer: sealer)
        let reopened = try await SyncCore.open(crypto: CryptoProvider(), store: again)
        let status = try await reopened.status()
        XCTAssertEqual(status["vault"], created["vault"])
    }

    func testTextWithAnEmbeddedNULIsRefusedNotCutShort() async throws {
        XCTAssertThrowsError(try SyncCore.canonicalJSON("{\"a\":1}\u{0}garbage")) { XCTAssertEqual($0 as? CoreError, .status(1, "INVALID_ARGUMENT")) }
        XCTAssertEqual(try SyncCore.canonicalJSON("{\"s\":\"a\\u0000b\"}"), "{\"s\":\"a\\u0000b\"}", "an escaped NUL inside a string is ordinary JSON")
        let core = try await SyncCore.open(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        do { _ = try await core.applyJournal(entries: "{\"entries\":[]}\u{0}x"); XCTFail("accepted") } catch { XCTAssertEqual(error as? CoreError, .status(1, "INVALID_ARGUMENT")) }
        do { _ = try await core.setDeviceKey(handle: 1, publicKey: Data(count: 33)); XCTFail("accepted") } catch { XCTAssertEqual(error as? CoreError, .status(1, "INVALID_ARGUMENT")) }
        do { _ = try await core.outboxNext(max: Int.max); XCTFail("accepted") } catch { XCTAssertEqual(error as? CoreError, .status(1, "INVALID_ARGUMENT")) }
        XCTAssertThrowsError(try SyncCore.negotiate(clientMin: Int.max, clientMax: 2, hubMin: 2, hubMax: 2))
    }
}
