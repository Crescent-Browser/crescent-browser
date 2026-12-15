import CCrescentCore
import CryptoKit
import Foundation
import Security
import SQLite3

/// Seals the values of the store's sensitive namespaces (`core.keys`, `core.meta`: the vault keys and the
/// Recovery Kit code until it is confirmed saved) before they reach the database file. The seal key lives
/// outside the file, in the Keychain, so a copy of the file alone reveals nothing.
public protocol StoreSealer: Sendable {
    func seal(_ plaintext: Data, context: Data) throws -> Data
    func open(_ sealed: Data, context: Data) throws -> Data
}

/// A random 32-byte AES-GCM key kept in the Keychain, `AfterFirstUnlockThisDeviceOnly` (so a background
/// refresh can use it, and it never leaves this device, which is also why a restored backup of the database
/// alone is useless).
public final class KeychainSealer: StoreSealer, @unchecked Sendable {
    private let service: String
    private let account: String
    private let lock = NSLock()
    private var cached: SymmetricKey?

    public init(service: String = "com.crescentbrowser.ios.core-seal", account: String = "store-seal-key") {
        self.service = service
        self.account = account
    }

    private func key() throws -> SymmetricKey {
        lock.lock(); defer { lock.unlock() }
        if let cached { return cached }
        let query: [CFString: Any] = [kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account,
                                      kSecAttrSynchronizable: false, kSecReturnData: true, kSecMatchLimit: kSecMatchLimitOne]
        var result: CFTypeRef?
        var status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecSuccess, let data = result as? Data, data.count == 32 {
            let key = SymmetricKey(data: data)
            cached = key
            return key
        }
        guard status == errSecItemNotFound else { throw StoreError.keychain(status) }
        let fresh = SymmetricKey(size: .bits256)
        let data = fresh.withUnsafeBytes { Data($0) }
        let add: [CFString: Any] = [kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: account,
                                    kSecAttrSynchronizable: false, kSecValueData: data,
                                    kSecAttrAccessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly]
        status = SecItemAdd(add as CFDictionary, nil)
        if status == errSecDuplicateItem {  // another process won the race: use its key
            status = SecItemCopyMatching(query as CFDictionary, &result)
            if status == errSecSuccess, let existing = result as? Data, existing.count == 32 {
                let key = SymmetricKey(data: existing)
                cached = key
                return key
            }
        }
        guard status == errSecSuccess else { throw StoreError.keychain(status) }
        cached = fresh
        return fresh
    }

    public func seal(_ plaintext: Data, context: Data) throws -> Data {
        guard let combined = try AES.GCM.seal(plaintext, using: key(), authenticating: context).combined else { throw StoreError.sealFailed }
        return combined
    }

    public func open(_ sealed: Data, context: Data) throws -> Data {
        try AES.GCM.open(AES.GCM.SealedBox(combined: sealed), using: key(), authenticating: context)
    }
}

/// A sealer with a key in memory: tests, and places without a Keychain.
public struct MemorySealer: StoreSealer {
    private let key: SymmetricKey
    public init(key: SymmetricKey = SymmetricKey(size: .bits256)) { self.key = key }
    public func seal(_ plaintext: Data, context: Data) throws -> Data {
        guard let combined = try AES.GCM.seal(plaintext, using: key, authenticating: context).combined else { throw StoreError.sealFailed }
        return combined
    }
    public func open(_ sealed: Data, context: Data) throws -> Data {
        try AES.GCM.open(AES.GCM.SealedBox(combined: sealed), using: key, authenticating: context)
    }
}

public enum StoreError: Error, Equatable {
    case sqlite(Int32, String)
    case keychain(OSStatus)
    case sealFailed
    /// Another store object (in this process or another) already has this database open: there is exactly one live device core per database.
    case locked
    /// This store already belongs to a core.
    case inUse
}

