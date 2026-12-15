import CryptoKit
import Foundation

/// The part of the synced tree this phone shows and edits: Profiles, Spaces, folders and pins, with Favorites (pins under `fav:<profile>`).
/// Today tabs, splits and the Archive are not in it: the desktop does not publish them, and the phone's Today tabs are its own.
///
/// Ids are opaque strings on the wire (`^[A-Za-z0-9_-]{1,128}$`) and `UUID`s in the tab model; `SyncIDMap` connects them.
struct SyncedEntity: Codable, Equatable, Sendable {
    enum Kind: String, Codable, Sendable { case profile, space, folder, pin }
    var id: String
    var kind: Kind
    /// `root` (a Profile), a node id, or `fav:<profile id>`.
    var parent: String
    var name: String?        // profile, space, folder
    var icon: String?
    var theme: String?
    var url: String?         // pin
    var title: String?       // pin
    /// A pin's snooze: when it wakes, in milliseconds since the Unix epoch (SPEC 6.1, `content.snooze`). Absent: awake.
    var snooze: Int64? = nil
    /// A pin's snapshot (SPEC 6.9, `capture`): the saved copy of its page, whose sealed file is on the Hub. Read-only here: the Hub's is the pin's.
    var capture: SyncedCapture? = nil

    /// The Profile id a `fav:<id>` parent names.
    var favoriteProfile: String? { parent.hasPrefix("fav:") ? String(parent.dropFirst(4)) : nil }

    /// The title as the phone compares it (none and empty are the same).
    var titleText: String {
        get { title ?? "" }
        set { title = newValue.isEmpty ? nil : newValue }
    }

    struct Merged {
        /// What the tab model is made to show.
        var applied: SyncedEntity
        /// What the phone and the Hub now agree on.
        var agreed: SyncedEntity
        /// Whether the person changed a field here that the Hub's view does not show.
        var held: Bool
    }

    /// A three-way merge, field by field, of what the person changed here (`mine`) against what was last agreed (`base`) and what the Hub's view
    /// shows now (`theirs`). A field the person did not change takes the Hub's value. A field the person changed that the view shows takes it too.
    /// A field the person changed that the view does not show (a refused or dropped command) keeps the person's value, and its agreed value stays
    /// the old one, so the difference is still there to send. Place (the parent and order) is the Hub's.
    static func merge(base: SyncedEntity, mine: SyncedEntity, theirs: SyncedEntity) -> Merged {
        guard base.kind == mine.kind, base.kind == theirs.kind else { return Merged(applied: theirs, agreed: theirs, held: false) }
        var applied = theirs, agreed = theirs, held = false
        func field<T: Equatable>(_ path: WritableKeyPath<SyncedEntity, T>) {
            let b = base[keyPath: path], m = mine[keyPath: path], t = theirs[keyPath: path]
            if m != b && m != t { applied[keyPath: path] = m; agreed[keyPath: path] = b; held = true }
        }
        switch base.kind {
        case .profile, .folder: field(\.name)
        case .space: field(\.name); field(\.icon); field(\.theme)
        case .pin: field(\.url); field(\.titleText); field(\.snooze)
        }
        return Merged(applied: applied, agreed: agreed, held: held)
    }

    /// Whether `other` says the same about everything this phone shows and edits, and sits in the same place (not: in the same place among
    /// its siblings, and not: a pin's icon, which the phone cannot show).
    func sameShown(as other: SyncedEntity) -> Bool {
        guard kind == other.kind, parent == other.parent else { return false }
        switch kind {
        case .profile, .folder: return name == other.name
        case .space: return name == other.name && icon == other.icon && theme == other.theme
        case .pin: return url == other.url && (title ?? "") == (other.title ?? "") && snooze == other.snooze && capture == other.capture
        }
    }

    init(id: String, kind: Kind, parent: String, name: String? = nil, icon: String? = nil, theme: String? = nil, url: String? = nil, title: String? = nil,
         snooze: Int64? = nil, capture: SyncedCapture? = nil) {
        self.id = id; self.kind = kind; self.parent = parent; self.name = name; self.icon = icon; self.theme = theme; self.url = url; self.title = title
        self.snooze = snooze; self.capture = capture
    }
}

