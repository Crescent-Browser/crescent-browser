import CoreGraphics
import Foundation

/// Where on a row a drop lands.
enum DropZone: Equatable, Sendable {
    case before, onto, after

    /// The top quarter of a row is "above it", the bottom quarter "below it", the middle "on it" (the middle half is the larger target: joining a split and
    /// going into a folder are the drops that matter).
    static func zone(y: CGFloat, height: CGFloat) -> DropZone {
        guard height > 0 else { return .onto }
        let fraction = y / height
        return fraction < 0.25 ? .before : fraction > 0.75 ? .after : .onto
    }
}

/// Which side of the page a tab is dropped on.
enum PageSide: Equatable, Sendable { case left, right }

/// What dropping a dragged tab, pin or folder on the sidebar does. The rules are here, apart from any screen, so they are tested as rules:
///
/// - above or below a row: next to it, in its group. Between sections that is pinning (into Pinned) and unpinning (into Today); into a folder's rows, into it.
/// - on a folder: into it (the end), pinning the tab if it was not pinned.
/// - on a page: a split of the two (they must share a section and Space), the dragged one after it; otherwise next to it.
/// - on a split: the page joins it (up to four panes); otherwise next to it.
/// - on a section's heading: the end of Pinned (the tab is pinned), the top of Today (the pin is unpinned).
/// - on the left or right of the page that is open (a window wide enough to show panes side by side): the tab and the page become a split, the tab on that side.
@MainActor
enum SidebarDrop {
    enum Action: Equatable {
        case none
        /// Pin or unpin as needed, then put the node here.
        case place(Placement)
        /// A split of the target and the dragged page.
        case joinSplit(target: UUID)
        /// The dragged page becomes another pane of this split.
        case addToSplit(split: UUID)
        /// The node moves to another Space (the same section, at the end).
        case moveToSpace(UUID)
        /// The tab becomes a pane beside the page that is open (a pane of its split, or a split made of the two), on this side of it.
        case splitPage(current: UUID, side: PageSide)
    }

    /// What a drop would do, and the zone worth showing for it (a drop "on" a page that cannot be joined lands below it, so the line is drawn below).
    struct Resolution: Equatable {
        var action: Action
        var shown: DropZone
    }

    static let none = Resolution(action: .none, shown: .onto)

    static func resolve(_ draggedID: UUID, onto targetID: UUID, zone: DropZone, in store: TabStore) -> Resolution {
        guard let dragged = store.node(draggedID), var target = store.node(targetID),
              !store.isPrivate(draggedID), !store.isPrivate(targetID) else { return none }
        // a pane stands for its whole split in the list
        if let parent = target.parentID, let split = store.node(parent), split.kind == .split { target = split }
        // (next to the folder or split the dragged node is in is how it is taken out of it; on it, it is already there)
        guard target.id != dragged.id, zone != .onto || target.id != dragged.parentID,
              target.section != .favorite, dragged.section != .favorite, let space = target.spaceID else { return none }
        // a folder or split cannot go inside what it holds
        if dragged.kind != .page, store.ancestors(of: target.id).contains(where: { $0.id == dragged.id }) { return none }

        if zone == .onto {
            switch target.kind {
            case .folder where dragged.kind != .split:
                return fits(.place(Placement(section: .pinned, spaceID: space, parentID: target.id, index: nil)), shown: .onto, dragged: dragged, in: store)
            case .page where canJoin(dragged, target):
                return Resolution(action: .joinSplit(target: target.id), shown: .onto)
            case .split where canJoin(dragged, target) && store.panes(of: target.id).count < TabStore.maxSplitPanes:
                return Resolution(action: .addToSplit(split: target.id), shown: .onto)
            default:
                break                       // next to it, below
            }
        }
        // an open folder's line below its heading is the top of its contents
        if zone == .after, target.kind == .folder, store.isFolderOpen(target.id), dragged.kind != .split {
            return fits(.place(Placement(section: .pinned, spaceID: space, parentID: target.id, index: 0)), shown: .after, dragged: dragged, in: store)
        }
        let above = zone == .before
        let group = store.nodes.filter {
            $0.section == target.section && $0.parentID == target.parentID && $0.spaceID == target.spaceID && $0.id != dragged.id
        }
        guard let at = group.firstIndex(where: { $0.id == target.id }) else { return none }
        let placement = Placement(section: target.section, spaceID: space, parentID: target.parentID, index: at + (above ? 0 : 1))
        return fits(.place(placement), shown: above ? .before : .after, dragged: dragged, in: store)
    }

