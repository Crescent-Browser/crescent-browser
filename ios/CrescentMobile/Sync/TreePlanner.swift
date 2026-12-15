import CrescentCore
import Foundation

/// Plans the commands that bring the Hub's tree up to what this phone has.
///
/// Three trees meet: `local` (what the tab model has now), `baseline` (what the phone and the Hub last agreed on), and `remote` (the core's
/// view: the Hub's state plus this phone's own pending commands). A node that is in `local` and in neither other tree is created; one whose
/// name, address or title differs from its reference is rewritten; one whose parent or place among its siblings changed is moved; one that
/// was in `baseline` and is no longer in `local` is moved to the Trash (the Hub keeps it, SPEC 6.2). Nothing the phone did not change is
/// touched, so a change the desktop made meanwhile is never overwritten by an old copy.
enum TreePlanner {
    struct Plan: Equatable {
        var commands: [JSON] = []
        /// Parents whose siblings have no room for another position key: the caller reindexes them (SPEC 5) and plans again.
        var exhausted: [String] = []
        /// Something the phone has cannot be placed yet because what should hold it is not in the Hub's view (the desktop trashed the folder):
        /// the caller applies the Hub's tree, which moves it up to what is left, and plans again.
        var held = false
        var isEmpty: Bool { commands.isEmpty }
    }

    /// The most operations, and the most serialized bytes of them, in one command (SPEC: 256 ops, 128 KiB; this leaves room for the envelope).
    /// (Variables only so a test can make a command too big and see it refused.)
    nonisolated(unsafe) static var maxOps = 200
    nonisolated(unsafe) static var maxBytes = 96_000

