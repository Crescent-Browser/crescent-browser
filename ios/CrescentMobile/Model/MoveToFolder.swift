import Foundation

/// "Move to Folder": the rules behind the panel that moves a page, or a folder, into one of a Space's folders (the desktop's `move_to_policy.h`, which this follows). The Space's
/// folders are a tree; the panel shows it with the path to the item's own folder open, filters the folders by name as you type, and offers the last few folders used. Pure, so it
/// is tested without views.
enum MoveToFolder {
    /// One folder of the Space. `parent` is `nil` at the top level.
    struct Folder: Equatable {
        var id: UUID
        var parent: UUID?
        var name: String
    }

    /// One row of the tree: what the panel draws for a folder.
    struct Row: Equatable {
        var id: UUID
        var name: String
        var depth: Int
        var hasChildren: Bool
        var isOpen: Bool
        /// The folder the item is in: shown, not pickable.
        var isCurrent: Bool
    }

    /// A folder found by typing: its name and where it is.
    struct Match: Equatable {
        var id: UUID
        var name: String
        /// The folders above it ("Clients / Invoices"), which tell same-named folders apart.
        var path: String
        var isCurrent: Bool
    }

    static let maxDepth = 32
    static let recentKept = 30        // remembered
    static let recentShown = 3        // shown per Space
    static let maxMatches = 40
    static let maxPathCharacters = 40

    // MARK: What can be moved, and where

    /// Whether the panel is offered for this item: a page or a folder of a Space (not a favorite, not private, not a pane of a split: it leaves its split first), in a
    /// Space that has a folder it could go in. The same folders as `folders(in:moving:)`, which the panel builds when it opens; a row only asks whether that list is empty.
    @MainActor
    static func isOffered(for node: Node, in store: TabStore) -> Bool {
        guard node.kind != .split, node.section != .favorite, !store.isPrivate(node.id), let space = node.spaceID,
              !(node.parentID.flatMap { store.node($0) }.map { $0.kind == .split } ?? false) else { return false }
        return store.hasFolderDestination(moving: node.id, in: space)
    }

    /// The Space's folders, each after the one that holds it and in sidebar order, leaving out the item itself and, for a folder, everything inside it (a folder cannot go
    /// into what it holds).
    @MainActor
    static func folders(in spaceID: UUID, store: TabStore, moving: UUID? = nil) -> [Folder] {
        var result: [Folder] = []
        var seen: Set<UUID> = []
        func visit(_ parent: UUID?, depth: Int) {
            guard depth <= maxDepth else { return }
            let children = parent.map { store.children(of: $0) } ?? store.pinned(in: spaceID)
            for node in children where node.kind == .folder && node.id != moving && seen.insert(node.id).inserted {
                result.append(Folder(id: node.id, parent: parent, name: node.displayTitle))
                visit(node.id, depth: depth + 1)
            }
        }
        visit(nil, depth: 0)
        return result
    }

    /// Where the item goes: into `folder`, or the top level of the Space's pins (`nil`).
    static func placement(into folder: UUID?, in spaceID: UUID) -> Placement {
        Placement(section: .pinned, spaceID: spaceID, parentID: folder, index: nil)
    }

    // MARK: The tree

    /// The folder's ancestors (not the folder itself): what starts open so the item's own folder is in view.
    static func ancestors(of folder: UUID?, in folders: [Folder]) -> Set<UUID> {
        guard let folder else { return [] }
        let parents = Dictionary(folders.map { ($0.id, $0.parent) }, uniquingKeysWith: { first, _ in first })
        var result: Set<UUID> = []
        var at: UUID? = folder
        for _ in 0...maxDepth {
            guard let current = at, let parent = parents[current] ?? nil else { break }
            result.insert(parent)
            at = parent
        }
        return result
    }