    /// The drop as a result, unless the store would refuse the move it is (a folder only goes among the pins, a split stays in its own section): then it is not offered,
    /// and no line is drawn for it.
    private static func fits(_ action: Action, shown: DropZone, dragged: Node, in store: TabStore) -> Resolution {
        if case .place(let placement) = action, !store.canMove(dragged.id, to: placement) { return none }
        return Resolution(action: action, shown: shown)
    }

    /// A drop on a section's heading (or on its empty text).
    static func resolve(_ draggedID: UUID, intoSection section: NodeSection, of spaceID: UUID, in store: TabStore) -> Resolution {
        guard let dragged = store.node(draggedID), !store.isPrivate(draggedID), dragged.section != .favorite,
              section == .pinned || section == .today else { return none }
        let placement = Placement(section: section, spaceID: spaceID, parentID: nil, index: section == .today ? 0 : nil)
        return fits(.place(placement), shown: .onto, dragged: dragged, in: store)
    }

    /// A drop on the left or right of the page that is open: the dragged page and the open one share a split, the dragged one on that side. The open page may already be
    /// a pane of a split (the dragged page becomes the first or last pane, up to four panes). Both must share a section, Space and Profile and be pages of their own
    /// (not in a folder, not a pane of another split): a split belongs to one section. `fits` says whether that many panes can stand side by side in this window.
    static func resolve(_ draggedID: UUID, page currentID: UUID, side: PageSide, fits: (Int) -> Bool, in store: TabStore) -> Resolution {
        guard let dragged = store.node(draggedID), let current = store.node(currentID), !store.isPrivate(draggedID), !store.isPrivate(currentID),
              dragged.isPage, dragged.parentID == nil, dragged.id != current.id, dragged.section != .favorite, current.section != .favorite else { return none }
        let shown = Resolution(action: .splitPage(current: current.id, side: side), shown: .onto)
        if let parent = current.parentID, let split = store.node(parent), split.kind == .split {
            let count = store.panes(of: split.id).count
            guard canJoin(dragged, split), count < TabStore.maxSplitPanes, fits(count + 1) else { return none }
            return shown
        }
        guard canJoin(dragged, current), current.parentID == nil, fits(2) else { return none }
        return shown
    }

    /// A drop on a Space's badge: the tab goes to that Space, as "Move to Space" does. Not a pane (it leaves its split first), not a favorite, not into the Space it is in.
    static func resolve(_ draggedID: UUID, toSpace spaceID: UUID, in store: TabStore) -> Resolution {
        guard let dragged = store.node(draggedID), !store.isPrivate(draggedID), dragged.section != .favorite, dragged.spaceID != spaceID,
              store.space(spaceID) != nil else { return none }
        if let parent = dragged.parentID, store.node(parent)?.kind != .folder { return none }
        return Resolution(action: .moveToSpace(spaceID), shown: .onto)
    }

    /// Whether the dragged page can join the target in a split: two pages (or a page and a split) of one section, Space and Profile, neither inside a folder.
    private static func canJoin(_ dragged: Node, _ target: Node) -> Bool {
        dragged.isPage && dragged.parentID == nil && target.parentID == nil
            && dragged.section == target.section && dragged.spaceID == target.spaceID && dragged.profileID == target.profileID
    }

    /// Does it. Returns whether anything changed.
    @discardableResult
    static func apply(_ resolution: Resolution, dragged draggedID: UUID, in store: TabStore) -> Bool {
        switch resolution.action {
        case .none:
            return false
        case .place(let placement):
            // (before anything is changed: a drop resolved against a Space or folder that has gone since must not unpin the page and clear its saved address, and then fail)
            guard let dragged = store.node(draggedID), store.canMove(draggedID, to: placement) else { return false }
            // pinning keeps what a pin keeps (its saved address), unpinning drops it: that is `pin` and `unpin`, then the exact place
            if dragged.kind == .page, dragged.section != placement.section {
                if placement.section == .pinned { store.pin(draggedID) } else if placement.section == .today { store.unpin(draggedID) }
            }
            return store.move(draggedID, to: placement)
        case .joinSplit(let target):
            return store.makeSplit([target, draggedID]) != nil
        case .addToSplit(let split):
            return store.addToSplit(draggedID, splitID: split)
        case .moveToSpace(let spaceID):
            guard let dragged = store.node(draggedID) else { return false }
            return store.move(draggedID, to: Placement(section: dragged.section, spaceID: spaceID, parentID: nil, index: nil))
        case .splitPage(let currentID, let side):
            guard let current = store.node(currentID) else { return false }
            if let parent = current.parentID, let split = store.node(parent), split.kind == .split {
                return store.addToSplit(draggedID, splitID: split.id, atStart: side == .left)
            }
            return store.makeSplit(side == .left ? [draggedID, currentID] : [currentID, draggedID]) != nil
        }
    }
}
