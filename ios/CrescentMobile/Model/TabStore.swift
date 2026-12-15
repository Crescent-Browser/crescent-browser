import Foundation
import Observation

/// What a change touched, delivered to `TabStore.onChange` after it is applied.
/// Persistence listens today; sync and the command layer (#69) attach here.
struct ChangeRecord: Sendable, Equatable {
    enum Kind: String, Sendable {
        case add, remove, move, rename, navigate, pin, unpin, archive, restore, split, unsplit, snooze
        case space, profile
    }
    var kind: Kind
    var ids: [UUID]
    var origin: ChangeOrigin
    /// For a move: the pages that are in another Profile than they were (the page moved, or those inside a folder or split that moved: `ids` has only the container).
    /// What belongs to the old Profile (a picture of its page, an extension's tab) is let go of for them.
    var changedProfile: [UUID] = []
    /// Section changes can move a tab and change its WebExtensions pinned state in one action.
    var changedPinned: [UUID] = []
    var extensionPinnedChanges: [UUID] {
        kind == .pin || kind == .unpin ? ids : changedPinned
    }
}

/// Where a node goes when it is moved.
struct Placement: Equatable, Sendable {
    var section: NodeSection
    /// Required for pinned and today, `nil` for favorites.
    var spaceID: UUID?
    /// Destination folder (pinned only).
    var parentID: UUID?
    /// Position among the destination's siblings. `nil` appends.
    var index: Int?
}

/// The Swift-owned tab model. It lives in Swift because WebKit's extension
/// protocols ask for tab order, selection and pinned state synchronously on the
/// main thread (#63). The shared C++ core feeds it; Swift runs no merge logic.
@MainActor
@Observable
final class TabStore {
    private(set) var profiles: [Profile]
    private(set) var spaces: [Space]
    /// Sidebar order. Any write, including one field of one node, drops the lookup maps (`didSet`); the next query rebuilds them.
    private(set) var nodes: [Node] {
        didSet { nodeIndexesDirty = true; folderCensusDirty = true }
    }
    private(set) var archive: [ArchivedTab]
    var lastSpaceID: UUID?

    /// Bumped on every committed change; views and tests can wait on it.
    private(set) var revision = 0
    /// The folders opened since the app started (`isFolderOpen`). Not part of `nodes`: no index is dropped, nothing is saved, no change is announced.
    private(set) var openFolders: Set<UUID> = []
    /// The private tabs, oldest first (see `addPrivateTab`).
    private(set) var privateTabs: [Node] = [] {
        didSet { privateIndexDirty = true }
    }
    /// Id → slot in `nodes`, parent → child slots in `nodes` order, and the top-level rows of each section. Rebuilt after `nodes` changes.
    @ObservationIgnored private var nodeIndexesDirty = true
    @ObservationIgnored private var nodeByID: [UUID: Int] = [:]
    @ObservationIgnored private var childrenByParent: [UUID: [Int]] = [:]
    @ObservationIgnored private var pinnedBySpace: [UUID: [Int]] = [:]
    @ObservationIgnored private var todayBySpace: [UUID: [Int]] = [:]
    @ObservationIgnored private var favoritesByProfile: [UUID: [Int]] = [:]
    @ObservationIgnored private var privateIndexDirty = true
    @ObservationIgnored private var privateByID: [UUID: Int] = [:]
    @ObservationIgnored private var privateIDs: Set<UUID> = []
    /// Reachable folders of each Space, so a row can ask whether "Move to Folder…" is offered without walking the tree. Dropped with `nodes`.
    @ObservationIgnored private var folderCensusDirty = true
    @ObservationIgnored private var folderCensusBySpace: [UUID: FolderCensus] = [:]
    /// Private tabs went (closed, removed, or with their Profile): the engine lets go of their pages, and of their website data once none is left.
    @ObservationIgnored var onPrivateTabsRemoved: (() -> Void)?
    /// A private tab was added, changed or removed: the phone's own record of them (`PrivateTabsFile`) is saved. Not an announced change: nothing here is
    /// sent anywhere.
    @ObservationIgnored var onPrivateTabsChanged: (() -> Void)?

    @ObservationIgnored var onChange: ((ChangeRecord) -> Void)?
    /// What this phone and its Hub last agreed on: saved with the model (see `SyncCheckpoint`), changed only by the sync bridge.
    @ObservationIgnored private(set) var syncCheckpoint: SyncCheckpoint
    /// Called when the checkpoint changed without the model changing, so it is saved too.
    @ObservationIgnored var onCheckpointChange: (() -> Void)?

    static let archiveLimit = 200
    static let maxSplitPanes = 4

    // MARK: Creation

    init(snapshot: ModelSnapshot? = nil) {
        let snap = snapshot?.repaired() ?? Self.freshSnapshot()
        self.profiles = snap.profiles
        self.spaces = snap.spaces
        self.nodes = snap.nodes
        self.archive = snap.archive
        self.lastSpaceID = snap.lastSpaceID ?? snap.spaces.first?.id
        self.syncCheckpoint = snap.sync ?? SyncCheckpoint()
    }

    static let starterProfileName = "Personal"
    /// The phone's own Space: named for the device ("This Phone"), with its icon (`LocalDevice`).
    static var starterSpaceName: String { LocalDevice.spaceName }
    static var starterSpaceTheme: String { "aurora" }
    static var starterSpaceSymbol: String { LocalDevice.spaceSymbol }

    /// The Space a Profile gets when it has none (a desktop Profile that arrives without one, a Profile made here): not this device's, so it is not named for it.
    static let neutralSpaceName = "Home", neutralSpaceSymbol = "house.fill"

    /// Whether a Space is the one a phone is born with: this device's, another device's (a backup moved from an iPhone to an iPad), or what it was called before it was
    /// named for the device. A phone that still has only this, untouched, takes the Hub's first Profile and Space when it pairs.
    static func isStarterSpace(_ space: Space) -> Bool {
        guard space.themeID == starterSpaceTheme else { return false }
        return [(LocalDevice.phoneName, LocalDevice.phoneSymbol), (LocalDevice.padName, LocalDevice.padSymbol), (neutralSpaceName, neutralSpaceSymbol)]
            .contains { $0.0 == space.name && $0.1 == space.symbol }
    }

    /// First launch: one Profile with one Space, as on the desktop.
    static func freshSnapshot() -> ModelSnapshot {
        let profile = Profile(id: UUID(), name: starterProfileName)
        let space = Space(id: UUID(), profileID: profile.id, name: starterSpaceName,
                          themeID: starterSpaceTheme, symbol: starterSpaceSymbol)
        return ModelSnapshot(profiles: [profile], spaces: [space], nodes: [],
                             archive: [], lastSpaceID: space.id)
    }

    var snapshot: ModelSnapshot {
        ModelSnapshot(profiles: profiles, spaces: spaces, nodes: nodes,
                      archive: archive, lastSpaceID: lastSpaceID, sync: syncCheckpoint.isEmpty ? nil : syncCheckpoint)
    }

    // MARK: Queries

    func profile(_ id: UUID) -> Profile? { profiles.first { $0.id == id } }
    func space(_ id: UUID) -> Space? { spaces.first { $0.id == id } }
    func node(_ id: UUID) -> Node? {
        ensureNodeIndexes()
        if let index = nodeByID[id], nodes.indices.contains(index), nodes[index].id == id { return nodes[index] }
        ensurePrivateIndex()
        if let index = privateByID[id], privateTabs.indices.contains(index), privateTabs[index].id == id { return privateTabs[index] }
        return nil
    }
    func isPrivate(_ id: UUID) -> Bool {
        ensurePrivateIndex()
        return privateIDs.contains(id)
    }

    func spaces(in profileID: UUID) -> [Space] { spaces.filter { $0.profileID == profileID } }

    /// Every Space in the order the Spaces sheet's bar shows them: Profile by Profile, each Profile's Spaces in their own order.
    var spacesInBarOrder: [Space] { profiles.flatMap { spaces(in: $0.id) } }

    /// The Space after (or before) `id` in the bar, or nil at either end: swiping between Spaces stops there rather than wrapping round.
    func neighbourSpace(of id: UUID, forward: Bool) -> Space? {
        let order = spacesInBarOrder
        guard let index = order.firstIndex(where: { $0.id == id }) else { return nil }
        let next = forward ? index + 1 : index - 1
        return order.indices.contains(next) ? order[next] : nil
    }

    func favorites(in profileID: UUID) -> [Node] {
        ensureNodeIndexes()
        return nodes(at: favoritesByProfile[profileID] ?? [])
    }

    /// Top-level pinned nodes of a Space (folders and pages, not folder contents).
    func pinned(in spaceID: UUID) -> [Node] {
        ensureNodeIndexes()
        return nodes(at: pinnedBySpace[spaceID] ?? [])
    }

    /// Where a tab is, for its card in the tab switcher: "Studio · Work" (its Space, and its Profile when there are several Profiles). Nil when there is only one Space: there is
    /// nothing to tell apart. The phone's tabs are one list across Spaces and Profiles, so with several the same page can be open in two Profiles, each signed in to another account.
    func placeLabel(of node: Node) -> String? {
        guard let spaceID = node.spaceID, let home = space(spaceID) else { return nil }
        return placeLabel(ofSpace: home)
    }

    /// The Space the bar shows for the page on screen: its own icon and colours. Not for a private tab (it belongs to a Profile, not a Space), not for a page with no Space, and not
    /// for the phone's own Space, which is drawn plainly (`LocalDevice.isLocal`).
    func markedSpace(for node: Node?, isPrivate: Bool) -> Space? {
        guard !isPrivate, let spaceID = node?.spaceID, let home = space(spaceID), !LocalDevice.isLocal(home) else { return nil }
        return home
    }

    /// The same for a Space itself ("Studio · Work"; just its name with one Profile; nil with only one Space).
    func placeLabel(ofSpace home: Space) -> String? {
        guard spaces.count > 1 else { return nil }
        guard profiles.count > 1, let profile = profile(home.profileID) else { return home.name }
        return "\(home.name) · \(profile.name)"
    }

    func today(in spaceID: UUID) -> [Node] {
        ensureNodeIndexes()
        return nodes(at: todayBySpace[spaceID] ?? [])
    }

    // MARK: Snooze

    /// Whether a pin is asleep now (it waits in its Space's Snoozed list rather than among the pins).
    func isAsleep(_ node: Node, now: Date = Date()) -> Bool { Snooze.state(node.snoozeUntil, now: now) == .asleep }

