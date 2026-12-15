import Foundation

/// A Profile is an isolated browsing identity: its own cookies and site data.
/// Identity is the UUID, never the name (plan.json syncScope).
struct Profile: Codable, Identifiable, Equatable, Hashable, Sendable {
    var id: UUID
    var name: String
    /// The Profile's emoji, as the desktop has it (shown, never edited or sent by the phone). Absent in files older builds wrote.
    var icon: String? = nil
}

/// A Space groups pinned items and Today tabs and belongs to exactly one Profile.
struct Space: Codable, Identifiable, Equatable, Hashable, Sendable {
    var id: UUID
    var profileID: UUID
    var name: String
    /// Key into `SpaceTheme.all` (design/tokens.json spaces).
    var themeID: String
    /// SF Symbol or emoji shown beside the name.
    var symbol: String
    /// A Space the phone makes up so that a Profile the Hub shows with no Space still has a place to open pages. It is not on the Hub and is never
    /// sent: it becomes a Space of the Profile (this flag goes) when the person renames it or puts a pin or a folder in it.
    var standIn: Bool = false
}

extension Space {
    // (spelled out so that a file written before `standIn` existed still reads)
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        self.init(id: try c.decode(UUID.self, forKey: .id), profileID: try c.decode(UUID.self, forKey: .profileID), name: try c.decode(String.self, forKey: .name),
                  themeID: try c.decode(String.self, forKey: .themeID), symbol: try c.decode(String.self, forKey: .symbol),
                  standIn: try c.decodeIfPresent(Bool.self, forKey: .standIn) ?? false)
    }
}

enum NodeSection: String, Codable, Sendable {
    /// Row of icons shared by every Space of a Profile.
    case favorite
    /// Saved items, optionally inside folders. They keep their saved URL.
    case pinned
    /// Open tabs. Closing a Today tab archives it.
    case today
}

enum NodeKind: String, Codable, Sendable {
    case page
    case folder
    /// Two or more pages shown side by side (iPad). Children point at it as parent.
    case split
}

/// One row of the sidebar tree. Order among siblings is the order in
/// `TabStore.nodes`, so a reorder is a single array move.
struct Node: Codable, Identifiable, Equatable, Hashable, Sendable {
    var id: UUID
    var profileID: UUID
    /// `nil` only for favorites, which belong to the Profile.
    var spaceID: UUID?
    var section: NodeSection
    var kind: NodeKind
    /// Folder or split that contains this node.
    var parentID: UUID?
    var title: String
    /// A name the person gave this page. Wins over the page's own title and survives navigation.
    var userTitle: String? = nil
    /// A pin's title as the desktop knows it: what the person last agreed with it, kept apart from the page's live title (which changes as the
    /// page does and is never sent). Sent and compared as the wire title unless the person gave the pin a name of their own.
    var savedTitle: String? = nil
    /// Where this page is now.
    var url: URL?
    /// The page a pin returns to (survives live navigation, SYNC-8).
    var savedURL: URL?
    var createdAt: Date
    var lastActiveAt: Date
    /// Snooze ("Remind me"): a pin sleeps until this time and then comes back marked Due (`Snooze`). It travels with the pin over sync as
    /// `content.snooze` (SPEC 6.1), so a pin snoozed or woken on one device is snoozed or woken on the other.
    var snoozeUntil: Date? = nil
    /// A device-local switcher card kept after organizing this page, until it is closed.
    var keepsPlacedCard: Bool? = nil
    /// A Snapshot: the saved copy this tab shows instead of the live page (`SnapshotCapture`). One that is on the Hub (`SnapshotCapture.Remote.onHub`)
    /// travels with its pin in the synced tree; one that is not yet is the phone's own, and is kept out of the tree until it is.
    var capture: SnapshotCapture? = nil
    /// Split layout. Only meaningful when `kind == .split`.
    var splitRatios: [Double] = []
    var focusedChild: UUID?

    var isPage: Bool { kind == .page }
    /// The title the wire carries for this pin: the person's own name, else what the desktop last agreed, else the page's own title as it was when
    /// it was pinned. Never the live title of a page that has navigated since, and never a fallback made up for display.
    var wireTitle: String {
        if let userTitle, !userTitle.isEmpty { return userTitle }
        return savedTitle ?? title
    }
    var displayTitle: String {
        if let userTitle, !userTitle.isEmpty { return userTitle }
        if !title.isEmpty { return title }
        return url?.host(percentEncoded: false) ?? "New Tab"
    }
}

