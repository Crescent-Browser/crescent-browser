import CCrescentCore
import Foundation

public enum CoreError: Error, Equatable {
    /// A `crescent_status` other than OK: misuse, a crypto or storage failure (the core committed nothing).
    case status(Int, String)
    /// The core answered something that is not JSON.
    case badAnswer
    /// A refusal the PROTOCOL decided (`{"ok":false,"error":CODE}`), when a caller wants it as an error.
    case refused(String, JSON)

    static func name(_ status: Int32) -> String {
        switch status {
        case 1: return "INVALID_ARGUMENT"
        case 2: return "UNIMPLEMENTED"
        case 3: return "CRYPTO"
        case 4: return "STORAGE"
        case 5: return "OUT_OF_MEMORY"
        case 6: return "NOT_READY"
        case 7: return "INTERNAL"
        default: return "STATUS_\(status)"
        }
    }
}

/// Runs one call of the C interface and parses its JSON answer.
private func run(_ body: (UnsafeMutablePointer<crescent_buffer>) -> crescent_status) throws -> JSON {
    var buffer = crescent_buffer(data: nil, size: 0)
    let status = body(&buffer)
    var data = Data()
    if let pointer = buffer.data { data = Data(bytes: pointer, count: buffer.size) }
    crescent_buffer_free(&buffer)
    guard status == CRESCENT_OK else { throw CoreError.status(Int(status.rawValue), CoreError.name(Int32(status.rawValue))) }
    if data.isEmpty { return .null }
    guard let json = try? JSON(parsing: data) else { throw CoreError.badAnswer }
    return json
}

/// The C interface reads text up to the first NUL, so a text with one inside would be silently cut short (a valid JSON prefix followed by
/// garbage would pass). Refuse it at every boundary; an escaped `\u0000` inside a JSON string is ordinary text and stays valid.
private func checked(_ text: String) throws -> String {
    if text.utf8.contains(0) { throw CoreError.status(1, "INVALID_ARGUMENT") }
    return text
}

private func withBytes<T>(_ data: Data, _ body: (UnsafePointer<UInt8>) -> T) -> T {
    data.withUnsafeBytes { body($0.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!) }
}

