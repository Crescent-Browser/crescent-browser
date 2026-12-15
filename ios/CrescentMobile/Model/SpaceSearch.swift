import Foundation

/// The search box at the top of a Space's list: which of the Space's pins and folders it shows while something is typed. The rules are here, apart from any screen, so they
/// are tested as rules (`SpaceSearchTests`).
///
/// - A word matches without regard to case or accents ("cafe" finds "Café") in a pin's title, the name the person gave it, the title the desktop knows it by, and the
///   host and path of its address (and of the address it is pinned at). Several words must all be found, each anywhere in that text.
/// - A pin that matches is shown, in the folders that hold it. A folder whose own name matches is shown with everything in it.
/// - A split is a single row: it is shown, whole, when any of its panes matches.
/// - A pin that is asleep (snoozed) is under Snoozed, not in the list, so it is not here.
///
/// Nothing in the saved model is read except through `TabStore`'s indexes (`pinned(in:)`, `children(of:)`): one walk of the Space's pins, once per query, never one walk
/// per row.
enum SpaceSearch {
    /// What the list shows for a query: the ids of the rows (pins, splits and folders) that stay.
    struct Result: Equatable {
        /// The query's words, folded (`fold`), for what is searched outside the pinned list (the Favorites).
        var words: [String]
        var visible: Set<UUID>
        /// Nothing in the Space matches.
        var isEmpty: Bool { visible.isEmpty }
    }

    /// Lower case, without accents or width forms: what is compared.
    static func fold(_ text: String) -> String {
        text.folding(options: [.caseInsensitive, .diacriticInsensitive, .widthInsensitive], locale: nil)
    }

    /// The query's words, folded. Empty for an empty (or blank) query: the list is not filtered.
    static func words(_ query: String) -> [String] {
        fold(query).split(whereSeparator: \.isWhitespace).map(String.init)
    }

    /// Whether every word is in the text a pin or folder is found by.
    static func matches(_ node: Node, words: [String]) -> Bool {
        guard !words.isEmpty else { return false }
        let haystack = fold(searchText(of: node))
        return words.allSatisfy { haystack.contains($0) }
    }

    /// The title, the name the person gave, the desktop's title and the host and path of each address, one after the other.
    private static func searchText(of node: Node) -> String {
        var parts: [String] = [node.title]
        if let name = node.userTitle { parts.append(name) }
        if node.kind == .page {
            if let saved = node.savedTitle { parts.append(saved) }
            for address in [node.url, node.savedURL] {
                guard let address else { continue }
                if let host = address.host(percentEncoded: false) { parts.append(host) }
                parts.append(address.path(percentEncoded: false))
            }
        }
        return parts.joined(separator: " ")
    }

    /// The rows of the Space's pinned list that stay for `query`; nil when the query has no words (nothing is filtered).
    @MainActor
    static func filter(_ query: String, in spaceID: UUID, store: TabStore, isAsleep: (Node) -> Bool) -> Result? {
        let words = words(query)
        guard !words.isEmpty else { return nil }
        var visible: Set<UUID> = []
        var seen: Set<UUID> = []

        /// Whether the node, or anything in it, is shown. `inMatchingFolder`: a folder above it matched by name, so all of it is.
        func visit(_ node: Node, inMatchingFolder: Bool) -> Bool {
            guard !isAsleep(node), seen.insert(node.id).inserted else { return false }
            switch node.kind {
            case .page:
                guard inMatchingFolder || matches(node, words: words) else { return false }
                visible.insert(node.id)
                return true
            case .split:
                guard inMatchingFolder || store.panes(of: node.id).contains(where: { matches($0, words: words) }) else { return false }
                visible.insert(node.id)
                return true
            case .folder:
                let named = inMatchingFolder || matches(node, words: words)
                var shown = named
                for child in store.children(of: node.id) where visit(child, inMatchingFolder: named) { shown = true }
                if shown { visible.insert(node.id) }
                return shown
            }
        }
        for node in store.pinned(in: spaceID) { _ = visit(node, inMatchingFolder: false) }
        return Result(words: words, visible: visible)
    }
}

/// The last `SpaceSearch.filter` the list asked for, so that every row asks the same question and only the first one is worked out. Not observed: the list redraws for
/// the changes (the query, the library, the clock) that make an answer stale.
@MainActor
final class SpaceSearchCache {
    private var key: Key?
    private var cached: SpaceSearch.Result?
    private struct Key: Equatable { var query: String; var space: UUID; var revision: Int; var now: Date }

    func result(for query: String, in space: UUID, store: TabStore, now: Date) -> SpaceSearch.Result? {
        let key = Key(query: query, space: space, revision: store.revision, now: now)
        if key == self.key { return cached }
        cached = SpaceSearch.filter(query, in: space, store: store) { store.isAsleep($0, now: now) }
        self.key = key
        return cached
    }
}