    /// A Space's sleeping pins, in folders too: soonest first, then by title as a person reads it, then id (the desktop's order).
    func snoozed(in spaceID: UUID, now: Date = Date()) -> [Node] {
        nodes.filter { $0.spaceID == spaceID && $0.section == .pinned && $0.isPage && isAsleep($0, now: now) }.sorted(by: Self.wakesBefore)
    }

    /// Every sleeping pin of every Space and Profile, in folders too, in the same order (docs/plans/all-snoozed-list.md). A due pin is back among its pins and is not in it.
    func allSnoozed(now: Date = Date()) -> [Node] {
        nodes.filter { $0.section == .pinned && $0.isPage && isAsleep($0, now: now) }.sorted(by: Self.wakesBefore)
    }

    private static func wakesBefore(_ a: Node, _ b: Node) -> Bool {
        if a.snoozeUntil != b.snoozeUntil { return (a.snoozeUntil ?? .distantPast) < (b.snoozeUntil ?? .distantPast) }
        let x = a.displayTitle.localizedLowercase, y = b.displayTitle.localizedLowercase
        return x != y ? x < y : a.id.uuidString < b.id.uuidString
    }

    /// A split pane cannot sleep. A pin with credentials can still wake or be unpinned.
    func canSnooze(_ id: UUID) -> Bool {
        guard let pin = node(id), pin.isPage, pin.section == .pinned else { return false }
        return PinAddress.permitsSaving(pin.savedURL, pin.url) && pin.parentID.flatMap(node)?.kind != .split
    }

    /// Puts a pin to sleep until a time, or wakes it (`nil`). Only pins snooze (a Favorite or a tab has nowhere to come back to).
    func setSnooze(_ id: UUID, until: Date?, origin: ChangeOrigin = .user, keepSwitcherCard: Bool = false, now: Date = Date()) {
        guard let index = nodes.firstIndex(where: { $0.id == id }), nodes[index].isPage, nodes[index].section == .pinned else { return }
        if until != nil, !canSnooze(id) { return }
        // whole seconds: what the wire carries (milliseconds) reads back as the same time
        let value = until.flatMap { Snooze.normalized($0, now: now) }
        guard nodes[index].snoozeUntil != value else { return }
        if keepSwitcherCard { nodes[index].keepsPlacedCard = true }
        nodes[index].snoozeUntil = value
        commit(.snooze, [id], origin)
    }

    /// The phone's open tabs, oldest first: the Today pages of every Space, as one list. Today tabs are this phone's own (they are never
    /// synced), so the switcher shows them together whatever Space or Profile each was opened in; each keeps its Profile's cookies and site
    /// data. A split shows as the pane it has in front.
    func phoneTabs() -> [Node] {
        var result: [Node] = []
        for space in spaces {
            for node in today(in: space.id) {
                switch node.kind {
                case .page: result.append(node)
                case .split:
                    let panes = panes(of: node.id)
                    if let front = panes.first(where: { $0.id == node.focusedChild }) ?? panes.first { result.append(front) }
                case .folder: break
                }
            }
        }
        return result.enumerated().sorted { a, b in
            a.element.createdAt != b.element.createdAt ? a.element.createdAt < b.element.createdAt : a.offset < b.offset
        }.map(\.element)
    }

    /// The phone's open tabs in one Space, oldest first (the switcher shows one Space's tabs at a time, with several Spaces).
    func phoneTabs(in spaceID: UUID) -> [Node] { phoneTabs().filter { $0.spaceID == spaceID } }

    func children(of parentID: UUID) -> [Node] {
        ensureNodeIndexes()
        return nodes(at: childrenByParent[parentID] ?? [])
    }

    /// Whether `folders(in:moving:)` would list anything. One census of the Space per change to `nodes`, then a lookup: a row must not walk the library to decide.
    func hasFolderDestination(moving: UUID, in spaceID: UUID) -> Bool {
        let census = folderCensus(in: spaceID)
        if let inside = census.subtree[moving] { return inside < census.total }
        return census.total > 0
    }

    /// Pages inside a split, in order.
    func panes(of splitID: UUID) -> [Node] { children(of: splitID).filter(\.isPage) }

    /// Every page a person can land on in a Space, in the order they appear in
    /// the sidebar: favorites, pinned (folders flattened), Today. Splits count
    /// once, as their focused pane. Used for swiping between tabs. A sleeping
    /// (snoozed) pin is not one: it is under Snoozed until it is due or woken.
    func orderedPages(in spaceID: UUID) -> [Node] {
        guard let space = space(spaceID) else { return [] }
        var result: [Node] = []
        let now = Date()
        func visit(_ node: Node) {
            switch node.kind {
            case .page: if !isAsleep(node, now: now) { result.append(node) }
            case .folder: children(of: node.id).forEach(visit)
            case .split:
                let panes = panes(of: node.id)
                if let focus = panes.first(where: { $0.id == node.focusedChild }) ?? panes.first {
                    result.append(focus)
                }
            }
        }
        favorites(in: space.profileID).forEach(visit)
        pinned(in: spaceID).forEach(visit)
        today(in: spaceID).forEach(visit)
        return result
    }

    /// The top-level or contained ancestor chain, nearest first.
    func ancestors(of id: UUID) -> [Node] {
        var chain: [Node] = []
        var seen: Set<UUID> = [id]
        var current = node(id)?.parentID
        // Walk to the root however deep the tree is; a repeated id means a cycle, so stop.
        while let pid = current, seen.insert(pid).inserted, let parent = node(pid) {
            chain.append(parent)
            current = parent.parentID
        }
        return chain
    }

    /// Count of page nodes, for badges.
    func pageCount(in spaceID: UUID) -> Int {
        nodes.filter { $0.spaceID == spaceID && $0.isPage }.count
    }

    // MARK: Pages

    /// Opens a new tab at the top of a Space's Today list.
    @discardableResult
    func addTab(url: URL?, title: String = "", in spaceID: UUID, capture: SnapshotCapture? = nil,
                origin: ChangeOrigin = .user) -> Node? {
        guard let space = space(spaceID) else { return nil }
        let now = Date()
        var node = Node(id: UUID(), profileID: space.profileID, spaceID: spaceID,
                        section: .today, kind: .page, parentID: nil, title: title,
                        url: url, savedURL: nil, createdAt: now, lastActiveAt: now)
        node.capture = capture
        insert(node, atSiblingIndex: 0)
        commit(.add, [node.id], origin)
        return node
    }

    /// Pins a URL straight into a Space (Share sheet, import).
    @discardableResult
    func addPin(url: URL, title: String = "", in spaceID: UUID, parentID: UUID? = nil,
                id: UUID = UUID(), origin: ChangeOrigin = .user) -> Node? {
        guard let space = space(spaceID), node(id) == nil else { return nil }
        if let parentID, !isFolder(parentID, in: spaceID) { return nil }
        let now = Date()
        var node = Node(id: id, profileID: space.profileID, spaceID: spaceID,
                        section: .pinned, kind: .page, parentID: parentID, title: title,
                        url: url, savedURL: url, createdAt: now, lastActiveAt: now)
        node.savedTitle = title.isEmpty ? nil : title
        insert(node, atSiblingIndex: nil)
        commit(.add, [node.id], origin)
        return node
    }

    /// Keeps a Snapshot as a tab of its own: in `spaceID`, right after `source` when that is a pin in the same place, else at the end of the Space's pinned
    /// items. `source` (the live tab) is left as it was. The tab shows the saved copy; its address and title are the page's, for Open Live Page.
    @discardableResult
    func addSnapshot(of source: Node?, url: URL, title: String, capture: SnapshotCapture, in spaceID: UUID, parentID: UUID? = nil,
                     origin: ChangeOrigin = .user) -> Node? {
        guard let space = space(spaceID), node(capture.id) == nil, nodes.allSatisfy({ $0.capture?.id != capture.id }) else { return nil }
        if let parentID, !isFolder(parentID, in: spaceID) { return nil }
        // Right after the pin it was taken from, when that pin is in this Space; else the end of the pinned items.
        var parent = parentID
        var index: Int?
        if let source, source.section == .pinned, source.spaceID == spaceID, source.parentID.map({ isFolder($0, in: spaceID) }) ?? true {
            parent = source.parentID
            index = children(ofParent: parent, in: spaceID).firstIndex { $0.id == source.id }.map { $0 + 1 }
        }
        let now = Date()
        var node = Node(id: UUID(), profileID: space.profileID, spaceID: spaceID,
                        section: .pinned, kind: .page, parentID: parent, title: title,
                        url: url, savedURL: url, createdAt: now, lastActiveAt: now)
        node.savedTitle = title.isEmpty ? nil : title
        node.capture = capture
        insert(node, atSiblingIndex: index)
        commit(.add, [node.id], origin)
        return node
    }

    /// The pinned items of a Space at one level: its top level, or the inside of a folder.
    private func children(ofParent parent: UUID?, in spaceID: UUID) -> [Node] {
        parent.map { children(of: $0) } ?? pinned(in: spaceID)
    }

    /// Every Snapshot file the model still refers to (open tabs, pins and the Archive): the rest may go.
    var captureIDs: Set<UUID> {
        Set(nodes.compactMap { $0.capture?.id }).union(archive.compactMap { $0.capture?.id })
    }

    /// Whether the synced tree carries this snapshot with its pin: the Hub has its file, and it is the Hub of the vault this phone is in (a snapshot sealed for
    /// another vault names a file this Hub does not have).
    func publishes(_ capture: SnapshotCapture) -> Bool {
        guard let remote = capture.remote, remote.onHub, let vault = syncCheckpoint.vault else { return false }
        return remote.vault == vault
    }

    /// The pages whose snapshot the Hub does not have yet and that will be published when it does (pinned or Favorites: Today tabs are not synced), oldest first.
    func unpublishedSnapshots() -> [Node] {
        nodes.filter { $0.isPage && ($0.section == .pinned || $0.section == .favorite) && $0.capture.map { !publishes($0) } ?? false }
            .sorted { ($0.capture?.capturedAt ?? .distantPast) < ($1.capture?.capturedAt ?? .distantPast) }
    }

    /// Changes a page's snapshot where this phone keeps it (a file sealed, a file uploaded). Not the person's change, so the sync bridge is told by the caller.
    @discardableResult
    func updateCapture(_ nodeID: UUID, origin: ChangeOrigin = .sync, _ change: (inout SnapshotCapture) -> Void) -> Bool {
        guard let index = nodes.firstIndex(where: { $0.id == nodeID }), var capture = nodes[index].capture else { return false }
        let before = capture
        change(&capture)
        guard capture != before else { return false }
        nodes[index].capture = capture
        commit(.rename, [nodeID], origin)
        return true
    }