    /// - Parameters:
    ///   - positions: the `pos` of every node in the core's view (id to key).
    ///   - shareCreated: ids of pins that came from the Share sheet: each is its own command with that id (SPEC 6.6a), so a replay after a crash is
    ///     recognised as the same command.
    ///   - unpinned: ids this phone no longer has as pins but still has as Today tabs (it unpinned them), with the `today:<space>` container they
    ///     went to: they are moved there (a pin that is unpinned keeps its identity, SPEC 6.2), not trashed.
    ///   - hub: every node the core holds, shown or not. A node new to the phone that the Hub already has (a `tab` in Today, something in the Trash) is
    ///     moved into place, not created again (a second create of an id is ignored); one the Hub keeps where the phone shows nothing (inside a
    ///     split) is left alone.
    ///   - retained: ids of pages the tab model holds that `local` does not show (the panes of a split): they are not deleted.
    ///   - origins: who caused the change to a node, if not the person (a script, an import): its ops go in a command with that actor.
    ///   - refused: nodes whose change was sent and accepted by the core but is not in its view (a full Hub state drops what it cannot hold), each
    ///     as it was when it was sent: while the node is still exactly that, it is not sent again (which would only repeat, and repeat).
    ///   - refusedDeletes: ids whose removal was sent and not taken, likewise.
    ///   - suffix: 4 to 8 characters of `[0-9a-z]` that break ties between devices that pick the same key.
    static func plan(local: SyncedTree, baseline: SyncedTree, remote: SyncedTree, positions: [String: String], shareCreated: Set<String> = [],
                     unpinned: [String: String] = [:], hub: HubIndex = HubIndex(), retained: Set<String> = [], origins: [String: ChangeOrigin] = [:],
                     refused: [String: SyncedEntity] = [:], refusedDeletes: Set<String> = [], suffix: () -> String = randomSuffix) -> Plan {
        var plan = Plan()
        var moves: [String: (parent: String, pos: String)] = [:]
        var created: [String: (parent: String, pos: String)] = [:]

        func available(_ parent: String) -> Bool {
            if parent == "root" { return true }
            let owner = parent.hasPrefix("fav:") ? String(parent.dropFirst(4)) : parent
            return remote.entities[owner] != nil || created[owner] != nil
        }
        /// A sibling the Hub shows under this very parent, with its key: the only kind that can bound a new key.
        func anchorable(_ id: String, under parent: String) -> Bool { remote.entities[id]?.parent == parent && positions[id] != nil }

        // Placement. What the PERSON changed is the difference between the tab model and the baseline, never between the tab model and the Hub
        // (the Hub may have moved on): a node keeps its key unless the person put it somewhere new or reordered the list, and then the nodes that
        // stay in the old order (the longest increasing run) keep theirs and the others get keys between their neighbours, spread over the gap.
        for parent in orderedParents(local) {
            let children = local.order[parent] ?? []
            guard available(parent) else { if !children.isEmpty { plan.held = true }; continue }
            let baselineOrder = baseline.order[parent] ?? []
            let rank = Dictionary(uniqueKeysWithValues: baselineOrder.enumerated().map { ($0.element, $0.offset) })
            var inPlace: [String] = [], ranks: [Int] = []
            var untouched = Set<String>()
            for id in children {
                if let was = baseline.entities[id] {
                    if was.parent == parent, let r = rank[id] { inPlace.append(id); ranks.append(r) }      // here before, and not taken elsewhere by the person
                } else if anchorable(id, under: parent) {
                    untouched.insert(id)      // the Hub has it here and the phone never agreed on it: leave it where it is
                }
            }
            let reordered = ranks != ranks.sorted()
            let stable = reordered ? Set(longestIncreasing(ranks).map { inPlace[$0] }) : Set(inPlace)
            // when the Hub already shows these siblings in this very order (a pass that was cut off had made the moves, or the desktop did), none needs a key
            let here = Set(children)
            let remoteSequence = (remote.order[parent] ?? []).filter { here.contains($0) }
            let inRemote = Set(remote.order[parent] ?? [])
            let alreadyInOrder = remoteSequence == children.filter { inRemote.contains($0) }

            enum Need { case anchor, skip, place(revive: Bool) }
            func classify(_ id: String) -> Need {
                if let tried = refused[id], local.entities[id] == tried { return anchorable(id, under: parent) ? .anchor : .skip }
                if alreadyInOrder, anchorable(id, under: parent) { return .anchor }
                if stable.contains(id) { return anchorable(id, under: parent) ? .anchor : .skip }      // one the desktop moved away is not ours to place
                if untouched.contains(id) { return .anchor }
                if baseline.entities[id] == nil && remote.entities[id] == nil {
                    switch hub.place(of: id) {
                    case .missing: return .place(revive: false)
                    case .today, .trashed, .archived: return .place(revive: true)
                    case .inSplit, .shown: return .skip       // the Hub keeps it where the phone shows nothing: leave it
                    }
                }
                return remote.entities[id] != nil ? .place(revive: false) : .skip       // gone from the Hub (the desktop removed it): nothing to move
            }

            var previous: String?
            var pending: [(id: String, revive: Bool)] = []
            func flush(before upper: String?) {
                guard !pending.isEmpty else { return }
                defer { pending.removeAll() }
                var after = upper
                if let low = previous, let high = upper {
                    let order = compare(low, high)
                    if order == .orderedDescending { after = nil }      // the desktop reordered anchors the phone has not applied yet: place after the lower one
                    if order == .orderedSame { if !plan.exhausted.contains(parent) { plan.exhausted.append(parent) }; return }     // no room: reindex first
                }
                guard let keys = allocate(count: pending.count, before: previous, after: after, suffix: suffix) else {
                    if !plan.exhausted.contains(parent) { plan.exhausted.append(parent) }
                    return
                }
                for (item, key) in zip(pending, keys) {
                    if item.revive || baseline.entities[item.id] != nil || remote.entities[item.id] != nil { moves[item.id] = (parent, key) } else { created[item.id] = (parent, key) }
                }
            }
            for id in children {
                switch classify(id) {
                case .anchor:
                    flush(before: positions[id])
                    previous = positions[id]
                case .skip: continue
                case .place(let revive): pending.append((id, revive))
                }
            }
            flush(before: nil)
        }
        // (A parent with no room is reported in `exhausted`; what could not be placed there is left out, and the rest is still planned: one full
        // gap must not stop everything else from being sent and applied.)

        let ordered = orderedParents(local).flatMap { local.order[$0] ?? [] }
        /// The group as the Hub has it (so what the phone cannot show survives a rewrite); from the phone's own view of it when the Hub's raw node is not at hand.
        func current(_ id: String, _ key: String) -> [String: JSON] {
            if hub.entries[id] != nil { return hub.group(of: id, key: key) }
            guard let entity = remote.entities[id] ?? baseline.entities[id] else { return [:] }
            if case .object(let object) = key == "meta" ? metaJSON(entity) : contentJSON(entity) { return object }
            return [:]
        }
        var ops: [(op: JSON, subject: String)] = []
        var shareOps: [(id: String, op: JSON)] = []

        // Creates: parents before children, so each parent exists when its child is made.
        for id in creationOrder(local, among: Set(created.keys)) {
            guard let e = local.entities[id], let placed = created[id] else { continue }
            let op = createOp(e, parent: placed.parent, pos: placed.pos)
            if shareCreated.contains(id) { shareOps.append((id, op)) } else { ops.append((op, id)) }
        }
        // Content that changed, against the node's reference (what the phone last agreed, else what the Hub has). Only the fields the phone
        // changed are written, into the group as the Hub has it, so what the phone cannot show (a pin's icon, a theme it does not know) survives.
        for id in ordered where created[id] == nil {
            guard let e = local.entities[id], hub.entries[id] != nil || remote.entities[id] != nil,
                  let reference = baseline.entities[id] ?? remote.entities[id] ?? hub.entries[id].flatMap({ SyncedEntity(node: $0.node) }), reference.kind == e.kind else { continue }
            if let there = remote.entities[id], there.kind == e.kind, sameContent(e, there) { continue }       // the Hub (or our own pending command) already says this
            if let tried = refused[id], tried == e { continue }
            switch e.kind {
            case .profile, .folder:
                if e.name != reference.name { ops.append((setMeta(id, current(id, "meta"), ["name": .string(e.name ?? "Untitled")]), id)) }
            case .space:
                var changes: [String: JSON] = [:]
                if e.name != reference.name { changes["name"] = .string(e.name ?? "Untitled") }
                if e.icon != reference.icon, let icon = e.icon { changes["icon"] = .string(icon) }
                if e.theme != reference.theme, let theme = e.theme { changes["theme"] = .string(theme) }
                if !changes.isEmpty { ops.append((setMeta(id, current(id, "meta"), changes), id)) }
            case .pin:
                var changes: [String: JSON] = [:]
                if e.url != reference.url { changes["url"] = .string(e.url ?? "") }
                if (e.title ?? "") != (reference.title ?? "") { changes["title"] = .string(e.title ?? "") }
                if e.snooze != reference.snooze { changes["snooze"] = e.snooze.map { .int($0) } ?? .null }     // null: the pin woke
                if !changes.isEmpty { ops.append((setContent(id, current(id, "content"), changes), id)) }
            }
        }
        // Moves, in an order the reducer accepts: a node leaves what it is inside before something is put inside it.
        for id in orderedMoves(ordered.filter { moves[$0] != nil }, moves: moves, created: created, remote: remote, hub: hub) {
            guard let move = moves[id] else { continue }
            ops.append((["op": "node.move", "id": .string(id), "parent": .string(move.parent), "pos": .string(move.pos)], id))
        }
        // Removals: the top-most node of what the phone deleted (its subtree goes with it).
        for id in baseline.entities.keys.sorted() {
            guard let e = baseline.entities[id], local.entities[id] == nil, remote.entities[id] != nil, !refusedDeletes.contains(id) else { continue }
            if let today = unpinned[id], e.kind == .pin,
               let key = (try? SyncCore.posBetween(before: nil, after: nil, suffix: suffix()))?["pos"]?.string {
                // A pin that becomes a tab loses its snooze (SPEC 6.1): its content goes without it, then it moves.
                if remote.entities[id]?.snooze != nil {
                    ops.append((setContent(id, current(id, "content"), ["snooze": .null]), id))
                }
                ops.append((["op": "node.move", "id": .string(id), "parent": .string(today), "pos": .string(key)], id))
                continue
            }
            if retained.contains(id) { continue }          // still on the phone, in a split: not deleted
            let owner = e.favoriteProfile ?? e.parent      // a Favorite is held by its Profile
            if let parent = baseline.entities[owner], local.entities[parent.id] == nil, remote.entities[parent.id] != nil, !retained.contains(parent.id) { continue }
            // A page the phone still has as a pane of a split may sit under what is being deleted on the Hub (the desktop filed it in this folder; the phone's split kept it): the
            // Hub's trash takes a node's whole subtree, so each such page is moved out to what holds the deleted node first, and goes on being a pane here.
            var rescued: [String] = []
            for page in retained.sorted() {
                var above = remote.entities[page]?.parent, steps = 0
                while let current = above, steps < 64 { if current == id { rescued.append(page); break }; above = remote.entities[current]?.parent; steps += 1 }
            }
            if !rescued.isEmpty {
                let destination = remote.entities[id]?.parent ?? e.parent
                var keys: [String] = []
                for _ in rescued { if let key = (try? SyncCore.posBetween(before: nil, after: nil, suffix: suffix()))?["pos"]?.string { keys.append(key) } }
                guard keys.count == rescued.count else { plan.held = true; continue }          // (no place can be made for them: the folder stays this pass)
                for (page, key) in zip(rescued, keys) {
                    ops.append((["op": "node.move", "id": .string(page), "parent": .string(destination), "pos": .string(key)], page))
                }
            }
            ops.append((["op": "node.trash", "id": .string(id)], id))
        }

        plan.commands = commands(from: ops, origins: origins)
        for (id, op) in shareOps {
            plan.commands.append(["id": .string(id), "actor": ["type": "user", "name": "share-extension"], "cause": .string(id), "ops": [op]])
        }
        return plan
    }