/// A pin's `capture` group as the wire has it (SPEC 6.9; `SnapshotReference` in CrescentCore, which this file cannot depend on).
struct SyncedCapture: Codable, Equatable, Hashable, Sendable {
    var hash: String
    var bytes: Int
    var key: String
    var capturedAt: Int64
    var mode: String
}

/// A tree of `SyncedEntity`, with the order of siblings.
struct SyncedTree: Codable, Equatable, Sendable {
    var entities: [String: SyncedEntity] = [:]
    /// Children of each parent, in display order.
    var order: [String: [String]] = [:]

    func children(of parent: String) -> [SyncedEntity] { (order[parent] ?? []).compactMap { entities[$0] } }

    var isEmpty: Bool { entities.isEmpty }

    init() {}

    mutating func add(_ entity: SyncedEntity) {
        entities[entity.id] = entity
        order[entity.parent, default: []].append(entity.id)
    }

    mutating func remove(_ id: String) {
        guard let entity = entities.removeValue(forKey: id) else { return }
        order[entity.parent]?.removeAll { $0 == id }
    }

    /// The tree without `containers` (Profiles and Spaces kept only for the pages open in them) and everything inside them.
    func removing(containers: Set<String>) -> SyncedTree {
        guard !containers.isEmpty else { return self }
        func gone(_ id: String) -> Bool {
            var current: String? = id
            for _ in 0..<64 {
                guard let at = current, let entity = entities[at] else { return false }
                if containers.contains(at) { return true }
                current = entity.favoriteProfile ?? entity.parent
            }
            return false
        }
        var result = SyncedTree()
        for (parent, ids) in order {
            for id in ids where !gone(id) { if let entity = entities[id] { result.entities[id] = entity; result.order[parent, default: []].append(id) } }
        }
        return result
    }

    /// `URL(string:)` rewrites some addresses (a `|`, a space, a non-ASCII host): where the wire already has the address in another spelling that
    /// reads as the same URL, the wire's own text is kept, so the phone never "changes" an address by only parsing it.
    mutating func restoreWireText(from references: [SyncedTree]) {
        for (id, entity) in entities where entity.kind == .pin {
            for reference in references {
                guard let wire = reference.entities[id]?.url, wire != entity.url, URL(string: wire)?.absoluteString == entity.url else { continue }
                entities[id]?.url = wire
                break
            }
        }
    }
}

/// Connects the wire's string ids to the tab model's UUIDs, and keeps the connection (a UUID the phone made, or one made from an id the
/// desktop chose, always maps back to the string the Hub knows). It is a bijection: two wire ids never share a UUID, whatever their spelling
/// (`UUID(uuidString:)` ignores case, and a derived UUID can equal one a desktop wrote out).
struct SyncIDMap: Codable, Equatable, Sendable {
    private(set) var toLocal: [String: UUID] = [:]
    private(set) var toSync: [UUID: String] = [:]

    /// The UUID for a synced id: the id itself when it is a UUID, else one made from it (the same on every device while nothing collides).
    mutating func local(for sync: String, vault: String = "") -> UUID {
        if let known = toLocal[sync] { return known }
        var uuid = UUID(uuidString: sync) ?? Self.derive(sync, vault: vault)
        var salt = 0
        while let owner = toSync[uuid], owner != sync {
            salt += 1
            uuid = Self.derive("\(sync)#\(salt)", vault: vault)
        }
        toLocal[sync] = uuid
        toSync[uuid] = sync
        return uuid
    }

    /// The synced id for a local UUID: the one it came with, else its own text (a node the phone made), unless a different node owns that text.
    mutating func sync(for local: UUID) -> String {
        if let known = toSync[local] { return known }
        var text = local.uuidString
        var salt = 0
        while toLocal[text] != nil {
            salt += 1
            text = "\(local.uuidString)-\(salt)"
        }
        toSync[local] = text
        toLocal[text] = local
        return text
    }

    func knownSync(for local: UUID) -> String? { toSync[local] }

    /// Makes `local` the tab model's name for the wire id `sync`, dropping whatever either was tied to.
    mutating func bind(local: UUID, sync: String) {
        if let oldSync = toSync[local] { toLocal[oldSync] = nil }
        if let oldLocal = toLocal[sync] { toSync[oldLocal] = nil }
        toSync[local] = sync
        toLocal[sync] = local
    }