    /// Cmd+D on the desktop: pin the page, or unpin it back to Today.
    func togglePin(_ id: UUID, origin: ChangeOrigin = .user) {
        guard !isPrivate(id), let node = node(id), node.isPage else { return }
        if node.section == .pinned { unpin(id, origin: origin) } else { pin(id, origin: origin) }
    }

    func pin(_ id: UUID, origin: ChangeOrigin = .user, keepSwitcherCard: Bool = false) {
        guard let node = node(id), node.isPage, node.section != .pinned,
              PinAddress.permitsSaving(node.url, node.savedURL),
              let spaceID = node.spaceID else { return }
        var moved = node
        moved.section = .pinned
        if keepSwitcherCard { moved.keepsPlacedCard = true }
        moved.savedURL = node.url
        moved.savedTitle = node.title.isEmpty ? nil : node.title
        moved.parentID = nil
        replace(moved)
        // A pin lands at the end of the pinned list, outside any split.
        place(id, Placement(section: .pinned, spaceID: spaceID, parentID: nil, index: nil))
        if let old = node.parentID { collapseSplitIfNeeded(old) }
        commit(.pin, [id], origin)
    }

    func unpin(_ id: UUID, origin: ChangeOrigin = .user) {
        guard let node = node(id), node.isPage, node.section == .pinned,
              let spaceID = node.spaceID else { return }
        var moved = node
        moved.section = .today
        moved.keepsPlacedCard = nil
        moved.savedURL = nil
        moved.savedTitle = nil
        moved.parentID = nil
        moved.snoozeUntil = nil         // a tab does not snooze
        replace(moved)
        place(id, Placement(section: .today, spaceID: spaceID, parentID: nil, index: 0))
        if let old = node.parentID { collapseSplitIfNeeded(old) }
        commit(.unpin, [id], origin)
    }

    /// Adds or removes a page from the Profile's Favorites row.
    func setFavorite(_ id: UUID, _ isFavorite: Bool, origin: ChangeOrigin = .user) {
        guard !isPrivate(id), let node = node(id), node.isPage else { return }
        if isFavorite, node.section != .favorite {
            guard PinAddress.permitsSaving(node.url, node.savedURL) else { return }
            var moved = node
            moved.section = .favorite
            moved.spaceID = nil
            moved.snoozeUntil = nil         // only pins snooze
            if node.savedURL == nil { moved.savedURL = node.url; moved.savedTitle = node.title.isEmpty ? nil : node.title }     // a pin keeps what it was pinned as
            moved.parentID = nil
            replace(moved)
            place(id, Placement(section: .favorite, spaceID: nil, parentID: nil, index: nil))
            if let old = node.parentID { collapseSplitIfNeeded(old) }
            commit(.pin, [id], origin)
        } else if !isFavorite, node.section == .favorite, let space = spaces(in: node.profileID).first {
            var moved = node
            moved.section = .today
            moved.keepsPlacedCard = nil
            moved.spaceID = space.id
            moved.savedURL = nil
            moved.savedTitle = nil
            moved.parentID = nil
            replace(moved)
            place(id, Placement(section: .today, spaceID: space.id, parentID: nil, index: 0))
            commit(.unpin, [id], origin)
        }
    }

    /// Records that a page navigated. A pin keeps its saved URL (SYNC-8).
    func recordNavigation(_ id: UUID, url: URL?, title: String?) {
        if updatePrivate(id, { node in
            var changed = false
            if let url, node.url != url { node.url = url; changed = true }
            if let title, !title.isEmpty, node.title != title { node.title = title; changed = true }
            return changed
        }) { return }
        guard let index = nodes.firstIndex(where: { $0.id == id }) else { return }
        var node = nodes[index]
        var changed = false
        if let url, node.url != url { node.url = url; changed = true }
        if let title, !title.isEmpty, node.title != title { node.title = title; changed = true }
        guard changed else { return }
        nodes[index] = node
        commit(.navigate, [id], .user)
    }

    /// "Clear" in the sidebar: archives every open Today page of a Space except `keeping` and, if it
    /// is in a split, that split's other panes. Nothing is deleted outright. Returns the pages closed.
    @discardableResult
    func clearToday(in spaceID: UUID, keeping page: UUID?, origin: ChangeOrigin = .user) -> [UUID] {
        let keptContainer = page.flatMap(node).map { $0.parentID ?? $0.id }
        var pages: [UUID] = []
        for node in today(in: spaceID) where node.id != keptContainer {
            if node.kind == .split { pages += panes(of: node.id).map(\.id) } else if node.isPage { pages.append(node.id) }
        }
        for id in pages { close(id, origin: origin) }
        return pages
    }

    /// Closing a pin sends it back to the page it was pinned at.
    func resetToSavedURL(_ id: UUID) {
        guard let index = nodes.firstIndex(where: { $0.id == id }) else { return }
        let saved = nodes[index].savedURL
        guard nodes[index].keepsPlacedCard == true || (saved != nil && nodes[index].url != saved) else { return }
        if let saved { nodes[index].url = saved }
        nodes[index].keepsPlacedCard = nil
        commit(.navigate, [id], .user)
    }

    func touch(_ id: UUID, at date: Date = Date()) {
        if updatePrivate(id, { $0.lastActiveAt = date; return false }) { return }
        guard let index = nodes.firstIndex(where: { $0.id == id }) else { return }
        nodes[index].lastActiveAt = date
        // Not a user-visible change; saved with the next commit.
    }

    func rename(_ id: UUID, to title: String, origin: ChangeOrigin = .user) {
        guard let index = nodes.firstIndex(where: { $0.id == id }) else { return }
        if nodes[index].isPage {
            // Pages keep their own title separately: navigation must not undo a rename.
            nodes[index].userTitle = title.trimmingCharacters(in: .whitespaces).isEmpty ? nil : title
        } else {
            nodes[index].title = title
        }
        commit(.rename, [id], origin)
    }

    // MARK: Private tabs

    /// A private tab. It is kept apart from `nodes`: it is never in the saved model, the synced tree, the Archive or what the extensions hear (its
    /// changes are never committed, so `onChange` never hears of them). The phone keeps its address and title, and nothing else, in a file of its own so
    /// that it is still there after the app is closed or the phone restarts (`PrivateTabsFile`); its website data is in memory only. It belongs to a
    /// Profile, whose private website data it uses, and not to a Space (as a Favorite does).
    @discardableResult
    func addPrivateTab(url: URL?, title: String = "", profileID: UUID) -> Node? {
        guard profile(profileID) != nil else { return nil }
        let now = Date()
        let node = Node(id: UUID(), profileID: profileID, spaceID: nil, section: .today, kind: .page, parentID: nil, title: title,
                        url: url, savedURL: nil, createdAt: now, lastActiveAt: now)
        privateTabs.append(node)
        revision += 1
        onPrivateTabsChanged?()
        return node
    }

    /// Whether any private tab has a page (whatever its address: `data:` and `about:` pages show content too, though none of them is kept). The
    /// Face ID lock protects these.
    var hasPrivatePages: Bool { privateTabs.contains { $0.url != nil } }

    /// What is kept of the open private tabs (`PrivateTabsFile`): the address and title of each page on the web. A tab that has no page yet, or a page that is
    /// not on the web, is not kept.
    var privateTabRecords: [PrivateTabsFile.Entry] {
        privateTabs.compactMap { tab in
            guard let url = tab.url, let scheme = url.scheme?.lowercased(), scheme == "http" || scheme == "https" else { return nil }
            return PrivateTabsFile.Entry(id: tab.id, profileID: tab.profileID, url: url, title: tab.title, createdAt: tab.createdAt, lastActiveAt: tab.lastActiveAt)
        }
    }

    /// Brings back the private tabs the phone kept, before those opened since (the app starts; or the phone was locked then and the file could not be read
    /// until it was unlocked). Those of a Profile that is gone are left out, and a tab is only once. Nothing is announced.
    func restorePrivateTabs(_ entries: [PrivateTabsFile.Entry]) {
        var seen = Set(nodes.map(\.id)).union(privateTabs.map(\.id))
        var restored: [Node] = []
        for entry in entries where profile(entry.profileID) != nil && seen.insert(entry.id).inserted {
            restored.append(Node(id: entry.id, profileID: entry.profileID, spaceID: nil, section: .today, kind: .page, parentID: nil, title: entry.title,
                                 url: entry.url, savedURL: nil, createdAt: entry.createdAt, lastActiveAt: entry.lastActiveAt))
        }
        guard !restored.isEmpty else { return }
        privateTabs.insert(contentsOf: restored, at: 0)
        revision += 1
    }

    /// The saved model, read at last. The app was started before the phone was unlocked for the first time, so the file could not be read and this run began with an
    /// empty model of its own (`AppEnvironment.savedModelIsReadable`): the person's takes its place, with what it agreed with the Hub. It is announced as what
    /// came from outside, which nothing is sent back for: what the Hub is to be told is found by comparing this model with that agreement, as at every start.
    /// `false`: the model is not one the app can use, and nothing changed.
    @discardableResult
    func replaceModel(with snapshot: ModelSnapshot) -> Bool {
        guard let snap = snapshot.repaired() else { return false }
        profiles = snap.profiles
        spaces = snap.spaces
        nodes = snap.nodes
        archive = snap.archive
        lastSpaceID = snap.lastSpaceID ?? snap.spaces.first?.id
        syncCheckpoint = snap.sync ?? SyncCheckpoint()
        commit(.profile, snap.profiles.map(\.id), .sync)
        return true
    }

    /// Closes the private tabs of some Profiles ("Clear Browsing Data").
    func closePrivateTabs(in profileIDs: Set<UUID>) {
        let before = privateTabs.count
        privateTabs.removeAll { profileIDs.contains($0.profileID) }
        guard privateTabs.count != before else { return }
        revision += 1
        onPrivateTabsRemoved?()
        onPrivateTabsChanged?()
    }

    /// Changes a private tab, when `id` is one (`change` says whether anything a view shows changed). `false`: it is not a private tab.
    private func updatePrivate(_ id: UUID, _ change: (inout Node) -> Bool) -> Bool {
        guard let index = privateTabs.firstIndex(where: { $0.id == id }) else { return false }
        if change(&privateTabs[index]) { revision += 1 }
        onPrivateTabsChanged?()
        return true
    }