/// One device's sync core (SPEC v2): its key, vault chain and keys, replica and outbox, pairing and Recovery Kit.
/// An actor, because the core allows no overlapping calls; its crypto and storage callbacks run on the actor's
/// executor, never on the main thread.
public actor SyncCore {
    /// Owns the core and the tables it points into; frees them in the right order when the actor goes away.
    private final class Handles: @unchecked Sendable {
        var core: OpaquePointer?
        let crypto: CryptoProvider
        let store: SQLiteStore
        let cryptoTable: UnsafeMutablePointer<crescent_crypto>
        let storeTable: UnsafeMutablePointer<crescent_store>

        private var claimed = false

        /// Every stored property is set before anything can throw, so a throw runs `deinit`, which owns all cleanup (freeing the tables
        /// here too would free them twice).
        init(crypto: CryptoProvider, store: SQLiteStore) throws {
            self.crypto = crypto
            self.store = store
            cryptoTable = .allocate(capacity: 1)
            cryptoTable.initialize(to: crypto.makeTable())
            storeTable = .allocate(capacity: 1)
            storeTable.initialize(to: store.makeTable())
            guard store.claim() else { throw StoreError.inUse }
            claimed = true
            var handle: OpaquePointer?
            let status = crescent_core_open(cryptoTable, storeTable, &handle)
            guard status == CRESCENT_OK, let handle else {
                throw CoreError.status(Int(status.rawValue), CoreError.name(Int32(status.rawValue)))
            }
            core = handle
        }

        func close() {
            if let core { crescent_core_close(core); self.core = nil }
            if claimed { store.release(); claimed = false }
        }

        deinit {
            close()
            cryptoTable.deallocate()
            storeTable.deallocate()
        }
    }

    private let handles: Handles

    /// Opens the core on a store. Reopening an existing vault loads and verifies its state (Keychain, SQLite, the membership chain), so
    /// it runs off the caller's thread. One core per store, one store per database file.
    public static func open(crypto: CryptoProvider, store: SQLiteStore) async throws -> SyncCore {
        let handles = try await Task.detached(priority: .userInitiated) { try Handles(crypto: crypto, store: store) }.value
        return SyncCore(handles: handles)
    }

    private init(handles: Handles) { self.handles = handles }

    /// Closes the core and its store (the database and its file lock).
    public func close() {
        handles.close()
        handles.store.close()
    }

    private func call(_ body: (OpaquePointer, UnsafeMutablePointer<crescent_buffer>) -> crescent_status) throws -> JSON {
        guard let core = handles.core else { throw CoreError.status(1, "CLOSED") }
        return try run { body(core, $0) }
    }

    private func callText(_ text: String, _ body: (OpaquePointer, UnsafePointer<CChar>, UnsafeMutablePointer<crescent_buffer>) -> crescent_status) throws -> JSON {
        let text = try checked(text)
        return try call { core, out in text.withCString { body(core, $0, out) } }
    }

    // MARK: The app's own small values, next to the core's data

    public func appValue(_ key: String) throws -> Data? { try handles.store.appValue(for: key) }
    public func setAppValue(_ value: Data?, for key: String) throws { try handles.store.setAppValue(value, for: key) }
    /// Several values written together or not at all.
    public func setAppValues(_ values: [String: Data?]) throws { try handles.store.setAppValues(values) }

    // MARK: Identity and state

    /// Tells the core which key handle is this device's key. -> `{"ok":true,"device":…,"publicKey":…}`.
    public func setDeviceKey(handle: UInt64, publicKey: Data) throws -> JSON {
        guard publicKey.count == 65 else { throw CoreError.status(1, "INVALID_ARGUMENT") }
        return try call { core, out in withBytes(publicKey) { crescent_core_set_device_key(core, handle, $0, out) } }
    }

    public func status() throws -> JSON { try call { crescent_core_status($0, $1) } }
    public func viewJSON() throws -> JSON { try call { crescent_core_view_json($0, $1) } }
    public func node(_ id: String) throws -> JSON { try callText(id) { crescent_core_node($0, $1, $2) } }
    public func children(of parent: String) throws -> JSON { try callText(parent) { crescent_core_children($0, $1, $2) } }
    public func stateHash(view: Bool) throws -> JSON { try call { crescent_core_state_hash($0, view ? 1 : 0, $1) } }

    // MARK: Commands and the outbox

    /// A local command (SPEC 7.1): `{"id"?,"actor":{"type":…},"cause"?,"ops":[…]}`.
    public func command(_ command: JSON) throws -> JSON { try callText(command.text) { crescent_core_command($0, $1, $2) } }

    public func outboxNext(max: Int) throws -> JSON {
        guard let count = Int32(exactly: max), count >= 0 else { throw CoreError.status(1, "INVALID_ARGUMENT") }
        return try call { crescent_core_outbox_next($0, count, $1) }
    }

    /// What the Hub answered for one envelope (the body text as received).
    public func outboxResult(commandID: String, receipt: String) throws -> JSON {
        let (commandID, receipt) = (try checked(commandID), try checked(receipt))
        return try call { core, out in commandID.withCString { id in receipt.withCString { crescent_core_outbox_result(core, id, $0, out) } } }
    }

    /// Pulled entries: `{"entries":[…]}` as received from the Hub.
    public func applyJournal(entries: String) throws -> JSON { try callText(entries) { crescent_core_apply_journal($0, $1, $2) } }

    /// The Hub's bootstrap answer (the body text, with `"ok":true` added by the caller if the Hub's body lacks it).
    public func bootstrap(_ body: String) throws -> JSON { try callText(body) { crescent_core_bootstrap($0, $1, $2) } }

    public func snapshot() throws -> JSON { try call { crescent_core_snapshot($0, $1) } }
    public func exportBackup() throws -> JSON { try call { crescent_core_export_backup($0, $1) } }
    public func reindexCommands(parent: String) throws -> JSON { try callText(parent) { crescent_core_reindex_commands($0, $1, $2) } }

    // MARK: Pairing and the Recovery Kit (the phone's side)

    /// From a scanned or typed code to the request to send to the Hub.
    public func pairingMakeRequest(code: String, deviceName: String, platform: String) throws -> JSON {
        let (code, deviceName, platform) = (try checked(code), try checked(deviceName), try checked(platform))
        return try call { core, out in code.withCString { c in deviceName.withCString { n in platform.withCString { p in crescent_pairing_make_request(core, c, n, p, out) } } } }
    }

    /// The Hub's answer to the request or to a status poll.
    public func pairingAccept(response: String) throws -> JSON { try callText(response) { crescent_pairing_accept($0, $1, $2) } }

    /// The first enrolment in a vault on Crescent Cloud. `HubClient.joinHosted` checks the service's signed bootstrap before this is called.
    func acceptHostedMembership(_ enrollment: JSON) throws -> JSON {
        try callText(enrollment.text) { crescent_core_accept_hosted_membership($0, $1, $2) }
    }

    /// The signed receipts of the library's moves, checked against the Hub key this device pinned (`crescent_core_accept_hosting_move`); an empty
    /// `membership` is the chain this device knows. The new pin, the chain and where the Hub is are written in one transaction, or nothing is.
    /// `HubClient.follow` is the way in.
    func acceptHostingMove(receipts: [JSON], membership: [JSON]) throws -> JSON {
        let (receipts, membership) = (try checked(JSON.array(receipts).text), try checked(JSON.array(membership).text))
        return try call { core, out in receipts.withCString { r in membership.withCString { m in crescent_core_accept_hosting_move(core, r, m, out) } } }
    }

    public func restoreWithKit(kit: String, backup: String) throws -> JSON {
        let (kit, backup) = (try checked(kit), try checked(backup))
        return try call { core, out in kit.withCString { k in backup.withCString { b in crescent_core_restore_with_kit(core, k, b, out) } } }
    }

    // MARK: The desktop's side (tests, the dev tools; the phone never calls these)

    public func createVault() throws -> JSON { try call { crescent_core_create_vault($0, $1) } }
    public func revokeDevice(_ device: String) throws -> JSON { try callText(device) { crescent_core_revoke_device($0, $1, $2) } }
    public func createRecoveryKit() throws -> JSON { try call { crescent_core_create_recovery_kit($0, $1) } }
    public func confirmKitSaved() throws -> JSON { try call { crescent_core_confirm_kit_saved($0, $1) } }
    public func pendingMembership() throws -> JSON { try call { crescent_core_pending_membership($0, $1) } }
    public func pairingBegin(options: JSON) throws -> JSON { try callText(options.text) { crescent_pairing_begin($0, $1, $2) } }
    public func pairingRequest(_ request: String, now: Int64) throws -> JSON {
        try callText(request) { core, text, out in crescent_pairing_request(core, text, now, out) }
    }
    public func pairingDecide(id: String, approve: Bool, now: Int64) throws -> JSON {
        try callText(id) { core, text, out in crescent_pairing_decide(core, text, approve ? 1 : 0, now, out) }
    }
    public func pairingPublish(id: String) throws -> JSON { try callText(id) { crescent_pairing_publish($0, $1, $2) } }
    public func pairingStatus(id: String) throws -> JSON { try callText(id) { crescent_pairing_status($0, $1, $2) } }

    // MARK: Pure functions

    /// Canonical JSON (SPEC 2.1) of `json`. A text that is not valid JSON for the protocol (a float, a duplicate key, a key that is not
    /// allowed, …) throws `CoreError.refused` with the core's code (it answers `BAD_JSON`; the header's comment says `BAD_REQUEST`).
    public static func canonicalJSON(_ json: String) throws -> String {
        let json = try checked(json)
        let answer = try run { out in json.withCString { crescent_canonical_json($0, out) } }
        guard answer.isOK, let canonical = answer["canonical"]?.string else { throw CoreError.refused(answer.errorCode ?? "BAD_JSON", answer) }
        return canonical
    }

    /// Position key between two neighbours (SPEC 5). `before`/`after` are whole positions or nil at an end.
    public static func posBetween(before: String?, after: String?, suffix: String) throws -> JSON {
        _ = (try checked(before ?? ""), try checked(after ?? ""), try checked(suffix))
        return try run { out in
            suffix.withCString { s in
                (before ?? "").withCString { b in
                    (after ?? "").withCString { a in
                        crescent_pos_between(before == nil ? nil : b, after == nil ? nil : a, s, out)
                    }
                }
            }
        }
    }

    /// Runs one reducer vector scenario on the given crypto.
    public static func reduceScenario(crypto: CryptoProvider, scenario: JSON) throws -> JSON {
        var table = crypto.makeTable()
        return try withExtendedLifetime(crypto) {
            let text = try checked(scenario.text)
            return try run { out in text.withCString { crescent_reduce_scenario(&table, $0, out) } }
        }
    }

    public static func negotiate(clientMin: Int, clientMax: Int, hubMin: Int, hubMax: Int) throws -> (version: Int, details: JSON) {
        guard let a = Int32(exactly: clientMin), let b = Int32(exactly: clientMax), let c = Int32(exactly: hubMin), let d = Int32(exactly: hubMax) else {
            throw CoreError.status(1, "INVALID_ARGUMENT")
        }
        var version: Int32 = 0
        let details = try run { out in crescent_protocol_negotiate(a, b, c, d, &version, out) }
        return (Int(version), details)
    }

    public static var abiVersion: Int { Int(crescent_sync_abi_version()) }
}