/// The `crescent_store` table of the sync core on SQLite: a transactional key-value store with namespaces
/// ("spaces"). One table, `kv(space, key, value)`, keys compared as bytes (the order the core's scans expect).
/// The core wraps each change in `begin`/`commit`; a write outside a transaction is refused, as in the
/// reference store. Durable: WAL with `synchronous = FULL`, so a command and its outbox entry are on disk
/// when `commit` returns.
public final class SQLiteStore: @unchecked Sendable {
    private var db: OpaquePointer?
    private var lockFD: Int32 = -1
    private var inTransaction = false
    private var owned = false
    private let ownerLock = NSLock()
    private let sealer: (any StoreSealer)?
    private let sealedSpaces: Set<String>
    public let url: URL?

    /// Whether the vault keys and the Recovery Kit code are sealed before they reach the file.
    public var sealsSensitiveNamespaces: Bool { !sealedSpaces.isEmpty }

    /// A database file. **The vault keys and the Recovery Kit code (`core.keys`, `core.meta`) are sealed by default**, with a key kept in
    /// the Keychain (`KeychainSealer`). The rest of the core's state (`core.state`, `core.pending`: the synced tree and queued commands,
    /// including page addresses and titles) is stored as is, protected by iOS file protection and kept out of backups, like the app's own
    /// snapshot of the same data. One process-wide owner per file: a second open throws `StoreError.locked`.
    public convenience init(url: URL, sealer: any StoreSealer = KeychainSealer(), sealedSpaces: Set<String> = ["core.keys", "core.meta"]) throws {
        try self.init(url: url, sealer: sealer, sealedSpaces: sealedSpaces, allowUnsealed: false)
    }

    /// A private in-memory database (tests, a test Hub).
    public convenience init(inMemory sealer: (any StoreSealer)? = nil, sealedSpaces: Set<String> = ["core.keys", "core.meta"]) throws {
        try self.init(url: nil, sealer: sealer, sealedSpaces: sealedSpaces, allowUnsealed: true)
    }

    /// A database file with NOTHING sealed. For tests and the test Hub only: a device must use `init(url:)`.
    public convenience init(unsealedFile url: URL) throws {
        try self.init(url: url, sealer: nil, sealedSpaces: [], allowUnsealed: true)
    }

    private init(url: URL?, sealer: (any StoreSealer)?, sealedSpaces: Set<String>, allowUnsealed: Bool) throws {
        precondition(allowUnsealed || sealer != nil, "a file-backed device store must seal its keys")
        self.url = url
        self.sealer = sealer
        self.sealedSpaces = sealer == nil ? [] : sealedSpaces
        var handle: OpaquePointer?
        if let url {
            let directory = url.deletingLastPathComponent()
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            lockFD = Darwin.open(url.path + ".lock", O_CREAT | O_RDWR, 0o600)
            guard lockFD >= 0, flock(lockFD, LOCK_EX | LOCK_NB) == 0 else {
                if lockFD >= 0 { Darwin.close(lockFD); lockFD = -1 }
                throw StoreError.locked
            }
        }
        let path = url?.path ?? ":memory:"
        let code = sqlite3_open_v2(path, &handle, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nil)
        guard code == SQLITE_OK, let handle else {
            let message = handle.map { String(cString: sqlite3_errmsg($0)) } ?? "open"
            if let handle { sqlite3_close(handle) }
            releaseLock()
            throw StoreError.sqlite(code, message)
        }
        db = handle
        do {
            try exec("PRAGMA journal_mode=WAL")
            try exec("PRAGMA synchronous=FULL")
            try exec("CREATE TABLE IF NOT EXISTS kv (space TEXT NOT NULL, key BLOB NOT NULL, value BLOB NOT NULL, PRIMARY KEY (space, key)) WITHOUT ROWID")
        } catch {
            close()
            throw error
        }
        if let url { Self.protectFiles(of: url) }
    }