    private func removePrivate(_ id: UUID) -> Bool {
        guard let index = privateTabs.firstIndex(where: { $0.id == id }) else { return false }
        privateTabs.remove(at: index)
        revision += 1
        onPrivateTabsRemoved?()
        onPrivateTabsChanged?()
        return true
    }

    // MARK: Closing

    /// Closes a page. A Today tab goes to the Archive; a pin stays (closing only
    /// unloads it, which the window does); a Favorite stays. A split dissolves
    /// when it would be left with one pane.
    @discardableResult
    func close(_ id: UUID, origin: ChangeOrigin = .user) -> Bool {
        if removePrivate(id) { return true }          // (never to the Archive)
        guard let node = node(id), node.isPage else { return false }
        switch node.section {
        case .pinned, .favorite:
            return false
        case .today:
            if let url = node.url, let spaceID = node.spaceID {
                archive.insert(ArchivedTab(id: node.id, spaceID: spaceID, title: node.displayTitle,
                                           url: url, archivedAt: Date(), capture: node.capture), at: 0)
                if archive.count > Self.archiveLimit { archive.removeLast(archive.count - Self.archiveLimit) }
            }
            let parent = node.parentID
            nodes.removeAll { $0.id == id }
            if let parent { collapseSplitIfNeeded(parent) }
            commit(.archive, [id], origin)
            return true
        }
    }

    /// Drops the empty tabs earlier versions made (a tab with no address and nothing shown): there is no new-tab page any more.
    func removeBlankTabs() {
        // the app's own clean-up, not the person's doing: recorded as a script's change
        for node in nodes where node.section == .today && node.isPage && node.url == nil { remove(node.id, origin: .script) }
    }

    /// Deletes a pin, favorite or folder (and a folder's contents) outright.
    func remove(_ id: UUID, origin: ChangeOrigin = .user) {
        if removePrivate(id) { return }
        guard let node = node(id) else { return }
        var doomed: Set<UUID> = [id]
        var frontier = [id]
        while let next = frontier.popLast() {
            for child in children(of: next) where doomed.insert(child.id).inserted { frontier.append(child.id) }
        }
        let parent = node.parentID
        nodes.removeAll { doomed.contains($0.id) }
        if let parent { collapseSplitIfNeeded(parent) }
        commit(.remove, Array(doomed), origin)
    }

    /// Forgets closed tabs, for "Clear Browsing Data".
    func clearArchive(profileIDs: Set<UUID>) {
        clearArchive(spaceIDs: Set(spaces.filter { profileIDs.contains($0.profileID) }.map(\.id)))
    }

    /// Forgets the closed tabs of some Spaces.
    func clearArchive(spaceIDs: Set<UUID>) {
        archive.removeAll { spaceIDs.contains($0.spaceID) }
        revision += 1
        onChange?(ChangeRecord(kind: .remove, ids: [], origin: .user))
    }

    // MARK: What a Space holds (the summary on "Clear Browsing Data")

    /// The pages open in a Space's Today list (a split's panes each count).
    func openTabCount(in spaceID: UUID) -> Int { nodes.filter { $0.spaceID == spaceID && $0.section == .today && $0.isPage }.count }
    /// The pages pinned in a Space (not Favorites, which belong to the Profile).
    func pinCount(in spaceID: UUID) -> Int { nodes.filter { $0.spaceID == spaceID && $0.section == .pinned && $0.isPage }.count }
    /// The closed tabs in a Space's Archive.
    func closedTabCount(in spaceID: UUID) -> Int { archive.filter { $0.spaceID == spaceID }.count }
    /// The private tabs open in a Profile.
    func privateTabCount(in profileID: UUID) -> Int { privateTabs.filter { $0.profileID == profileID }.count }

    /// Brings an archived tab back as a Today tab.
    @discardableResult
    func restore(_ archivedID: UUID, origin: ChangeOrigin = .user) -> Node? {
        guard let index = archive.firstIndex(where: { $0.id == archivedID }) else { return nil }
        let entry = archive.remove(at: index)
        let spaceID = space(entry.spaceID)?.id ?? spaces.first?.id
        guard let spaceID else { return nil }
        return addTab(url: entry.url, title: entry.title, in: spaceID, capture: entry.capture, origin: origin)      // a Snapshot comes back as a Snapshot
    }

    /// Moves Today tabs untouched for `interval` into the Archive.
    @discardableResult
    func archiveInactive(olderThan interval: TimeInterval, now: Date = Date(),
                         excluding keep: Set<UUID> = []) -> [UUID] {
        let cutoff = now.addingTimeInterval(-interval)
        let stale = nodes.filter {
            $0.section == .today && $0.isPage && $0.lastActiveAt < cutoff && !keep.contains($0.id)
        }
        for node in stale { _ = close(node.id, origin: .user) }
        return stale.map(\.id)
    }

    // MARK: Folders and order

    /// What a new folder is called: what the person typed with its edges trimmed, "New Folder" when there is nothing.
    nonisolated static func folderTitle(typed: String) -> String {
        let trimmed = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? "New Folder" : trimmed
    }

    @discardableResult
    func createFolder(named name: String, in spaceID: UUID, parentID: UUID? = nil,
                      origin: ChangeOrigin = .user) -> Node? {
        guard let space = space(spaceID) else { return nil }
        if let parentID, !isFolder(parentID, in: spaceID) { return nil }
        let now = Date()
        let folder = Node(id: UUID(), profileID: space.profileID, spaceID: spaceID,
                          section: .pinned, kind: .folder, parentID: parentID, title: name,
                          url: nil, savedURL: nil, createdAt: now, lastActiveAt: now)
        insert(folder, atSiblingIndex: nil)
        commit(.add, [folder.id], origin)
        return folder
    }

    /// Whether the person has opened this folder since the app started. Every folder is closed when the app opens, and one that arrives from the Hub is closed too
    /// (owner, 2026-12-11): open or closed is how this phone shows the list, so it is not in the saved model, never a change of the model's, and never sent.
    func isFolderOpen(_ id: UUID) -> Bool { openFolders.contains(id) }

    func setFolderOpen(_ id: UUID, _ open: Bool) {
        if open { openFolders.insert(id) } else { openFolders.remove(id) }
    }

    /// Moves a node. A folder cannot move into itself or its descendants.
    @discardableResult
    /// Whether `move` would take this placement. Nothing is changed: a caller that pins or unpins first (a drop between the sections) asks this before it does, so that
    /// a placement the store would refuse (a Space or folder that has gone meanwhile) does not leave the page unpinned, and without its saved address, in its old place.
    func canMove(_ id: UUID, to placement: Placement) -> Bool {
        guard !isPrivate(id), let node = node(id) else { return false }          // (a private tab is never pinned, moved into a Space or a folder)
        if node.isPage, placement.section != .today, !PinAddress.permitsSaving(node.url, node.savedURL) { return false }
        if node.kind == .folder && placement.section != .pinned { return false }
        if node.kind == .split && placement.section != node.section { return false }
        if let parentID = placement.parentID {
            guard let parent = self.node(parentID), parent.kind == .folder,
                  placement.section == .pinned, parent.spaceID == placement.spaceID else { return false }
            if parentID == id || ancestors(of: parentID).contains(where: { $0.id == id }) { return false }
        }
        if placement.section != .favorite, placement.spaceID.flatMap(space) == nil { return false }
        return true
    }

    func move(_ id: UUID, to placement: Placement, origin: ChangeOrigin = .user) -> Bool {
        move(id, to: placement, origin: origin) { _ in }
    }

    // Apply the card's snooze in the same publication as its new placement.
    func move(_ id: UUID, to placement: Placement, origin: ChangeOrigin, applying update: (inout Node) -> Void) -> Bool {
        guard canMove(id, to: placement), var node = node(id) else { return false }
        let destinationSpace = placement.spaceID.flatMap(space)

        let oldParent = node.parentID
        let oldProfile = node.profileID
        let wasPinned = node.section != .today
        node.section = placement.section
        node.spaceID = placement.section == .favorite ? nil : placement.spaceID
        node.parentID = placement.parentID
        if let space = destinationSpace { node.profileID = space.profileID }
        if placement.section == .today { node.savedTitle = nil } else if node.savedURL == nil { node.savedTitle = node.title.isEmpty ? nil : node.title }
        node.savedURL = placement.section == .today ? nil : (node.savedURL ?? node.url)
        if placement.section != .pinned { node.snoozeUntil = nil }     // only pins snooze
        if node.section == .today || node.profileID != oldProfile { node.keepsPlacedCard = nil }
        update(&node)
        replace(node)
        // A folder drags its contents along to the new Space and Profile.
        if node.kind != .page { cascadeContainer(of: id, from: node) }
        place(id, placement)
        if let oldParent, oldParent != placement.parentID { collapseSplitIfNeeded(oldParent) }
        var changed: [UUID] = []
        if let moved = self.node(id), moved.profileID != oldProfile {
            changed = moved.kind == .page ? [id] : descendantPages(of: id)
        }
        let changedPinned = node.isPage && wasPinned != (node.section != .today) ? [id] : []
        commit(.move, [id], origin, changedProfile: changed, changedPinned: changedPinned)
        return true
    }

    /// Reorders within one sibling group by index (SwiftUI `onMove` shape).
    func reorder(_ id: UUID, toSiblingIndex index: Int, origin: ChangeOrigin = .user) {
        guard let node = node(id) else { return }
        _ = move(id, to: Placement(section: node.section, spaceID: node.spaceID,
                                   parentID: node.parentID, index: index), origin: origin)
    }

    // MARK: Splits (iPad)

    /// Shows two or more pages side by side. They must share a section and Space.
    @discardableResult
    func makeSplit(_ ids: [UUID], origin: ChangeOrigin = .user) -> Node? {
        guard Set(ids).count == ids.count, !ids.contains(where: isPrivate) else { return nil }
        let panes = ids.compactMap(node)
        guard panes.count == ids.count, (2...Self.maxSplitPanes).contains(panes.count),
              panes.allSatisfy({ $0.isPage && $0.parentID == nil }),
              let first = panes.first, first.section != .favorite, first.spaceID != nil,
              panes.allSatisfy({ $0.section == first.section && $0.spaceID == first.spaceID && $0.profileID == first.profileID })
        else { return nil }
        let split = Node(id: UUID(), profileID: first.profileID, spaceID: first.spaceID,
                         section: first.section, kind: .split, parentID: nil, title: "Split",
                         url: nil, savedURL: nil, createdAt: Date(), lastActiveAt: Date(),
                         splitRatios: Array(repeating: 1.0 / Double(panes.count), count: panes.count),
                         focusedChild: first.id)
        // The split takes the first pane's slot among its siblings; the panes then
        // take their own slots in the requested order.
        guard let at = nodes.firstIndex(where: { $0.id == first.id }) else { return nil }
        nodes.insert(split, at: at)
        let slots = ids.compactMap { id in nodes.firstIndex { $0.id == id } }.sorted()
        let ordered = ids.compactMap { id in nodes.first { $0.id == id } }
        for (slot, var pane) in zip(slots, ordered) {
            pane.parentID = split.id
            nodes[slot] = pane
        }
        commit(.split, [split.id] + ids, origin)
        return split
    }