/// A Snapshot taken on this phone: a small saved copy of a page (docs/page-snapshots.md). The file itself, Crescent Snapshot HTML, is in the
/// `SnapshotStore` under `id`; this is what the tab knows about it. "Capture" is the protocol's word for it.
struct SnapshotCapture: Codable, Equatable, Hashable, Sendable {
    enum Mode: String, Codable, Sendable { case page, reader }
    /// The file's name in the store.
    var id: UUID
    var capturedAt: Date
    var mode: Mode
    /// The size of the copy this phone keeps (of the sealed file, once there is one; of the page, before); before the file arrives, the size the Hub's
    /// reference says, for "2.4 of 8.1 MB".
    var bytes: Int
    /// The site as the page names it (its host when it does not), for the bar above the copy.
    var site: String
    /// How the Hub knows this snapshot (SPEC 6.9), once it has been sealed or came from there. `nil`: the page as written, only on this phone.
    var remote: Remote? = nil

    /// The reference of SPEC 6.9, with the vault it was sealed for (the file opens only there) and whether the Hub has the file.
    struct Remote: Codable, Equatable, Hashable, Sendable {
        /// SHA-256 of the sealed file, 64 lower-case hex.
        var hash: String
        /// The sealed file's length.
        var bytes: Int
        /// The file's own AES-256-GCM key, as base64.
        var key: String
        var vault: String
        /// When it was taken, exactly as the reference says (milliseconds since the Unix epoch).
        var capturedAtMS: Int64
        /// The Hub has the sealed file: it came from there, or this phone's upload succeeded. Only then does the pin travel with its capture.
        var onHub: Bool
    }

    /// Whether the synced tree carries this capture with its pin (it is no longer only the phone's own).
    var isOnHub: Bool { remote?.onHub == true }
}

/// Who caused a change. Every mutation carries one so later features (the
/// command layer in #69, sync, scripts) can attach without reworking callers.
enum ChangeOrigin: String, Codable, Sendable {
    case user, importer, sync, script, share
}

/// One archived Today tab, kept so the person can bring it back.
struct ArchivedTab: Codable, Identifiable, Equatable, Sendable {
    var id: UUID
    var spaceID: UUID
    var title: String
    var url: URL
    var archivedAt: Date
    /// A Snapshot tab keeps its copy when it is archived.
    var capture: SnapshotCapture? = nil
}

extension ModelSnapshot {
    /// A snapshot that satisfies the model's invariants, or `nil` if there is nothing to build
    /// on (no Profile or no Space). Orphans are dropped, broken parent links are cut, and the
    /// last-used Space is made valid. Run on everything read from disk.
    func repaired() -> ModelSnapshot? {
        let profileIDs = Set(profiles.map(\.id))
        let validSpaces = spaces.filter { profileIDs.contains($0.profileID) }
        guard !profiles.isEmpty, !validSpaces.isEmpty else { return nil }
        let spaceByID = Dictionary(validSpaces.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        var kept = nodes.filter { node in
            guard profileIDs.contains(node.profileID) else { return false }
            if node.section == .favorite { return node.spaceID == nil }
            guard let spaceID = node.spaceID, let space = spaceByID[spaceID] else { return false }
            return space.profileID == node.profileID
        }
        let byParent = Dictionary(kept.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        for index in kept.indices {
            // a parent is a folder or a split of the same Profile, Space and section: a link to anything else (a page, another Profile's folder) is cut, or the page would be
            // sent to the desktop under a folder that is not its own
            if let id = kept[index].parentID {
                guard let parent = byParent[id], parent.kind != .page, parent.profileID == kept[index].profileID,
                      parent.spaceID == kept[index].spaceID, parent.section == kept[index].section else { kept[index].parentID = nil; continue }
            }
            // a snooze time no calendar holds (a damaged file) is no snooze: the labels and the wire format cannot hold it
            if let until = kept[index].snoozeUntil, !Snooze.isKeepable(until) { kept[index].snoozeUntil = nil }
        }
        // Cut any parent cycle.
        let byID = Dictionary(kept.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        for index in kept.indices {
            var seen: Set<UUID> = [kept[index].id]
            var current = kept[index].parentID
            while let id = current {
                if !seen.insert(id).inserted { kept[index].parentID = nil; break }
                current = byID[id]?.parentID
            }
        }
        var copy = self
        copy.spaces = validSpaces
        copy.nodes = kept
        copy.archive = archive.filter { spaceByID[$0.spaceID] != nil }
        if copy.lastSpaceID.map({ spaceByID[$0] == nil }) ?? true { copy.lastSpaceID = validSpaces[0].id }
        return copy
    }
}

/// Everything persisted for the browser model.
struct ModelSnapshot: Codable, Equatable, Sendable {
    static let currentVersion = 1
    var version: Int = ModelSnapshot.currentVersion
    var profiles: [Profile]
    var spaces: [Space]
    var nodes: [Node]
    var archive: [ArchivedTab] = []
    /// Last selected Space for a window that has no saved selection.
    var lastSpaceID: UUID?
    /// What this phone and its Hub last agreed on (#65). It is in this file, not next to it, so the tabs and the agreement are always the
    /// same generation. Absent before the phone first syncs, and in files an older build wrote.
    var sync: SyncCheckpoint?
}