    /// The database, its journal and its lock are not backed up (their sealing key is this device's), and are readable once the phone has been
    /// unlocked after boot, so a background refresh can sync. Only these files: never their directory.
    private static func protectFiles(of url: URL) {
        for suffix in ["", "-wal", "-shm", ".lock"] {
            var file = URL(fileURLWithPath: url.path + suffix)
            guard FileManager.default.fileExists(atPath: file.path) else { continue }
            var excluded = URLResourceValues(); excluded.isExcludedFromBackup = true
            try? file.setResourceValues(excluded)
            try? FileManager.default.setAttributes([.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication], ofItemAtPath: file.path)
        }
    }

    /// Closes the database and gives up the file lock. Further calls fail.
    public func close() {
        if let db { sqlite3_close_v2(db) }
        db = nil
        releaseLock()
    }

    private func releaseLock() {
        if lockFD >= 0 { flock(lockFD, LOCK_UN); Darwin.close(lockFD); lockFD = -1 }
    }

    /// A core takes the store; a store belongs to one core (the transaction state here is per store).
    func claim() -> Bool {
        ownerLock.lock(); defer { ownerLock.unlock() }
        if owned { return false }
        owned = true
        return true
    }

    func release() {
        ownerLock.lock(); defer { ownerLock.unlock() }
        owned = false
    }

    deinit { close() }

    private func exec(_ sql: String) throws {
        var message: UnsafeMutablePointer<CChar>?
        let code = sqlite3_exec(db, sql, nil, nil, &message)
        if code != SQLITE_OK {
            let text = message.map { String(cString: $0) } ?? "error"
            sqlite3_free(message)
            throw StoreError.sqlite(code, text)
        }
    }

    // MARK: Operations (0 = success, as the C table wants)

    func begin() -> Int32 {
        if inTransaction { return 1 }
        guard (try? exec("BEGIN IMMEDIATE")) != nil else { return 1 }
        inTransaction = true
        return 0
    }

    func commit() -> Int32 {
        guard inTransaction else { return 1 }
        if (try? exec("COMMIT")) != nil { inTransaction = false; return 0 }
        _ = rollback()
        return 1
    }

    func rollback() -> Int32 {
        if inTransaction { try? exec("ROLLBACK"); inTransaction = false }
        return 0
    }

    private func context(_ space: String, _ key: Data) -> Data { Data(space.utf8) + [0] + key }

    func put(space: String, key: Data, value: Data) -> Int32 {
        guard inTransaction else { return 1 }
        var stored = value
        if sealedSpaces.contains(space) {
            guard let sealer, let sealed = try? sealer.seal(value, context: context(space, key)) else { return 1 }
            stored = sealed
        }
        var statement: OpaquePointer?
        guard sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO kv (space, key, value) VALUES (?1, ?2, ?3)", -1, &statement, nil) == SQLITE_OK else { return 1 }
        defer { sqlite3_finalize(statement) }
        bind(statement, 1, text: space); bind(statement, 2, blob: key); bind(statement, 3, blob: stored)
        return sqlite3_step(statement) == SQLITE_DONE ? 0 : 1
    }

    /// `nil` when absent; an error is `.failure`.
    func get(space: String, key: Data) -> Result<Data?, StoreError> {
        var statement: OpaquePointer?
        guard sqlite3_prepare_v2(db, "SELECT value FROM kv WHERE space = ?1 AND key = ?2", -1, &statement, nil) == SQLITE_OK else {
            return .failure(.sqlite(sqlite3_errcode(db), String(cString: sqlite3_errmsg(db))))
        }
        defer { sqlite3_finalize(statement) }
        bind(statement, 1, text: space); bind(statement, 2, blob: key)
        switch sqlite3_step(statement) {
        case SQLITE_ROW:
            let stored = column(statement, 0)
            return open(space: space, key: key, stored: stored).map(Optional.some)
        case SQLITE_DONE: return .success(nil)
        default: return .failure(.sqlite(sqlite3_errcode(db), String(cString: sqlite3_errmsg(db))))
        }
    }