    /// Makes a page one more pane of a split (the last, or the first with `atStart`). It must share the split's section, Space and Profile, stand outside any
    /// folder or split, and the split must have room for it.
    @discardableResult
    func addToSplit(_ id: UUID, splitID: UUID, atStart: Bool = false, origin: ChangeOrigin = .user) -> Bool {
        guard !isPrivate(id), let split = node(splitID), split.kind == .split, let page = node(id), page.isPage, page.parentID == nil,
              page.section == split.section, page.spaceID == split.spaceID, page.profileID == split.profileID,
              panes(of: splitID).count < Self.maxSplitPanes else { return false }
        var moved = page
        moved.parentID = splitID
        replace(moved)
        place(id, Placement(section: split.section, spaceID: split.spaceID, parentID: splitID, index: atStart ? 0 : nil))
        if let index = nodes.firstIndex(where: { $0.id == splitID }) {
            let count = panes(of: splitID).count
            nodes[index].splitRatios = Array(repeating: 1.0 / Double(count), count: count)
        }
        commit(.split, [splitID, id], origin)
        return true
    }

    func dissolveSplit(_ splitID: UUID, origin: ChangeOrigin = .user) {
        guard let split = node(splitID), split.kind == .split else { return }
        liftPanes(of: split)
        commit(.unsplit, [splitID], origin)
    }

    func setSplitRatios(_ splitID: UUID, _ ratios: [Double]) {
        guard let index = nodes.firstIndex(where: { $0.id == splitID }), nodes[index].kind == .split,
              ratios.count == panes(of: splitID).count, ratios.allSatisfy({ $0 > 0.05 }) else { return }
        let total = ratios.reduce(0, +)
        nodes[index].splitRatios = ratios.map { $0 / total }
        commit(.split, [splitID], .user)
    }

    func focus(_ paneID: UUID) {
        guard let pane = node(paneID), let parent = pane.parentID,
              let index = nodes.firstIndex(where: { $0.id == parent }), nodes[index].kind == .split else { return }
        nodes[index].focusedChild = paneID
        revision += 1  // focus is device-local, never synced
        onChange?(ChangeRecord(kind: .split, ids: [parent], origin: .user))
    }

    /// Removes a split and puts its panes, in order, in the slot it occupied, inside the
    /// split's own folder (if any), so un-splitting does not move or lose them.
    private func liftPanes(of split: Node) {
        let panes = children(of: split.id)
        let slot = nodes.firstIndex { $0.id == split.id } ?? nodes.count
        let lifted = panes.map { pane -> Node in
            var copy = pane
            copy.parentID = split.parentID
            return copy
        }
        let doomed = Set(panes.map(\.id) + [split.id])
        let before = nodes[..<min(slot, nodes.count)].filter { !doomed.contains($0.id) }.count
        nodes.removeAll { doomed.contains($0.id) }
        nodes.insert(contentsOf: lifted, at: min(before, nodes.count))
    }

    private func collapseSplitIfNeeded(_ parentID: UUID) {
        guard let parent = node(parentID), parent.kind == .split else { return }
        let panes = children(of: parentID)
        if panes.count < 2 {
            liftPanes(of: parent)
        } else if panes.count != parent.splitRatios.count {
            if let index = nodes.firstIndex(where: { $0.id == parentID }) {
                nodes[index].splitRatios = Array(repeating: 1.0 / Double(panes.count), count: panes.count)
                if !panes.contains(where: { $0.id == nodes[index].focusedChild }) {
                    nodes[index].focusedChild = panes.first?.id
                }
            }
        }
    }

    // MARK: Spaces and Profiles

    @discardableResult
    func addSpace(named name: String, in profileID: UUID, themeID: String = "aurora",
                  symbol: String = "circle.fill", origin: ChangeOrigin = .user) -> Space? {
        guard profile(profileID) != nil else { return nil }
        let space = Space(id: UUID(), profileID: profileID, name: name, themeID: themeID, symbol: symbol)
        spaces.append(space)
        commit(.space, [space.id], origin)
        return space
    }

    /// Makes a Space the phone's own stand-in (see `Space.standIn`): kept out of what is sent. Nothing else changes, so it is not a change of the person's.
    func markStandIn(_ id: UUID) {
        guard let index = spaces.firstIndex(where: { $0.id == id }), !spaces[index].standIn else { return }
        spaces[index].standIn = true
    }

    func updateSpace(_ id: UUID, name: String? = nil, themeID: String? = nil, symbol: String? = nil,
                     origin: ChangeOrigin = .user) {
        guard let index = spaces.firstIndex(where: { $0.id == id }) else { return }
        let before = spaces[index]
        if let name { spaces[index].name = name }
        if let themeID { spaces[index].themeID = themeID }
        if let symbol { spaces[index].symbol = symbol }
        // Only a real change of name, look or icon makes a stand-in the person's own (Edit Space → Save with nothing changed does not)
        if origin == .user, spaces[index].name != before.name || spaces[index].themeID != before.themeID || spaces[index].symbol != before.symbol { spaces[index].standIn = false }
        commit(.space, [id], origin)
    }

    /// Deleting a Space deletes its pins and tabs. The last Space of a Profile stays.
    @discardableResult
    /// Not offered on the phone: Spaces are deleted on the desktop only (owner, 2026-11-25). Kept for the model's own rules and tests.
    func deleteSpace(_ id: UUID, origin: ChangeOrigin = .user) -> Bool {
        guard let space = space(id), spaces(in: space.profileID).count > 1 else { return false }
        nodes.removeAll { $0.spaceID == id }
        archive.removeAll { $0.spaceID == id }
        spaces.removeAll { $0.id == id }
        if lastSpaceID == id { lastSpaceID = spaces.first?.id }
        commit(.space, [id], origin)
        return true
    }

    @discardableResult
    func addProfile(named name: String, origin: ChangeOrigin = .user) -> Profile {
        let profile = Profile(id: UUID(), name: name)
        profiles.append(profile)
        // A Profile always has a Space to land in.
        let space = Space(id: UUID(), profileID: profile.id, name: Self.neutralSpaceName,
                          themeID: SpaceTheme.all[profiles.count % SpaceTheme.all.count].id,
                          symbol: Self.neutralSpaceSymbol)
        spaces.append(space)
        commit(.profile, [profile.id, space.id], origin)
        return profile
    }

    func renameProfile(_ id: UUID, to name: String, origin: ChangeOrigin = .user) {
        guard let index = profiles.firstIndex(where: { $0.id == id }) else { return }
        profiles[index].name = name
        commit(.profile, [id], origin)
    }

    /// Removes a Profile and everything in it. The caller wipes its website data.
    @discardableResult
    func deleteProfile(_ id: UUID, origin: ChangeOrigin = .user) -> Bool {
        guard profile(id) != nil, profiles.count > 1 else { return false }
        let spaceIDs = Set(spaces(in: id).map(\.id))
        nodes.removeAll { $0.profileID == id }
        archive.removeAll { spaceIDs.contains($0.spaceID) }
        spaces.removeAll { $0.profileID == id }
        profiles.removeAll { $0.id == id }
        if let last = lastSpaceID, spaceIDs.contains(last) { lastSpaceID = spaces.first?.id }
        commit(.profile, [id], origin)
        return true
    }

    // MARK: Plumbing

    func isFolder(_ id: UUID, in spaceID: UUID) -> Bool {
        guard let folder = node(id) else { return false }
        return folder.kind == .folder && folder.spaceID == spaceID
    }

    private func replace(_ node: Node) {
        if let index = nodes.firstIndex(where: { $0.id == node.id }) { nodes[index] = node }
    }

    /// Puts an already-updated node at the right place in `nodes`. Only the
    /// relative order of siblings matters, so a node need not sit next to its parent.
    private func place(_ id: UUID, _ placement: Placement) {
        guard let from = nodes.firstIndex(where: { $0.id == id }) else { return }
        let node = nodes.remove(at: from)
        let group = nodes.enumerated().filter { _, other in
            other.section == placement.section && other.parentID == placement.parentID
                && (placement.section == .favorite
                    ? other.profileID == node.profileID
                    : other.spaceID == placement.spaceID)
        }
        let target: Int
        if let index = placement.index, index >= 0, index < group.count {
            target = group[index].offset
        } else if let last = group.last {
            target = last.offset + 1
        } else {
            target = nodes.count
        }
        nodes.insert(node, at: min(target, nodes.count))
    }

    private func insert(_ node: Node, atSiblingIndex index: Int?) {
        nodes.append(node)
        place(node.id, Placement(section: node.section, spaceID: node.spaceID,
                                 parentID: node.parentID, index: index))
    }

    /// When a folder moves Space or Profile, its contents follow.
    /// When a container moves Space or Profile, everything inside it follows: folders,
    /// splits and their panes, to any depth.
    private func cascadeContainer(of rootID: UUID, from root: Node) {
        var queue = [(rootID, root)]
        var seen: Set<UUID> = [rootID]
        while let (containerID, container) = queue.popLast() {
            for child in children(of: containerID) where seen.insert(child.id).inserted {
                guard let index = nodes.firstIndex(where: { $0.id == child.id }) else { continue }
                nodes[index].spaceID = container.spaceID
                nodes[index].profileID = container.profileID
                nodes[index].section = container.section
                if child.kind != .page { queue.append((child.id, nodes[index])) }
            }
        }
    }

    /// The pages inside a folder or split, to any depth.
    private func descendantPages(of rootID: UUID) -> [UUID] {
        var found: [UUID] = []
        var queue = [rootID]
        var seen: Set<UUID> = [rootID]
        while let containerID = queue.popLast() {
            for child in children(of: containerID) where seen.insert(child.id).inserted {
                if child.kind == .page { found.append(child.id) } else { queue.append(child.id) }
            }
        }
        return found
    }