    /// The tree in display order: each folder, then (when open) its folders. A folder whose parent is not among them is unreachable and left out.
    static func rows(_ folders: [Folder], open: Set<UUID>, current: UUID?) -> [Row] {
        let ids = Set(folders.map(\.id))
        var children: [UUID?: [Folder]] = [:]
        for folder in folders where folder.parent == nil || ids.contains(folder.parent!) { children[folder.parent, default: []].append(folder) }
        var rows: [Row] = []
        var seen: Set<UUID> = []
        func visit(_ parent: UUID?, depth: Int) {
            for folder in children[parent] ?? [] where seen.insert(folder.id).inserted {
                let hasChildren = !(children[folder.id] ?? []).isEmpty
                let isOpen = hasChildren && open.contains(folder.id)
                rows.append(Row(id: folder.id, name: folder.name, depth: depth, hasChildren: hasChildren, isOpen: isOpen, isCurrent: folder.id == current))
                if isOpen, depth < maxDepth { visit(folder.id, depth: depth + 1) }
            }
        }
        visit(nil, depth: 0)
        return rows
    }

    // MARK: Typing

    /// Text as the filter compares it: trimmed, and without case as the locale folds it (an accent still counts, as on the desktop: "café" is not "cafe").
    static func folded(_ text: String) -> String {
        text.trimmingCharacters(in: .whitespacesAndNewlines).folding(options: [.caseInsensitive], locale: .current)
    }

    /// "Clients / Invoices"; a long path keeps its first and last names: "CB / … / Tools".
    static func pathText(_ segments: [String], maxCharacters: Int = maxPathCharacters) -> String {
        let full = segments.joined(separator: " / ")
        if full.count <= maxCharacters || segments.count < 3 { return full }
        return "\(segments.first ?? "") / … / \(segments.last ?? "")"
    }

    /// Folders whose name holds `query`, or that sit inside a folder whose name does: names that start with it first, then names that hold it, then folders inside a match;
    /// shorter paths before longer, then in the Space's order. Empty for no query.
    static func matches(_ folders: [Folder], query: String, current: UUID? = nil) -> [Match] {
        let wanted = folded(query)
        guard !wanted.isEmpty else { return [] }
        let byID = Dictionary(folders.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        // reachable from the top: a folder whose chain of parents ends somewhere that is not a folder here is left out
        func segments(_ id: UUID) -> [String]? {
            var names: [String] = []
            var at: UUID? = id
            for _ in 0...maxDepth {
                guard let current = at else { return names }
                guard let folder = byID[current] else { return nil }
                names.insert(folder.name, at: 0)
                at = folder.parent
            }
            return nil
        }
        struct Hit { var rank: Int; var pathLength: Int; var order: Int; var match: Match }
        var hits: [Hit] = []
        for (order, folder) in folders.enumerated() {
            guard var names = segments(folder.id) else { continue }
            let name = folded(folder.name)
            var rank = -1
            if name.hasPrefix(wanted) { rank = 0 } else if name.contains(wanted) { rank = 1 }
            else if names.dropLast().contains(where: { folded($0).contains(wanted) }) { rank = 2 }
            guard rank >= 0 else { continue }
            names.removeLast()
            let path = pathText(names)
            hits.append(Hit(rank: rank, pathLength: path.count, order: order, match: Match(id: folder.id, name: folder.name, path: path, isCurrent: folder.id == current)))
        }
        hits.sort { ($0.rank, $0.pathLength, $0.order) < ($1.rank, $1.pathLength, $1.order) }
        return hits.prefix(maxMatches).map(\.match)
    }

    // MARK: Recent

    /// The folder goes to the front of the list of the last ones used, once, at most `recentKept`.
    static func pushRecent(_ recent: inout [UUID], _ folder: UUID) {
        recent.removeAll { $0 == folder }
        recent.insert(folder, at: 0)
        if recent.count > recentKept { recent.removeLast(recent.count - recentKept) }
    }

    /// What the panel lists as Recent for one Space: folders of that Space that still exist, newest first, not the item's own folder, at most three.
    static func recent(_ recent: [UUID], live: Set<UUID>, current: UUID? = nil) -> [UUID] {
        var result: [UUID] = []
        for id in recent {
            if result.count >= recentShown { break }
            if id == current || !live.contains(id) || result.contains(id) { continue }
            result.append(id)
        }
        return result
    }
}