    // MARK: Commands

    /// Consecutive ops with the same actor, cut at `maxOps` operations and `maxBytes` serialized bytes.
    private static func commands(from ops: [(op: JSON, subject: String)], origins: [String: ChangeOrigin]) -> [JSON] {
        var out: [JSON] = []
        var current: [JSON] = []
        var bytes = 0
        var actor = actorJSON(.user)
        func flush() {
            guard !current.isEmpty else { return }
            out.append(["actor": actor, "cause": .string(newCause()), "ops": .array(current)])
            current = []; bytes = 0
        }
        for (op, subject) in ops {
            let next = actorJSON(origins[subject] ?? .user)
            let size = op.text.utf8.count + 1
            if !current.isEmpty, next != actor || current.count >= maxOps || bytes + size > maxBytes { flush() }
            actor = next
            current.append(op)
            bytes += size
        }
        flush()
        return out
    }

    /// The actor SPEC 6.3 records for who caused a change: the person by default, an import or a script when that is what it was.
    static func actorJSON(_ origin: ChangeOrigin) -> JSON {
        switch origin {
        case .importer: return ["type": "import"]
        case .script: return ["type": "script", "name": "extension"]
        case .user, .sync, .share: return ["type": "user"]
        }
    }

    private static func compare(_ a: String, _ b: String) -> ComparisonResult {
        if a == b { return .orderedSame }
        return Array(a.utf8).lexicographicallyPrecedes(Array(b.utf8)) ? .orderedAscending : .orderedDescending
    }