    func delete(space: String, key: Data) -> Int32 {
        guard inTransaction else { return 1 }
        var statement: OpaquePointer?
        guard sqlite3_prepare_v2(db, "DELETE FROM kv WHERE space = ?1 AND key = ?2", -1, &statement, nil) == SQLITE_OK else { return 1 }
        defer { sqlite3_finalize(statement) }
        bind(statement, 1, text: space); bind(statement, 2, blob: key)
        return sqlite3_step(statement) == SQLITE_DONE ? 0 : 1
    }

    /// Visits keys with `prefix` in ascending byte order. `visit` returns `true` to stop.
    func scan(space: String, prefix: Data, visit: (Data, Data) -> Bool) -> Int32 {
        var sql = "SELECT key, value FROM kv WHERE space = ?1 AND key >= ?2"
        let upper = Self.upperBound(of: prefix)
        if upper != nil { sql += " AND key < ?3" }
        sql += " ORDER BY key"
        var statement: OpaquePointer?
        guard sqlite3_prepare_v2(db, sql, -1, &statement, nil) == SQLITE_OK else { return 1 }
        defer { sqlite3_finalize(statement) }
        bind(statement, 1, text: space); bind(statement, 2, blob: prefix)
        if let upper { bind(statement, 3, blob: upper) }
        while true {
            let step = sqlite3_step(statement)
            if step == SQLITE_DONE { return 0 }
            guard step == SQLITE_ROW else { return 1 }
            let key = column(statement, 0)
            guard case .success(let value) = open(space: space, key: key, stored: column(statement, 1)) else { return 1 }
            if visit(key, value) { return 1 }
        }
    }

    private func open(space: String, key: Data, stored: Data) -> Result<Data, StoreError> {
        guard sealedSpaces.contains(space), let sealer else { return .success(stored) }
        do { return .success(try sealer.open(stored, context: context(space, key))) } catch { return .failure(.sealFailed) }
    }

    /// The smallest byte string greater than every string that starts with `prefix`, or `nil` if there is none.
    static func upperBound(of prefix: Data) -> Data? {
        var bytes = Array(prefix)
        while let last = bytes.last {
            if last < 0xFF { bytes[bytes.count - 1] = last + 1; return Data(bytes) }
            bytes.removeLast()
        }
        return nil
    }

    // MARK: Values of the app itself (not the core's)

    /// A small value the app keeps next to the core's data, in the namespace `app`: the pinned Hub key, the routes. Written in its own
    /// transaction; call it only between core calls (`SyncCore` does, on its own executor).
    func setAppValue(_ value: Data?, for key: String) throws {
        guard begin() == 0 else { throw StoreError.sqlite(SQLITE_MISUSE, "a transaction is open") }
        let status = value.map { put(space: "app", key: Data(key.utf8), value: $0) } ?? delete(space: "app", key: Data(key.utf8))
        guard status == 0, commit() == 0 else { _ = rollback(); throw StoreError.sqlite(SQLITE_ERROR, "app value") }
    }

    /// Several app values in ONE transaction: a pairing that is half written is worse than none.
    func setAppValues(_ values: [String: Data?]) throws {
        guard begin() == 0 else { throw StoreError.sqlite(SQLITE_MISUSE, "a transaction is open") }
        for (key, value) in values {
            let status = value.map { put(space: "app", key: Data(key.utf8), value: $0) } ?? delete(space: "app", key: Data(key.utf8))
            guard status == 0 else { _ = rollback(); throw StoreError.sqlite(SQLITE_ERROR, "app value \(key)") }
        }
        guard commit() == 0 else { _ = rollback(); throw StoreError.sqlite(SQLITE_ERROR, "app values") }
    }