    private static func derive(_ id: String, vault: String) -> UUID {
        var hash = Array(SHA256.hash(data: Data("crescent/ios/id\u{0}\(vault)\u{0}\(id)".utf8)).prefix(16))
        hash[6] = (hash[6] & 0x0F) | 0x50   // version 5 style
        hash[8] = (hash[8] & 0x3F) | 0x80
        return UUID(uuid: (hash[0], hash[1], hash[2], hash[3], hash[4], hash[5], hash[6], hash[7], hash[8], hash[9], hash[10], hash[11], hash[12], hash[13], hash[14], hash[15]))
    }
}

/// What the phone and its Hub last agreed on, saved **inside the tab model's own file** so the two are always one generation: a crash can never
/// leave a tab model that has the desktop's pin next to an agreement that has not heard of it (which would read as "the phone deleted it").
///
/// `baseline` is exactly the part of the core's view the tab model also holds, as the core had it when the two were last made equal. It never
/// contains a change the core has not accepted, so a refused or interrupted send stays a difference to send, never an agreed state.
struct SyncCheckpoint: Codable, Equatable, Sendable {
    /// A Space icon or theme the phone shows differently from the Hub: one the desktop uses that this app does not know, or none at all (the phone
    /// shows a fallback). `wire` is what the Hub has (`nil` for none), `local` what the phone shows instead, so the phone's fallback is never written
    /// back over the desktop's choice as if the person had picked it.
    struct ShadowValue: Codable, Equatable, Sendable { var wire: String?; var local: String }

    /// Names the core database this describes. Another database (the phone disconnected and paired again) starts the agreement over.
    var session: String?
    var vault: String?
    var map = SyncIDMap()
    var baseline = SyncedTree()
    /// Pins that came from the Share sheet and are not yet commands in the core: each is sent as its own command with its own id (SPEC 6.6a).
    var shareIDs: Set<String> = []
    var shadowThemes: [String: ShadowValue] = [:]
    var shadowIcons: [String: ShadowValue] = [:]
    /// Profiles and Spaces the Hub removed that the phone keeps because pages are open or archived in them. They are not on the Hub any more and
    /// are not sent or revived; they go when nothing of the person's is left in them.
    var orphans: Set<String> = []
    /// The agreement as it was the last time the core's outbox was empty, that is, when the view was the Hub's own state and not the Hub's state with
    /// this phone's pending commands on top. `baseline` includes what those commands do; if the core database is lost before the Hub has them
    /// (disconnect, pair again with the same desktop), the agreement goes back to this one, so they are differences to send again, not pins the Hub
    /// "deleted", renames it "reverted" or things it "added".
    var confirmed = SyncedTree()

    var isEmpty: Bool { session == nil && vault == nil && baseline.isEmpty && shareIDs.isEmpty && shadowThemes.isEmpty && shadowIcons.isEmpty && orphans.isEmpty && confirmed.isEmpty && map == SyncIDMap() }
}

extension SyncCheckpoint {
    /// Reads a checkpoint written by any earlier build of this branch: a field that is not there is its default, never a reason to throw the whole
    /// model file away.
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        session = try c.decodeIfPresent(String.self, forKey: .session)
        vault = try c.decodeIfPresent(String.self, forKey: .vault)
        map = try c.decodeIfPresent(SyncIDMap.self, forKey: .map) ?? SyncIDMap()
        baseline = try c.decodeIfPresent(SyncedTree.self, forKey: .baseline) ?? SyncedTree()
        shareIDs = try c.decodeIfPresent(Set<String>.self, forKey: .shareIDs) ?? []
        shadowThemes = try c.decodeIfPresent([String: ShadowValue].self, forKey: .shadowThemes) ?? [:]
        shadowIcons = try c.decodeIfPresent([String: ShadowValue].self, forKey: .shadowIcons) ?? [:]
        orphans = try c.decodeIfPresent(Set<String>.self, forKey: .orphans) ?? []
        confirmed = try c.decodeIfPresent(SyncedTree.self, forKey: .confirmed) ?? SyncedTree()
    }
}