    private func commit(_ kind: ChangeRecord.Kind, _ ids: [UUID], _ origin: ChangeOrigin,
                        changedProfile: [UUID] = [], changedPinned: [UUID] = []) {
        revision += 1
        // A stand-in Space becomes a Space of the Profile once a pin or a folder is in it (it is then sent, and stays so).
        for index in spaces.indices where spaces[index].standIn {
            let id = spaces[index].id
            if nodes.contains(where: { $0.spaceID == id && $0.section == .pinned }) { spaces[index].standIn = false }
        }
        // (a Profile that went, here or by sync, takes its private tabs with it)
        if privateTabs.contains(where: { profile($0.profileID) == nil }) {
            privateTabs.removeAll { profile($0.profileID) == nil }
            onPrivateTabsRemoved?()
            onPrivateTabsChanged?()
        }
        // A pin from the Share sheet is its own command with its own id (SPEC 6.6a): remember that where it survives a restart, in the same
        // generation as the pin itself.
        if origin == .share, kind == .add { syncCheckpoint.shareIDs.formUnion(ids.map(\.uuidString)) }
        onChange?(ChangeRecord(kind: kind, ids: ids, origin: origin, changedProfile: changedProfile, changedPinned: changedPinned))
    }
}

// MARK: Sync (#65): the Profiles, Spaces, folders and pins the desktop shares

/// What the sync bridge sees of the tab model: the synced part as a tree, and the ids of pages the tab model has that the tree does not show
/// (the panes of a split, a pin whose address the wire cannot carry). Those are the phone's to keep: they are never sent as deleted.
struct SyncProjection {
    var tree: SyncedTree
    var retained: Set<String>
}

extension TabStore {
    /// Changes the checkpoint (the agreement with the Hub). It is saved with the model.
    func updateSyncCheckpoint(_ change: (inout SyncCheckpoint) -> Void) {
        var copy = syncCheckpoint
        change(&copy)
        guard copy != syncCheckpoint else { return }
        syncCheckpoint = copy
        onCheckpointChange?()
    }

    /// A different core database: this phone disconnected and paired again. With the **same vault** what was agreed with it is still true (the Hub's
    /// state goes on from where this phone saw it), so the agreement (as the Hub itself last confirmed it: what only the old core database's outbox held is still to be sent), the id map and what the phone kept stay, and what the desktop did meanwhile
    /// (a pin trashed, a pin renamed) arrives as the desktop's changes. With **another vault** nothing the old Hub knew is taken for something this
    /// one deleted: the agreement starts over. What the Share sheet queued survives either way: those pins are still to be sent.
    func resetSyncCheckpoint(session: String, vault: String, hasCopy: (SnapshotCapture) -> Bool = { _ in true }) {
        updateSyncCheckpoint { checkpoint in
            if checkpoint.vault == vault { checkpoint.session = session; checkpoint.baseline = checkpoint.confirmed; return }
            checkpoint = SyncCheckpoint(session: session, vault: vault, shareIDs: checkpoint.shareIDs)
        }
        // A snapshot the old Hub had names a file the new one does not: it is the phone's own again (kept, and published as its own when the phone does that),
        // never taken for one the new Hub already has. One this phone has no copy of (never opened here) has nothing to keep or to send: it is a plain pin again.
        for index in nodes.indices {
            guard var capture = nodes[index].capture, let remote = capture.remote, remote.onHub, remote.vault != vault else { continue }
            if hasCopy(capture) {
                capture.remote?.onHub = false
                nodes[index].capture = capture
            } else {
                nodes[index].capture = nil
            }
            commit(.rename, [nodes[index].id], .sync)
        }
        // (an archived one comes back as a tab one day: it must not come back saying the new Hub has it)
        for index in archive.indices {
            guard var capture = archive[index].capture, let remote = capture.remote, remote.onHub, remote.vault != vault else { continue }
            if hasCopy(capture) { capture.remote?.onHub = false; archive[index].capture = capture } else { archive[index].capture = nil }
        }
    }

    /// The part of the model that is synced, as the wire sees it (see `SyncedTree`).
    func syncedTree(map: inout SyncIDMap) -> SyncedTree { syncedProjection(map: &map).tree }

    /// The synced part of the model as a tree: Profiles, Spaces, folders and pins, with Favorites. Today tabs and splits are not in it; the pages
    /// inside a split, and pins the wire cannot carry, are reported as `retained`.
    func syncedProjection(map: inout SyncIDMap) -> SyncProjection {
        var tree = SyncedTree()
        var retained = Set<String>()
        func clip(_ text: String?, _ limit: Int) -> String? {
            guard var text, !text.isEmpty else { return nil }
            while text.utf8.count > limit { text.removeLast() }
            return text
        }
        func entityName(_ text: String) -> String { clip(text, 256) ?? "Untitled" }
        func addPage(_ node: Node, parentSync: String) {
            // A Snapshot whose file the Hub does not have yet is the phone's own: not even its pin is sent until the file is there (SPEC 6.9: the file goes
            // up first, then the pin that names it).
            if let capture = node.capture, !publishes(capture) { retained.insert(map.sync(for: node.id)); return }
            guard let url = node.savedURL ?? node.url, PinAddress.permitsSaving(url),
                  ["http", "https"].contains(url.scheme?.lowercased() ?? ""), url.absoluteString.utf8.count <= 8192 else {
                retained.insert(map.sync(for: node.id))
                return
            }
            // A pin's snooze travels with it (SPEC 6.1); a Favorite has none.
            let snooze = node.section == .pinned ? node.snoozeUntil.flatMap { Snooze.isKeepable($0) ? $0 : nil }.map { Int64(($0.timeIntervalSince1970 * 1000).rounded()) } : nil
            let capture = node.capture.flatMap { held in
                held.remote.flatMap { publishes(held) ? SyncedCapture(hash: $0.hash, bytes: $0.bytes, key: $0.key, capturedAt: $0.capturedAtMS, mode: held.mode.rawValue) : nil }
            }
            tree.add(SyncedEntity(id: map.sync(for: node.id), kind: .pin, parent: parentSync, url: url.absoluteString, title: clip(node.wireTitle, 2048),
                                  snooze: snooze, capture: capture))
        }
        for profile in profiles {
            tree.add(SyncedEntity(id: map.sync(for: profile.id), kind: .profile, parent: "root", name: entityName(profile.name)))
        }
        func visit(_ parent: Node?, spaceID: UUID, parentSync: String) {
            let level = parent.map { children(of: $0.id) } ?? pinned(in: spaceID)
            for node in level {
                switch node.kind {
                case .folder:
                    tree.add(SyncedEntity(id: map.sync(for: node.id), kind: .folder, parent: parentSync, name: entityName(node.displayTitle)))
                    visit(node, spaceID: spaceID, parentSync: map.sync(for: node.id))
                case .page: addPage(node, parentSync: parentSync)
                case .split:
                    for pane in children(of: node.id) where pane.kind == .page { retained.insert(map.sync(for: pane.id)) }
                }
            }
        }
        for profile in profiles {
            let profileSync = map.sync(for: profile.id)
            for space in spaces(in: profile.id) where !space.standIn {     // (a stand-in Space is the phone's own: never on the Hub)
                let spaceSync = map.sync(for: space.id)
                // an icon or theme the phone shows only as a fallback is sent as the Hub has it (maybe none), not as the fallback
                func shown(_ table: [String: SyncCheckpoint.ShadowValue], _ local: String) -> String? {
                    if let shadow = table[spaceSync], shadow.local == local { return shadow.wire }
                    return clip(local, 64)
                }
                tree.add(SyncedEntity(id: spaceSync, kind: .space, parent: profileSync, name: entityName(space.name),
                                      icon: shown(syncCheckpoint.shadowIcons, space.symbol), theme: shown(syncCheckpoint.shadowThemes, space.themeID)))
                visit(nil, spaceID: space.id, parentSync: spaceSync)
            }
            for node in favorites(in: profile.id) where node.kind == .page { addPage(node, parentSync: "fav:\(profileSync)") }
        }
        return SyncProjection(tree: tree, retained: retained)
    }