    /// `count` keys in increasing order between `before` and `after`, spread by halving so that a long run needs short keys (appending one at a
    /// time would run out of room after about a hundred). `nil` when there is no room.
    private static func allocate(count: Int, before: String?, after: String?, suffix: () -> String) -> [String]? {
        guard count > 0 else { return [] }
        guard let middle = (try? SyncCore.posBetween(before: before, after: after, suffix: suffix()))?["pos"]?.string else { return nil }
        let left = (count - 1) / 2
        guard let low = allocate(count: left, before: before, after: middle, suffix: suffix),
              let high = allocate(count: count - 1 - left, before: middle, after: after, suffix: suffix) else { return nil }
        return low + [middle] + high
    }

    /// Whether `a` and `b` say the same about everything the phone can show.
    private static func sameContent(_ a: SyncedEntity, _ b: SyncedEntity) -> Bool {
        switch a.kind {
        case .profile, .folder: return a.name == b.name
        case .space: return a.name == b.name && a.icon == b.icon && a.theme == b.theme
        case .pin: return a.url == b.url && (a.title ?? "") == (b.title ?? "") && a.snooze == b.snooze
        }
    }

    private static func setMeta(_ id: String, _ current: [String: JSON], _ changes: [String: JSON]) -> JSON {
        var meta = current
        for (key, value) in changes { meta[key] = value }
        if meta["name"] == nil { meta["name"] = "Untitled" }
        return ["op": "node.setMeta", "id": .string(id), "meta": .object(meta)]
    }

    private static func setContent(_ id: String, _ current: [String: JSON], _ changes: [String: JSON]) -> JSON {
        var content = current
        // null in `changes` removes the key (JSON is nil-literal: `content[key] = nil` would write a JSON null, which the core refuses)
        for (key, value) in changes { if value == .null { content.removeValue(forKey: key) } else { content[key] = value } }
        if content["title"] == nil { content["title"] = "" }
        return ["op": "node.setContent", "id": .string(id), "content": .object(content)]
    }

