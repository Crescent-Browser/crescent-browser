import CrescentCore
import Foundation

// The wire side of the synced tree: reading the core's view (JSON). The value types themselves are in Model/SyncCheckpoint.swift, which the
// Share extension also compiles (the tab model's file carries the checkpoint), so they cannot depend on the core.

extension SyncedEntity {
    /// What a node of the core's view says (a `tab` is read as a pin: only a reference for what its address and title were).
    init?(node: JSON) {
        guard let id = node["id"]?.string, let parent = node["parent"]?.string, let type = node["type"]?.string else { return nil }
        let meta = node["meta"], content = node["content"]
        switch type {
        case "profile", "space", "folder":
            self.init(id: id, kind: type == "profile" ? .profile : type == "space" ? .space : .folder, parent: parent,
                      name: meta?["name"]?.string, icon: meta?["icon"]?.string, theme: meta?["theme"]?.string)
        case "pin", "tab":
            self.init(id: id, kind: .pin, parent: parent, icon: content?["icon"]?.string, url: content?["url"]?.string, title: content?["title"]?.string,
                      snooze: content?["snooze"]?.int, capture: node["capture"].flatMap(SnapshotReference.init(json:)).map(SyncedCapture.init))
        default: return nil
        }
    }
}

extension SyncedCapture {
    init(_ reference: SnapshotReference) {
        self.init(hash: reference.hash, bytes: reference.bytes, key: reference.key, capturedAt: reference.capturedAt, mode: reference.mode)
    }

    var reference: SnapshotReference { SnapshotReference(hash: hash, bytes: bytes, key: key, capturedAt: capturedAt, mode: mode) }
}

extension SyncedTree {
    // MARK: From the core's view

    /// What the core's view (confirmed state plus this phone's pending commands) holds in the part of the tree the phone shows. A node is
    /// included only if it is reachable through nodes the phone shows and sits where SPEC 6.2 allows (a pin inside a split, or anything
    /// in the Trash or an Archive, is left out). Siblings are in `(pos, id)` byte order.
    /// - `bound`: the synced ids this phone already has a local node for (its id map). A pristine legacy Home (below) is skipped only when the phone has no binding to it yet; one it is bound to goes on being tracked,
    ///   so that a later desktop deletion of it reaches the phone as a deletion and the phone never restores it from the Trash.
    init(view: JSON, bound: Set<String> = []) {
        let nodes = view["state"]?["nodes"]?.array ?? []
        var byID: [String: JSON] = [:]
        for node in nodes { if let id = node["id"]?.string { byID[id] = node } }
        func sorted(_ ids: [String]) -> [String] {
            ids.sorted { a, b in
                let pa = byID[a]?["pos"]?.string ?? "", pb = byID[b]?["pos"]?.string ?? ""
                if pa != pb { return Array(pa.utf8).lexicographicallyPrecedes(Array(pb.utf8)) }
                return Array(a.utf8).lexicographicallyPrecedes(Array(b.utf8))
            }
        }
        var childrenOf: [String: [String]] = [:]
        for (id, node) in byID { if let parent = node["parent"]?.string { childrenOf[parent, default: []].append(id) } }
        var tree = SyncedTree()
        func visit(_ parent: String, allowed: (SyncedEntity.Kind) -> Bool) {
            for id in sorted(childrenOf[parent] ?? []) {
                guard let node = byID[id], node["type"]?.string != "tab", let e = SyncedEntity(node: node), allowed(e.kind) else { continue }
                // A "home-<profile>" nobody has claimed (named Home, no icon or theme, nothing in it, under it in Today or in its Archive) is the Home an older desktop build made up for a Profile with no Space: not a Space,
                // so it is neither bound to the phone's own Space nor made one here (the desktop applier's rule: IsPristineHome).
                if e.kind == .space, !bound.contains(id), id == "home-\(parent)", e.name == "Home", (e.icon ?? "").isEmpty, (e.theme ?? "").isEmpty,
                   (childrenOf[id] ?? []).isEmpty, (childrenOf["today:\(id)"] ?? []).isEmpty, (childrenOf["archive:\(id)"] ?? []).isEmpty { continue }
                tree.add(e)
                switch e.kind {
                case .profile:
                    visit(id) { $0 == .space }
                    visit("fav:\(id)") { $0 == .pin }
                case .space, .folder:
                    visit(id) { $0 == .folder || $0 == .pin }
                case .pin: break
                }
            }
        }
        visit("root") { $0 == .profile }
        self = tree
    }
}

/// Every node the core holds, shown on the phone or not: what it is and where it lives. The phone's tree (`SyncedTree`) is only the part
/// it shows; this is how it tells "the desktop deleted it" from "the desktop put it somewhere the phone does not show" (a split, Today), and a
/// page it is pinning again (a `tab` in Today, a node in the Trash) from one that is new.
struct HubIndex: Sendable {
    struct Entry: Sendable { var type: String; var parent: String; var node: JSON }
    var entries: [String: Entry] = [:]

    init() {}

    init(view: JSON) {
        for node in view["state"]?["nodes"]?.array ?? [] {
            guard let id = node["id"]?.string, let parent = node["parent"]?.string, let type = node["type"]?.string else { continue }
            entries[id] = Entry(type: type, parent: parent, node: node)
        }
    }

    /// "Delete all snapshots" (SPEC 6.9): the `settings` record `snapshots.deleteBefore`, milliseconds since the Unix epoch. A snapshot taken before it is
    /// gone on every device; one taken after it, by a device that had not heard of it yet, stays. Anything else in that record is no cutoff.
    static func snapshotCutoff(view: JSON) -> Int64? {
        guard let value = view["state"]?["collections"]?["settings"]?["snapshots.deleteBefore"]?["value"]?.int, value > 0, value < 4_102_444_800_000 else { return nil }
        return value
    }

    /// Where a node sits in the Hub, for deciding what to do about one the phone's tree does not show.
    enum Place: Equatable, Sendable { case missing, trashed, archived, today, inSplit, shown }

    func place(of id: String) -> Place {
        guard entries[id] != nil else { return .missing }
        var trashed = false, archived = false, today = false, split = false
        var current = id
        for _ in 0..<64 {
            guard let entry = entries[current] else { break }
            let parent = entry.parent
            if parent == "trash" { trashed = true }
            else if entries[parent]?.type == "split" { split = true }
            // `today:S`, `archive:S` and `fav:P` are places inside a Space or Profile: that one may itself be in the Trash
            if let colon = parent.firstIndex(of: ":"), ["today", "archive", "fav"].contains(String(parent[..<colon])) {
                let kind = String(parent[..<colon])
                if kind == "archive" { archived = true } else if kind == "today" { today = true }
                current = String(parent[parent.index(after: colon)...])
            } else {
                current = parent
            }
        }
        if trashed { return .trashed }
        if archived { return .archived }
        if split { return .inSplit }
        if today { return .today }
        return .shown
    }

    /// The raw `meta` or `content` of a node: what the phone rewrites only in the keys it changed, so what it cannot show survives.
    func group(of id: String, key: String) -> [String: JSON] {
        if case .object(let object)? = entries[id]?.node[key] { return object }
        return [:]
    }
}