    func appValue(for key: String) throws -> Data? {
        switch get(space: "app", key: Data(key.utf8)) {
        case .success(let value): return value
        case .failure(let error): throw error
        }
    }

    // MARK: Binding helpers

    private func bind(_ statement: OpaquePointer?, _ index: Int32, text: String) {
        sqlite3_bind_text(statement, index, text, -1, unsafeBitCast(-1, to: sqlite3_destructor_type.self))
    }

    private func bind(_ statement: OpaquePointer?, _ index: Int32, blob: Data) {
        _ = blob.withUnsafeBytes { raw in
            sqlite3_bind_blob(statement, index, raw.baseAddress ?? UnsafeRawPointer(bitPattern: 1), Int32(raw.count),
                              unsafeBitCast(-1, to: sqlite3_destructor_type.self))
        }
    }

    private func column(_ statement: OpaquePointer?, _ index: Int32) -> Data {
        let count = Int(sqlite3_column_bytes(statement, index))
        guard count > 0, let pointer = sqlite3_column_blob(statement, index) else { return Data() }
        return Data(bytes: pointer, count: count)
    }

    // MARK: The C table

    /// The table to hand to `crescent_core_open` / `crescent_hub_open`. It stores `self` unretained: keep this store alive
    /// as long as the core. Calls must not overlap (the core serializes its own use).
    func makeTable() -> crescent_store {
        var t = crescent_store()
        t.struct_size = MemoryLayout<crescent_store>.size
        t.user = Unmanaged.passUnretained(self).toOpaque()
        t.begin = { user in SQLiteStore.from(user).begin() }
        t.commit = { user in SQLiteStore.from(user).commit() }
        t.rollback = { user in SQLiteStore.from(user).rollback() }
        t.put = { user, space, key, keyLen, value, valueLen in
            guard let space else { return 1 }
            return SQLiteStore.from(user).put(space: String(cString: space), key: Data(bytes: key ?? UnsafePointer(bitPattern: 1)!, count: keyLen),
                                              value: Data(bytes: value ?? UnsafePointer(bitPattern: 1)!, count: valueLen))
        }
        t.get = { user, space, key, keyLen, out in
            guard let space, let out else { return 1 }
            out.pointee = crescent_buffer(data: nil, size: 0)
            switch SQLiteStore.from(user).get(space: String(cString: space), key: Data(bytes: key ?? UnsafePointer(bitPattern: 1)!, count: keyLen)) {
            case .failure: return 1
            case .success(nil): return 0
            case .success(let value?):
                guard let memory = malloc(value.count + 1)?.assumingMemoryBound(to: UInt8.self) else { return 1 }
                value.withUnsafeBytes { if value.count > 0 { memory.update(from: $0.bindMemory(to: UInt8.self).baseAddress!, count: value.count) } }
                memory[value.count] = 0  // the core may use the buffer as a C string
                out.pointee = crescent_buffer(data: memory, size: value.count)
                return 0
            }
        }
        t.del = { user, space, key, keyLen in
            guard let space else { return 1 }
            return SQLiteStore.from(user).delete(space: String(cString: space), key: Data(bytes: key ?? UnsafePointer(bitPattern: 1)!, count: keyLen))
        }
        t.scan = { user, space, prefix, prefixLen, fn, ctx in
            guard let space, let fn else { return 1 }
            return SQLiteStore.from(user).scan(space: String(cString: space), prefix: Data(bytes: prefix ?? UnsafePointer(bitPattern: 1)!, count: prefixLen)) { key, value in
                key.withUnsafeBytes { k in
                    value.withUnsafeBytes { v in
                        fn(ctx, k.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!, key.count,
                           v.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!, value.count) != 0
                    }
                }
            }
        }
        return t
    }

    private static func from(_ user: UnsafeMutableRawPointer?) -> SQLiteStore {
        Unmanaged<SQLiteStore>.fromOpaque(user!).takeUnretainedValue()
    }
}