    /// Makes the synced part of the model equal to `tree`, the Hub's (and this phone's own pending) state. Only what the desktop shares is
    /// touched: Today tabs, splits and the pages inside them stay, and so does anything the phone made that is not in `tree` yet.
    /// - `removed`: ids the Hub no longer has anywhere the phone shows (gone, in the Trash or Archive, or unpinned): they are deleted here. A
    ///   Profile or Space with open or archived pages in it is kept (see `orphans`), and so is a Today tab, so no open page is lost.
    /// - `suppress`: ids the person deleted here whose deletion the Hub has not accepted: they are not brought back meanwhile.
    /// - `adopt`: ids of what the phone made and has not sent. If what holds one is gone, it moves up to what survives instead of going too.
    /// - `orphans`: Profiles and Spaces the Hub removed that this phone still keeps for the pages in them; they go once those are gone.
    /// - `captureCutoff`: "Delete all snapshots" (`snapshots.deleteBefore`, SPEC 6.9), in milliseconds: a snapshot taken before it is no longer one, whatever the
    ///   tree still says, and one that is only this phone's own and older goes with it. A snapshot taken after it stays.
    /// Returns whether anything changed.
    @discardableResult
    func applySyncedTree(_ tree: SyncedTree, map: inout SyncIDMap, vault: String, removed: Set<String>, suppress: Set<String> = [], adopt: Set<String> = [],
                         orphans: Set<String> = [], captureCutoff: Int64? = nil) -> Bool {
        let removedLocal = Set(removed.compactMap { map.toLocal[$0] })
        // A Snapshot the Hub does not have yet is the phone's own, so it is always the phone's to keep: it moves up to what survives when what holds it is gone.
        let adoptLocal = Set(adopt.compactMap { map.toLocal[$0] }).union(nodes.lazy.filter { [self] node in node.capture.map { !publishes($0) } ?? false }.map(\.id))
        let orphanLocal = Set(orphans.compactMap { map.toLocal[$0] })
        let oldProfiles = profiles, oldSpaces = spaces, oldNodes = nodes
        let oldByID = Dictionary(oldNodes.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        let oldSiblingIndex = Self.siblingIndex(oldNodes)
        // anything of the person's keeps a Profile or Space the Hub removed: open and archived pages, and pins and folders put or kept there
        func hasPages(profile id: UUID) -> Bool {
            oldNodes.contains { $0.profileID == id } || archive.contains { entry in oldSpaces.contains { $0.id == entry.spaceID && $0.profileID == id } }
        }
        func hasPages(space id: UUID) -> Bool {
            oldNodes.contains { $0.spaceID == id } || archive.contains { $0.spaceID == id }
        }

        // Profiles: the Hub's, in its order, then any the phone made that are not in the tree. A held or suppressed one is left as it is.
        var newProfiles: [Profile] = []
        for entity in tree.children(of: "root") where entity.kind == .profile {
            let id = map.local(for: entity.id, vault: vault)
            guard !newProfiles.contains(where: { $0.id == id }) else { continue }
            let old = oldProfiles.first { $0.id == id }
            if suppress.contains(entity.id) { continue }
            newProfiles.append(Profile(id: id, name: entity.name ?? old?.name ?? "Profile", icon: entity.icon))   // the desktop's; the phone never edits it
        }
        for profile in oldProfiles where !newProfiles.contains(where: { $0.id == profile.id }) {
            let keepsPages = hasPages(profile: profile.id)
            if removedLocal.contains(profile.id) || orphanLocal.contains(profile.id) { if keepsPages { newProfiles.append(profile) } }
            else { newProfiles.append(profile) }
        }
        // the phone never has no Profile: when the Hub took them all, the first one stays, kept for whatever the person still has in it
        if newProfiles.isEmpty, let first = oldProfiles.first { newProfiles.append(first) }
        guard !newProfiles.isEmpty else { return false }
        let profileIDs = Set(newProfiles.map(\.id))

        // Spaces. A Space the Hub moved to another Profile is added by that Profile, once.
        var newSpaces: [Space] = []
        for profile in newProfiles {
            let profileSync = map.sync(for: profile.id)
            for entity in tree.children(of: profileSync) where entity.kind == .space {
                let id = map.local(for: entity.id, vault: vault)
                guard !newSpaces.contains(where: { $0.id == id }) else { continue }
                if suppress.contains(entity.id) { continue }
                let old = oldSpaces.first { $0.id == id }
                let knownTheme = entity.theme.flatMap { t in SpaceTheme.all.contains { $0.id == t } ? t : nil }
                let theme = knownTheme ?? old?.themeID ?? Self.starterSpaceTheme
                let symbol = entity.icon ?? old?.symbol ?? "circle.fill"
                // what the Hub has and the phone shows differently is remembered, so the phone's version is not sent back as the person's choice
                if entity.theme != nil && knownTheme != nil { syncCheckpoint.shadowThemes[entity.id] = nil } else { syncCheckpoint.shadowThemes[entity.id] = .init(wire: entity.theme, local: theme) }
                if entity.icon != nil { syncCheckpoint.shadowIcons[entity.id] = nil } else { syncCheckpoint.shadowIcons[entity.id] = .init(wire: nil, local: symbol) }
                newSpaces.append(Space(id: id, profileID: profile.id, name: entity.name ?? old?.name ?? "Space", themeID: theme, symbol: symbol))
            }
            let hubHasSpaces = newSpaces.contains { $0.profileID == profile.id }
            for space in oldSpaces where space.profileID == profile.id && !newSpaces.contains(where: { $0.id == space.id }) {
                if space.standIn && hubHasSpaces && !hasPages(space: space.id) { continue }     // the Hub has Spaces for the Profile now: the stand-in goes
                if let known = map.knownSync(for: space.id), tree.entities[known] != nil { continue }     // the Hub's, under another Profile
                if removedLocal.contains(space.id) || orphanLocal.contains(space.id) { if hasPages(space: space.id) { newSpaces.append(space) } }
                else { newSpaces.append(space) }
            }
            // A Profile the Hub shows with no Space (its last one was deleted on the desktop) has none on the Hub, and stays so there. The phone still needs a place to open pages in it, so it keeps a stand-in
            // Space of its own: never sent (`syncedProjection` leaves it out until the person makes it theirs), and dropped when the Hub has Spaces for the Profile and it holds nothing.
            if !newSpaces.contains(where: { $0.profileID == profile.id }) {
                newSpaces.append(Space(id: UUID(), profileID: profile.id, name: Self.neutralSpaceName, themeID: Self.starterSpaceTheme, symbol: Self.neutralSpaceSymbol, standIn: true))
            }
        }
        let spaceIDs = Set(newSpaces.map(\.id))
        let spaceProfile = Dictionary(newSpaces.map { ($0.id, $0.profileID) }, uniquingKeysWith: { first, _ in first })

        // Folders and pins the desktop shares, in order, with the phone's own details kept.
        var desired: [Node] = []
        func addItems(parentSync: String, profileID: UUID, spaceID: UUID?, parentLocal: UUID?, section: NodeSection) {
            for entity in tree.children(of: parentSync) where entity.kind == .folder || entity.kind == .pin {
                if suppress.contains(entity.id) { continue }
                let id = map.local(for: entity.id, vault: vault)
                // a pane of a split on this phone stays in its split (splits are the phone's own); it takes the Hub's values when it is out of it
                if let existing = oldByID[id], let holder = existing.parentID, oldByID[holder]?.kind == .split { continue }
                var node = oldByID[id] ?? Node(id: id, profileID: profileID, spaceID: spaceID, section: section, kind: entity.kind == .folder ? .folder : .page,
                                                parentID: parentLocal, title: "", url: nil, savedURL: nil, createdAt: Date(), lastActiveAt: Date())
                // A node that already exists keeps its kind; one that changed type is not carried over.
                guard node.kind == (entity.kind == .folder ? .folder : .page), node.section != .today || oldByID[id] == nil else { continue }
                if node.profileID != profileID { node.keepsPlacedCard = nil }
                node.profileID = profileID; node.spaceID = spaceID; node.section = section; node.parentID = parentLocal
                // The Hub's name is the name unless it is what this phone already sends: the person's own label (and the page's own title beneath
                // it) is kept when the Hub has only confirmed it.
                if entity.kind == .folder {
                    if let name = entity.name, name != node.displayTitle { node.title = name; node.userTitle = nil }
                } else {
                    let hubTitle = entity.title ?? ""
                    let ownName = node.userTitle.flatMap { $0.isEmpty ? nil : $0 }
                    if node.wireTitle != hubTitle { node.title = hubTitle; node.userTitle = nil }
                    // The Hub's title is what the pin is called without a name of the person's own. When the Hub only confirms that name, the page's
                    // own title beneath it is left alone (so removing the name gives the page's title back); an empty title is remembered only for a pin the Hub made (a pin made here before its page had a title has none yet).
                    if ownName == nil || ownName != hubTitle, !hubTitle.isEmpty || node.savedTitle != nil || oldByID[id] == nil { node.savedTitle = hubTitle }
                    if let url = entity.url.flatMap(URL.init(string:)) {
                        if node.url == nil || node.url == node.savedURL { node.url = url }   // a pin that has not navigated follows its saved address
                        node.savedURL = url
                    }
                    // The Hub's snooze is the pin's (set, changed or woken on either side); a Favorite does not snooze.
                    node.snoozeUntil = section == .pinned ? entity.snooze.map { Date(timeIntervalSince1970: Double($0) / 1000) } : nil
                    // The Hub's snapshot is the pin's: the same file keeps its copy here, another is a new one, and none makes it a plain pin again.
                    node.capture = Self.capture(of: entity, held: node.capture, vault: vault, cutoff: captureCutoff, site: entity.url.flatMap(URL.init(string:))?.host(percentEncoded: false))
                }
                desired.append(node)
                if entity.kind == .folder { addItems(parentSync: entity.id, profileID: profileID, spaceID: spaceID, parentLocal: id, section: section) }
            }
        }
        for profile in newProfiles {
            let profileSync = map.sync(for: profile.id)
            addItems(parentSync: "fav:\(profileSync)", profileID: profile.id, spaceID: nil, parentLocal: nil, section: .favorite)
            for space in newSpaces where space.profileID == profile.id {
                addItems(parentSync: map.sync(for: space.id), profileID: profile.id, spaceID: space.id, parentLocal: nil, section: .pinned)
            }
        }
        let desiredIDs = Set(desired.map(\.id))

        // The nodes that stay: what the desktop does not share (Today, splits and their panes), what the phone made and the tree does not have yet,
        // and everything of the old model that was not removed. A node in a removed Space or Profile goes with it; one whose Space moved to another
        // Profile goes along.
        var result: [Node] = []
        for var old in oldNodes {
            if let spaceID = old.spaceID {
                guard let owner = spaceProfile[spaceID] else { continue }
                old.profileID = owner
            } else if !profileIDs.contains(old.profileID) { continue }
            if desiredIDs.contains(old.id) { continue }
            if removedLocal.contains(old.id) && old.section != .today { continue }
            // "Delete all snapshots": one only this phone has, taken before the request, goes with the others; one the Hub had (on a page the tree does not
            // show here: in a split, set aside) is no snapshot any more
            if let cutoff = captureCutoff, let capture = old.capture, Self.takenMilliseconds(capture) < cutoff {
                if !capture.isOnHub { continue }
                old.capture = nil
            }
            result.append(old)
        }
        // What the phone made and has not sent, inside something that is gone (a folder the desktop trashed): it moves up to what is left.
        let surviving = Set(result.map(\.id)).union(desiredIDs)
        func nearestSurviving(from start: UUID?) -> UUID? {
            var current = start
            for _ in 0..<64 {
                guard let id = current else { return nil }
                if surviving.contains(id) { return id }
                current = oldByID[id]?.parentID
            }
            return nil
        }
        for index in result.indices {
            guard let parent = result[index].parentID, !surviving.contains(parent), adoptLocal.contains(result[index].id) else { continue }
            result[index].parentID = nearestSurviving(from: parent)
        }
        // A Snapshot only this phone has, in a folder the desktop moved to another Space or Profile, goes along with it (the desktop never saw the Snapshot, so it did not move it).
        let holders = Dictionary(desired.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        let keptByParent = Dictionary(result.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        for index in result.indices where result[index].capture.map({ !publishes($0) }) ?? false {
            // up through folders the phone made (and the desktop has not seen) to the first one the desktop's tree holds
            var at = result[index].parentID
            var holder: Node?
            var chain: [UUID] = [result[index].id]
            for _ in 0..<32 {
                guard let id = at else { break }
                if let found = holders[id] { holder = found; break }
                chain.append(id)
                at = keptByParent[id]?.parentID
            }
            guard let holder else { continue }
            // the Snapshot and the folders the phone made between it and the desktop's folder move together
            for member in chain {
                guard let position = result.firstIndex(where: { $0.id == member }) else { continue }
                result[position].spaceID = holder.spaceID
                result[position].profileID = holder.profileID
                result[position].section = holder.section
            }
        }
        // Drop what lost its parent (a folder removed with its contents).
        result.removeAll { node in node.parentID.map { !surviving.contains($0) } ?? false }
        // Keep each sibling group where it was in the array: the same slots, filled in the desired order.
        let oldPosition = Dictionary(oldNodes.enumerated().map { ($0.element.id, $0.offset) }, uniquingKeysWith: { first, _ in first })
        let desiredByID = Dictionary(desired.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        let keptByID = Dictionary(result.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        var merged: [Node] = []
        for old in oldNodes {
            if let node = desiredByID[old.id] { merged.append(node) } else if let node = keptByID[old.id] { merged.append(node) }
        }
        for node in desired where oldPosition[node.id] == nil { merged.append(node) }
        struct Group: Hashable { var section: NodeSection; var owner: UUID?; var parent: UUID? }
        func group(_ n: Node) -> Group { Group(section: n.section, owner: n.section == .favorite ? n.profileID : n.spaceID, parent: n.parentID) }
        var slots: [Group: [Int]] = [:]
        for (index, node) in merged.enumerated() where desiredIDs.contains(node.id) { slots[group(node), default: []].append(index) }
        let byGroup = Dictionary(grouping: desired, by: group)
        for (key, nodesInGroup) in byGroup {
            let indices = slots[key] ?? []
            for (slot, node) in zip(indices, nodesInGroup) { merged[slot] = node }
        }

        let newArchive = archive.filter { spaceIDs.contains($0.spaceID) }.compactMap { entry -> ArchivedTab? in
            // an archived snapshot is a snapshot too: taken before "Delete all snapshots" it goes (one only this phone has) or is a plain page again
            guard let cutoff = captureCutoff, let capture = entry.capture, Self.takenMilliseconds(capture) < cutoff else { return entry }
            if !capture.isOnHub { return nil }
            var plain = entry
            plain.capture = nil
            return plain
        }
        guard newProfiles != oldProfiles || newSpaces != oldSpaces || merged != oldNodes || newArchive != archive else { return false }
        var snapshot = ModelSnapshot(profiles: newProfiles, spaces: newSpaces, nodes: merged, archive: newArchive, lastSpaceID: lastSpaceID)
        guard let repaired = snapshot.repaired() else { return false }
        snapshot = repaired
        let added = Set(snapshot.nodes.map(\.id)).subtracting(oldNodes.map(\.id))
        let gone = Set(oldNodes.map(\.id)).subtracting(snapshot.nodes.map(\.id))
        let spaceChanged = snapshot.spaces != oldSpaces
        let profileChanged = snapshot.profiles != oldProfiles
        profiles = snapshot.profiles; spaces = snapshot.spaces; nodes = snapshot.nodes; archive = snapshot.archive
        lastSpaceID = snapshot.lastSpaceID
        // A split that lost a pane (the desktop removed it) is no longer a split of two or more: it opens up the way it does when a pane is closed here.
        for split in nodes where split.kind == .split { collapseSplitIfNeeded(split.id) }
        // What changed, said the way the person's own changes are, so extensions and the views hear of it.
        let newByID = Dictionary(nodes.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        let newSiblingIndex = Self.siblingIndex(nodes)
        let renavigated = newByID.compactMap { id, node in
            oldByID[id].flatMap { $0.title != node.title || $0.url != node.url || $0.userTitle != node.userTitle || $0.capture?.id != node.capture?.id ? id : nil }
        }
        let moved = newByID.keys.filter { id in
            guard let before = oldByID[id], let node = newByID[id] else { return false }
            return before.parentID != node.parentID || before.section != node.section || before.spaceID != node.spaceID || oldSiblingIndex[id] != newSiblingIndex[id]
        }
        let removedNow = Set(oldNodes.map(\.id)).subtracting(nodes.map(\.id))
        if !removedNow.isEmpty { commit(.remove, Array(removedNow), .sync) }
        if !added.isEmpty { commit(.add, Array(added), .sync) }
        if !moved.isEmpty { commit(.move, moved, .sync) }
        if !renavigated.isEmpty { commit(.navigate, renavigated, .sync) }
        if profileChanged { commit(.profile, snapshot.profiles.map(\.id), .sync) }
        else if spaceChanged { commit(.space, snapshot.spaces.map(\.id), .sync) }
        else if removedNow.isEmpty && added.isEmpty && moved.isEmpty && renavigated.isEmpty { commit(.rename, desired.map(\.id), .sync) }
        _ = gone
        return true
    }

    static func milliseconds(_ date: Date) -> Int64 { Int64((date.timeIntervalSince1970 * 1000).rounded()) }

    /// When a snapshot was taken, as the wire counts it: exactly, when the Hub knows it.
    static func takenMilliseconds(_ capture: SnapshotCapture) -> Int64 { capture.remote?.capturedAtMS ?? milliseconds(capture.capturedAt) }

    /// The snapshot a synced pin carries here. The same file (hash and key) keeps the copy this phone already has; another file is a new snapshot (its own file
    /// name, so the old copy is pruned); no capture on the Hub makes it a plain pin again, unless what the phone has is its own and not yet on the Hub. A
    /// capture taken before `cutoff` (Delete all snapshots) is none.
    static func capture(of entity: SyncedEntity, held: SnapshotCapture?, vault: String, cutoff: Int64?, site: String?) -> SnapshotCapture? {
        guard let wire = entity.capture, cutoff.map({ wire.capturedAt >= $0 }) ?? true else { return held.flatMap { $0.isOnHub ? nil : $0 } }
        let remote = SnapshotCapture.Remote(hash: wire.hash, bytes: wire.bytes, key: wire.key, vault: vault, capturedAtMS: wire.capturedAt, onHub: true)
        if var kept = held, let have = kept.remote, have.hash == wire.hash, have.key == wire.key {
            kept.remote = remote
            return kept
        }
        return SnapshotCapture(id: UUID(), capturedAt: Date(timeIntervalSince1970: Double(wire.capturedAt) / 1000), mode: SnapshotCapture.Mode(rawValue: wire.mode) ?? .page,
                               bytes: wire.bytes, site: site ?? "", remote: remote)
    }

    /// Where each node sits among the others of its group (Space and section, or folder, or split), for noticing that something moved.
    private static func siblingIndex(_ nodes: [Node]) -> [UUID: Int] {
        struct Group: Hashable { var section: NodeSection; var owner: UUID?; var parent: UUID? }
        var counts: [Group: Int] = [:]
        var result: [UUID: Int] = [:]
        for node in nodes {
            let group = Group(section: node.section, owner: node.section == .favorite ? node.profileID : node.spaceID, parent: node.parentID)
            result[node.id] = counts[group, default: 0]
            counts[group, default: 0] += 1
        }
        return result
    }
}

/// How many reachable folders a Space has, and how many of those sit inside each folder (the folder included). `MoveToFolder.isOffered` compares the two
/// instead of building the panel's list on every row.
private struct FolderCensus {
    var total: Int = 0
    var subtree: [UUID: Int] = [:]
}

extension TabStore {
    /// Slots in `nodes`, in the order they were recorded (the array's order).
    private func nodes(at indexes: [Int]) -> [Node] {
        indexes.compactMap { index in
            guard nodes.indices.contains(index) else { return nil }
            return nodes[index]
        }
    }

    private func ensureNodeIndexes() {
        if nodeIndexesDirty { rebuildNodeIndexes() } else { _ = nodes.count }
    }

    /// First id wins, as `nodes.first` did. Children keep every slot, in array order, which is the sidebar's order.
    private func rebuildNodeIndexes() {
        var byID: [UUID: Int] = [:]
        byID.reserveCapacity(nodes.count)
        var byParent: [UUID: [Int]] = [:]
        var pinned: [UUID: [Int]] = [:]
        var today: [UUID: [Int]] = [:]
        var favorites: [UUID: [Int]] = [:]
        for (index, node) in nodes.enumerated() {
            if byID[node.id] == nil { byID[node.id] = index }
            if let parent = node.parentID {
                byParent[parent, default: []].append(index)
            } else {
                switch node.section {
                case .pinned:
                    if let space = node.spaceID { pinned[space, default: []].append(index) }
                case .today:
                    if let space = node.spaceID { today[space, default: []].append(index) }
                case .favorite:
                    favorites[node.profileID, default: []].append(index)
                }
            }
        }
        nodeByID = byID
        childrenByParent = byParent
        pinnedBySpace = pinned
        todayBySpace = today
        favoritesByProfile = favorites
        nodeIndexesDirty = false
    }

    private func ensurePrivateIndex() {
        if privateIndexDirty {
            var byID: [UUID: Int] = [:]
            var ids = Set<UUID>()
            ids.reserveCapacity(privateTabs.count)
            byID.reserveCapacity(privateTabs.count)
            for (index, tab) in privateTabs.enumerated() where ids.insert(tab.id).inserted {
                byID[tab.id] = index
            }
            privateByID = byID
            privateIDs = ids
            privateIndexDirty = false
        } else {
            _ = privateTabs.count
        }
    }

    /// Built at most once per Space until `nodes` changes. Reading `nodes` keeps a sidebar row subscribed to the library.
    private func folderCensus(in spaceID: UUID) -> FolderCensus {
        if folderCensusDirty {
            folderCensusDirty = false
            folderCensusBySpace.removeAll(keepingCapacity: true)
        }
        _ = nodes.count
        if let cached = folderCensusBySpace[spaceID] { return cached }
        let built = makeFolderCensus(in: spaceID)
        folderCensusBySpace[spaceID] = built
        return built
    }

    /// The same walk as `MoveToFolder.folders(in:store:moving: nil)`: top-level pins, then each folder's children, stopping at `MoveToFolder.maxDepth`.
    private func makeFolderCensus(in spaceID: UUID) -> FolderCensus {
        var subtree: [UUID: Int] = [:]
        var seen: Set<UUID> = []
        func visit(_ parent: UUID?, depth: Int) -> Int {
            guard depth <= MoveToFolder.maxDepth else { return 0 }
            let level = parent.map { children(of: $0) } ?? pinned(in: spaceID)
            var count = 0
            for node in level where node.kind == .folder && seen.insert(node.id).inserted {
                let inside = 1 + visit(node.id, depth: depth + 1)
                subtree[node.id] = inside
                count += inside
            }
            return count
        }
        return FolderCensus(total: visit(nil, depth: 0), subtree: subtree)
    }
}