    /// Orders moves so that none runs while its target is still inside the node: the reducer refuses such a move as a cycle, and the intended
    /// nesting would be lost.
    private static func orderedMoves(_ ids: [String], moves: [String: (parent: String, pos: String)], created: [String: (parent: String, pos: String)],
                                     remote: SyncedTree, hub: HubIndex) -> [String] {
        var current = remote.entities.mapValues(\.parent)
        for (id, entry) in hub.entries { current[id] = entry.parent }
        for (id, place) in created { current[id] = place.parent }
        func cycles(_ id: String, into parent: String) -> Bool {
            var at: String? = parent
            for _ in 0..<256 {
                guard let here = at else { return false }
                if here == id { return true }
                at = current[here]
            }
            return true
        }
        var pending = ids, out: [String] = []
        while !pending.isEmpty {
            guard let index = pending.firstIndex(where: { id in moves[id].map { !cycles(id, into: $0.parent) } ?? true }) else { out += pending; break }
            let id = pending.remove(at: index)
            out.append(id)
            if let move = moves[id] { current[id] = move.parent }
        }
        return out
    }

    // MARK: Pieces

    static func randomSuffix() -> String {
        let alphabet = Array("0123456789abcdefghijklmnopqrstuvwxyz")
        return String((0..<6).map { _ in alphabet.randomElement()! })
    }

    private static func newCause() -> String { UUID().uuidString }

    static func metaJSON(_ e: SyncedEntity) -> JSON {
        var meta: [String: JSON] = ["name": .string(e.name ?? "Untitled")]
        if let icon = e.icon { meta["icon"] = .string(icon) }
        if let theme = e.theme { meta["theme"] = .string(theme) }
        return .object(meta)
    }

    static func contentJSON(_ e: SyncedEntity) -> JSON {
        var content: [String: JSON] = ["url": .string(e.url ?? ""), "title": .string(e.title ?? "")]
        if let icon = e.icon { content["icon"] = .string(icon) }
        if let snooze = e.snooze { content["snooze"] = .int(snooze) }
        return .object(content)
    }

    private static func createOp(_ e: SyncedEntity, parent: String, pos: String) -> JSON {
        var op: [String: JSON] = ["op": "node.create", "id": .string(e.id), "type": .string(e.kind.rawValue), "parent": .string(parent), "pos": .string(pos)]
        switch e.kind {
        case .profile, .space, .folder: op["meta"] = metaJSON(e)
        case .pin:
            op["content"] = contentJSON(e)
            // a snapshot whose file the Hub has (the phone uploaded it first, SPEC 6.9) appears in one op, with its capture
            if let capture = e.capture { op["capture"] = capture.reference.json }
        }
        return .object(op)
    }

    /// Parents in an order where each comes before the parents of its own children (profiles, then Spaces and Favorites, then folders).
    private static func orderedParents(_ tree: SyncedTree) -> [String] {
        var seen = Set<String>(), out: [String] = []
        func visit(_ parent: String) {
            guard seen.insert(parent).inserted else { return }
            out.append(parent)
            for child in tree.order[parent] ?? [] {
                visit(child)
                if let e = tree.entities[child], e.kind == .profile { visit("fav:\(child)") }
            }
        }
        visit("root")
        return out
    }

    /// The new nodes, each after its parent if that is new too.
    private static func creationOrder(_ tree: SyncedTree, among ids: Set<String>) -> [String] {
        var out: [String] = [], done = Set<String>()
        func add(_ id: String) {
            guard ids.contains(id), done.insert(id).inserted, let e = tree.entities[id] else { return }
            let parent = e.favoriteProfile == nil ? e.parent : e.favoriteProfile!
            if ids.contains(parent) { add(parent) }
            out.append(id)
        }
        for parent in orderedParents(tree) { for id in tree.order[parent] ?? [] { add(id) } }
        return out
    }

    /// Indices of one longest strictly increasing subsequence of `values`.
    static func longestIncreasing(_ values: [Int]) -> [Int] {
        var tails: [Int] = [], tailIndex: [Int] = [], previous = [Int](repeating: -1, count: values.count)
        for (i, v) in values.enumerated() {
            var low = 0, high = tails.count
            while low < high { let mid = (low + high) / 2; if tails[mid] < v { low = mid + 1 } else { high = mid } }
            if low == tails.count { tails.append(v); tailIndex.append(i) } else { tails[low] = v; tailIndex[low] = i }
            previous[i] = low > 0 ? tailIndex[low - 1] : -1
        }
        var result: [Int] = [], at = tailIndex.last ?? -1
        while at >= 0 { result.append(at); at = previous[at] }
        return result.reversed()
    }
}