/// A Hub (the journal of SPEC 8) for tests and the conformance vectors. The desktop runs the real one.
public actor SyncHub {
    private final class Handles: @unchecked Sendable {
        var hub: OpaquePointer?
        let crypto: CryptoProvider
        let store: SQLiteStore
        let cryptoTable: UnsafeMutablePointer<crescent_crypto>
        let storeTable: UnsafeMutablePointer<crescent_store>

        private var claimed = false

        init(crypto: CryptoProvider, store: SQLiteStore) throws {
            self.crypto = crypto
            self.store = store
            cryptoTable = .allocate(capacity: 1)
            cryptoTable.initialize(to: crypto.makeTable())
            storeTable = .allocate(capacity: 1)
            storeTable.initialize(to: store.makeTable())
            guard store.claim() else { throw StoreError.inUse }
            claimed = true
            var handle: OpaquePointer?
            let status = crescent_hub_open(cryptoTable, storeTable, &handle)
            guard status == CRESCENT_OK, let handle else {
                throw CoreError.status(Int(status.rawValue), CoreError.name(Int32(status.rawValue)))
            }
            hub = handle
        }

        deinit {
            if let hub { crescent_hub_close(hub) }
            if claimed { store.release() }
            cryptoTable.deallocate()
            storeTable.deallocate()
        }
    }

    private let handles: Handles

    public init(crypto: CryptoProvider, store: SQLiteStore) throws {
        handles = try Handles(crypto: crypto, store: store)
    }

    /// One of "createVault", "appendMember", "append", "pull", "ack", "putSnapshot", "compact", "bootstrap", "seed".
    public func call(_ name: String, args: JSON, now: Int64) throws -> JSON {
        guard let hub = handles.hub else { throw CoreError.status(1, "CLOSED") }
        let (name, text) = (try checked(name), try checked(args.text))
        return try run { out in name.withCString { n in text.withCString { crescent_hub_call(hub, n, $0, now, out) } } }
    }
}
