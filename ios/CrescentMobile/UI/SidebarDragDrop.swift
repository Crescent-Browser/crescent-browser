import SwiftUI

/// Picking a tab up in the sidebar and putting it down: a long press that then moves lifts it, it follows the finger, and where it is let go is what `SidebarDrop`
/// decides.
///
/// This is a gesture of the app's own and not the system's drag and drop (`onDrag` and `onDrop`): a SwiftUI `List` takes the drops of its rows for itself, and a
/// drag that can only be tried by hand in the Simulator is a drag that cannot be tested. The gesture also never leaves the app (dropping a tab on another window
/// or app is not offered), and it needs no type declared to the system. It is one recogniser on the list's own scroll view (`SidebarCarryRecognizer`) and not a
/// SwiftUI gesture on each row: a SwiftUI drag on a row took the list's scrolling from it.
/// The page beside the sidebar, as a place a carried tab can be dropped (a window wide enough for panes side by side): the browser says where the page is, which
/// page is open and how many panes fit, and shows what the drop would do over the page (the sidebar's own view cannot draw outside its column).
@MainActor
final class PageSplitTarget {
    /// The page area, on screen.
    var frame: () -> CGRect = { .zero }
    /// The page that is open.
    var current: () -> UUID? = { nil }
    /// Whether that many panes can stand side by side in this window.
    var fits: (Int) -> Bool = { _ in false }
    /// Shows the carried tab over the page, and the side it would join (nil: no side, or the finger is back over the sidebar and the tab is hidden: `title` nil).
    var show: (_ side: PageSide?, _ title: String?, _ point: CGPoint) -> Void = { _, _, _ in }
}

@MainActor
@Observable
final class SidebarDragState {
    /// Frames and the finger are measured on screen: a named space does not reach into the rows of a `List` for a gesture (it gave the place inside the row).
    static let space = CoordinateSpace.global

    enum Key: Hashable { case row(UUID), section(NodeSection), sectionBody(NodeSection), space(UUID) }
    /// What is marked while a tab is being dragged: a line above or below a row, an outline on a row, a section's heading, a Space's badge.
    enum Mark: Equatable { case row(UUID, DropZone), section(NodeSection), space(UUID), page(PageSide) }

    /// The tab being carried, and where it is aimed: the carried tab is drawn centred on `location`, and what it is over is what a drop does. That is above the finger
    /// by `cardLift` (so the finger does not hide it): it is the tab that is moved onto things, not the finger.
    var dragging: UUID?
    var location: CGPoint = .zero
    /// How far above a finger the carried tab is held. (A pointer has no finger to see past: it holds the tab at itself.)
    @ObservationIgnored var cardLift: CGFloat = SidebarDragState.fingerLift
    static let fingerLift: CGFloat = 34
    var mark: Mark?
    /// What dropping where the finger is would do (the mark says where; this says how it is drawn: a line, a folder taking the tab, a split making room).
    var markAction: SidebarDrop.Action?
    /// Changes whenever the rows move on screen during a carry (the list scrolls under the finger), so what is drawn from their frames is drawn again.
    var layoutTick = 0
    /// The list is being moved by the carry (a tab held near its top or bottom, see `SidebarAutoScroll`): the rows are under the same finger again after each step, so what
    /// it is over is asked again when they have moved.
    @ObservationIgnored var scrolling = false
    /// Not observed: they change as the list scrolls, and nothing draws from them.
    @ObservationIgnored var frames: [Key: CGRect] = [:]
    @ObservationIgnored var spaceID: UUID?
    /// The page beside the sidebar, where there is room for panes (see `PageSplitTarget`).
    @ObservationIgnored var pageTarget: PageSplitTarget?
    /// The sidebar's whole area and its list's, on screen: a finger outside the first drops nothing; near the top or bottom of the second the list scrolls.
    @ObservationIgnored var bounds: CGRect = .zero
    /// The list's place on screen. Once the carry's recogniser has found the list's scroll view this is that view's own frame, asked each time (a list that slides in, as the
    /// Spaces sheet's does when the Space changes, moves without anything in SwiftUI saying so); before that, what the list's GeometryReader last said.
    var listFrame: CGRect {
        get { scrollFrame?().flatMap { $0 } ?? measuredListFrame }
        set { measuredListFrame = newValue }
    }
    @ObservationIgnored private var measuredListFrame: CGRect = .zero
    /// The scroll view's frame on screen, and which recogniser it belongs to (a list that has gone must not take away the one that replaced it).
    @ObservationIgnored var scrollFrame: (() -> CGRect?)?
    @ObservationIgnored var scrollFrameOwner: ObjectIdentifier?
    /// When the last carry ended (a swipe that is the end of the same finger's movement is not a swipe between Spaces).
    @ObservationIgnored var endedAt = Date.distantPast
    @ObservationIgnored private var lastMark: Mark?
    @ObservationIgnored private var lifted = UIImpactFeedbackGenerator(style: .medium)

    var isDragging: Bool { dragging != nil }

    /// Carrying is off while the Space's search box filters the list: the list shown is the search's, not the Space's order (a folder is drawn open or closed by the
    /// result, where a drop reads the folder's own state), so nothing is lifted or dropped by it. A press still offers a row's actions; the carry returns with the query's end.
    @ObservationIgnored var carryOff = false {
        didSet { if carryOff, !oldValue { cancel() } }
    }

    /// The finger is down on the list, and whether the list is moving under it (scrolling): a press during a scroll is not a row being held.
    @ObservationIgnored var fingerDown = false
    @ObservationIgnored var scrollIsMoving: () -> Bool = { false }

    /// Until when the end of the press that armed a row is not a tap on it (a press held still for the row's actions, or let go after a carry that did not move).
    @ObservationIgnored private var tapSuppressedUntil: TimeInterval = 0
    func suppressTap() { tapSuppressedUntil = ProcessInfo.processInfo.systemUptime + 30 }
    func clearTapSuppression() { tapSuppressedUntil = 0 }
    /// Whether a tap that has just come is the end of a press that was something else; asking uses it up.
    func consumeTapSuppression() -> Bool {
        defer { tapSuppressedUntil = 0 }
        return ProcessInfo.processInfo.systemUptime < tapSuppressedUntil
    }

    /// A row that has been pressed for a third of a second (the finger still down): the pan that follows may carry it, and if it stays still the row's actions are
    /// offered. `at` is when, to tell this finger from a later one.
    @ObservationIgnored var armed: (id: UUID, at: TimeInterval)?

    /// Where the carried tab stood when it was lifted: if it is somewhere else when it is let go (the desktop, or another window, moved it in between), what the
    /// finger was aiming at was drawn for the old place, and the drop does nothing rather than undo the move.
    struct Origin: Equatable {
        var profileID: UUID?, spaceID: UUID?, section: NodeSection, parentID: UUID?
        init?(_ node: Node?) {
            guard let node else { return nil }
            profileID = node.profileID; spaceID = node.spaceID; section = node.section; parentID = node.parentID
        }
    }
    @ObservationIgnored private var origin: Origin?

    func lift(_ id: UUID, at point: CGPoint, in store: TabStore? = nil) {
        guard dragging == nil, !carryOff else { return }
        lifted.impactOccurred()
        dragging = id
        origin = Origin(store?.node(id))
        location = point
        mark = nil
        markAction = nil
    }

    func move(to point: CGPoint, in store: TabStore) {
        guard let id = dragging else { return }
        location = point
        let found = resolve(id, at: point, in: store)
        mark = found?.mark
        markAction = found?.resolution.action
        if mark != lastMark, mark != nil { UISelectionFeedbackGenerator().selectionChanged() }
        lastMark = mark
        showOverPage(id, at: point, in: store)
    }

    /// While the finger is outside the sidebar (over the page), the browser draws the carried tab, and the side it would join.
    private func showOverPage(_ id: UUID, at point: CGPoint, in store: TabStore) {
        guard let target = pageTarget else { return }
        if isOutside(point), let node = store.node(id) {
            if case .page(let side)? = mark { target.show(side, node.displayTitle, point) } else { target.show(nil, node.displayTitle, point) }
        } else {
            target.show(nil, nil, point)
        }
    }

    /// The finger is beyond the sidebar.
    func isOutside(_ point: CGPoint) -> Bool { !(bounds.isEmpty || bounds.contains(point)) }

    /// Lets go at `point`. Returns the page that joined a split, if one did (the window shows it).
    @discardableResult
    func drop(at point: CGPoint, in store: TabStore) -> UUID? {
        defer { dragging = nil; mark = nil; markAction = nil; lastMark = nil; endedAt = Date(); armed = nil; pageTarget?.show(nil, nil, .zero) }
        defer { origin = nil }
        guard let id = dragging, origin == nil || origin == Origin(store.node(id)),
              let found = resolve(id, at: point, in: store), SidebarDrop.apply(found.resolution, dragged: id, in: store) else {
            return nil
        }
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
        switch found.resolution.action {
        case .joinSplit, .addToSplit, .splitPage: return id
        default: return nil
        }
    }

    func cancel() {
        origin = nil
        dragging = nil; mark = nil; markAction = nil; lastMark = nil; endedAt = Date(); armed = nil
        pageTarget?.show(nil, nil, .zero)
    }

    /// What dropping `dragged` at `point` would do, and what to mark for it. A Space's badge takes it if the finger is on the badge; otherwise the nearest row or
    /// heading does (a point between rows, above the first or below the last takes the nearest one).
    func resolve(_ dragged: UUID, at point: CGPoint, in store: TabStore) -> (resolution: SidebarDrop.Resolution, mark: Mark)? {
        if carryOff { return nil }
        if isOutside(point) {
            // beyond the sidebar: over the page that is open, its left half or right half; anywhere else nothing happens
            guard let target = pageTarget, let current = target.current(), target.frame().contains(point) else { return nil }
            let side: PageSide = point.x < target.frame().midX ? .left : .right
            let resolution = SidebarDrop.resolve(dragged, page: current, side: side, fits: target.fits, in: store)
            return resolution.action == .none ? nil : (resolution, .page(side))
        }
        for case (.space(let id), let frame) in frames where frame.insetBy(dx: -4, dy: -4).contains(point) {
            let resolution = SidebarDrop.resolve(dragged, toSpace: id, in: store)
            return resolution.action == .none ? nil : (resolution, .space(id))
        }
        // below or above the list (over the footer's buttons, beside the Spaces strip): nothing is dropped on. A little past its ends still is: the last row's place reaches past it.
        if !listFrame.isEmpty, !listFrame.insetBy(dx: -4, dy: -Self.listEdgeSlack).contains(point) { return nil }
        guard let (key, region) = entry(at: point.y) else { return nil }
        switch key {
        case .section(let section), .sectionBody(let section):
            guard let spaceID else { return nil }
            let resolution = SidebarDrop.resolve(dragged, intoSection: section, of: spaceID, in: store)
            return resolution.action == .none ? nil : (resolution, .section(section))
        case .row(let id):
            var zone: DropZone = point.y < region.minY ? .before : point.y > region.maxY ? .after : .zone(y: point.y - region.minY, height: region.height)
            // between the panes of a split is on the split: only its first pane's top and its last pane's bottom are its edges
            if let parent = store.node(id)?.parentID, store.node(parent)?.kind == .split {
                let panes = store.panes(of: parent)
                if zone == .before, panes.first?.id != id { zone = .onto }
                if zone == .after, panes.last?.id != id { zone = .onto }
            }
            let resolution = SidebarDrop.resolve(dragged, onto: id, zone: zone, in: store)
            return resolution.action == .none ? nil : (resolution, .row(id, resolution.shown))
        case .space:
            return nil
        }
    }

    /// Every row's and heading's place, in order down the list: a row's own frame is the label inside it, and the rows are further apart than that (the list's own
    /// padding), so each one's place runs to halfway to the next (which is where the list draws its separator). The first and last reach a little past themselves.
    func regions() -> [(key: Key, region: CGRect)] {
        let ordered = frames.filter { if case .space = $0.key { false } else { true } }.sorted { $0.value.minY < $1.value.minY }
        let reach: CGFloat = 16
        return ordered.indices.map { index in
            let frame = ordered[index].value
            let top = index == 0 ? frame.minY - reach : (ordered[index - 1].value.maxY + frame.minY) / 2
            let bottom = index + 1 == ordered.count ? frame.maxY + reach : (frame.maxY + ordered[index + 1].value.minY) / 2
            return (ordered[index].key, CGRect(x: frame.minX, y: top, width: frame.width, height: bottom - top))
        }
    }

    /// The row or heading whose place a height on screen belongs to, and that place.
    func entry(at y: CGFloat) -> (key: Key, region: CGRect)? {
        let all = regions()
        return all.first { y < $0.region.maxY } ?? all.last
    }

    /// The row a pointer is on (where a secondary click came), if it is on one: inside the list, on a row's place and not a heading's.
    func row(at point: CGPoint) -> UUID? {
        guard listFrame.isEmpty || listFrame.contains(point), let (key, region) = entry(at: point.y), case .row(let id) = key,
              point.y >= region.minY, point.y <= region.maxY else { return nil }
        // (the place a row has runs halfway to its neighbours, and what stands between two rows may not be a row: a button, a heading, the Snoozed rows. A click is on the row
        // itself, as far as its own height and the list's padding go, not on whatever is nearest.)
        if let frame = frames[.row(id)], point.y < frame.minY - rowPadding || point.y > frame.maxY + rowPadding { return nil }
        return id
    }

    /// How the drop is drawn over the list. A line is where a tab would go between two rows (drawn on the list's own separator, halfway between the rows); an outline is
    /// a folder taking the tab; a slot is the room another pane would have beside a page (the page makes way for it: `makesRoom`).
    enum Indicator: Equatable {
        case line(CGRect)
        case outline(CGRect)
        case slot(CGRect)
    }

    /// Whether the row `id` is making room beside itself for the carried tab (a drop on its middle that would join it in a split).
    func makesRoom(_ id: UUID) -> Bool {
        guard mark == .row(id, .onto) else { return false }
        switch markAction {
        case .joinSplit?, .addToSplit?: return true
        default: return false
        }
    }

    /// How far a row's cell reaches above and below the row's own label: the column's rows are 38 pt with a label of about 24; the Spaces sheet's are 56 pt (15 pt of inset
    /// above and below), and it says so (`SidebarView.sheetRowInsets`).
    @ObservationIgnored var rowPadding: CGFloat = 8

    /// How far past the list's top or bottom a drop still counts as on the list.
    static let listEdgeSlack: CGFloat = 24

    /// How far above a line the carried tab's centre stands (half its height, and a little clear).
    static let cardLiftAboveLine: CGFloat = 26

    /// Where the carried tab is drawn: where it is aimed, except where the drop is a line between rows: then it stands above the line, clear of it, so that the line is
    /// always seen and the tab is always on top of it.
    func cardCenter() -> CGPoint {
        if case .line(let rect)? = indicator() { return CGPoint(x: location.x, y: rect.midY - Self.cardLiftAboveLine) }
        return location
    }

    /// The drop's drawing, in screen coordinates: nil when the mark has none of its own (a heading and a Space's badge light up themselves).
    func indicator() -> Indicator? {
        _ = layoutTick
        guard case .row(let id, let zone)? = mark, let frame = frames[.row(id)], let place = regions().first(where: { $0.key == .row(id) })?.region else { return nil }
        // (a folder's frame is its label, as wide as its name: what is drawn for a row runs to the list's right edge)
        let right = listFrame.isEmpty ? frame.maxX : max(frame.maxX, listFrame.maxX - 12)
        // The line stands halfway to the row beside it, but never more than a few points from the row it is for (a button or a heading between them is not a row to stand beside).
        let near: CGFloat = 8
        switch zone {
        case .before:
            let y = frame.minY - min(frame.minY - place.minY, near)
            return .line(CGRect(x: frame.minX, y: y - 2, width: right - frame.minX, height: 4))
        case .after:
            let y = frame.maxY + min(place.maxY - frame.maxY, near)
            // (the line under an open folder's heading is the top of its contents: it starts where its rows do, not where the heading does)
            var left = frame.minX
            if case .place(let placement)? = markAction, placement.parentID == id { left = firstRowAfter(id)?.minX ?? frame.minX + 22 }
            return .line(CGRect(x: left, y: y - 2, width: max(right - left, 24), height: 4))
        case .onto:
            if makesRoom(id) { return .slot(CGRect(x: frame.minX + frame.width / 2 + 4, y: place.minY + 3, width: frame.width / 2 + 6, height: place.height - 6)) }
            return .outline(CGRect(x: frame.minX - 10, y: place.minY + 2, width: right - frame.minX + 10, height: place.height - 4))
        }
    }

    /// The frame of the row that follows row `id` down the list (the first row of a folder that is open).
    private func firstRowAfter(_ id: UUID) -> CGRect? {
        let ordered = frames.filter { if case .space = $0.key { false } else { true } }.sorted { $0.value.minY < $1.value.minY }
        guard let index = ordered.firstIndex(where: { $0.key == .row(id) }), index + 1 < ordered.count, case .row = ordered[index + 1].key else { return nil }
        return ordered[index + 1].value
    }
}

/// How fast the list moves while a tab is carried near its top or bottom edge: not at all away from them, slowly where the edge zone begins, and faster the further the
/// tab is into the zone and past the edge of the list.
enum SidebarAutoScroll {
    /// How far in from the list's edge the zone begins.
    static let zone: CGFloat = 72
    /// How far past the edge the tab is when the list reaches its top speed.
    static let overshoot: CGFloat = 56
    static let slowest: CGFloat = 50
    static let fastest: CGFloat = 900

    /// Points per second to move the list's content (negative: the list goes up, so that what is above comes into view), for a tab aimed at height `y` over a list that
    /// runs from `top` to `bottom` on screen.
    static func velocity(y: CGFloat, top: CGFloat, bottom: CGFloat) -> CGFloat {
        guard bottom > top else { return 0 }
        let reach = min(zone, (bottom - top) / 3)
        let depthAtTop = (top + reach) - y, depthAtBottom = y - (bottom - reach)
        func speed(_ depth: CGFloat) -> CGFloat {
            guard depth > 0 else { return 0 }
            let t = min(1, depth / (reach + overshoot))
            return slowest + (fastest - slowest) * t * t
        }
        return depthAtTop > 0 ? -speed(depthAtTop) : speed(depthAtBottom)
    }
}

private struct FramesKey: PreferenceKey {
    static let defaultValue: [SidebarDragState.Key: CGRect] = [:]
    static func reduce(value: inout [SidebarDragState.Key: CGRect], nextValue: () -> [SidebarDragState.Key: CGRect]) {
        value.merge(nextValue()) { _, new in new }
    }
}

/// The whole area's place on screen: read through a preference, which is asked again whenever the view moves (a GeometryReader's body runs again only when its size
/// changes, so a sheet that settles into its place would keep the place it had when it appeared).
private struct AreaFrameKey: PreferenceKey {
    static let defaultValue: CGRect = .zero
    static func reduce(value: inout CGRect, nextValue: () -> CGRect) { let next = nextValue(); if !next.isEmpty { value = next } }
}

extension View {
    /// The row is a place a tab can land (above it, on it, below it), and shows where it would: a line, or an outline. While it is the one being carried it is
    /// dimmed.
    func sidebarDropTarget(_ node: Node, state: SidebarDragState) -> some View {
        modifier(RowMark(id: node.id, state: state))
    }

    /// A section's heading (or its empty text) is a place a tab can land: the end of Pinned, the top of Today.
    func sidebarSectionTarget(_ section: NodeSection, state: SidebarDragState, body: Bool = false) -> some View {
        modifier(SectionMark(section: section, state: state, isBody: body))
    }

    /// A Space's badge is a place a tab can land: it moves to that Space.
    func sidebarSpaceTarget(_ space: Space, state: SidebarDragState) -> some View {
        modifier(SpaceMark(space: space, state: state))
    }

    /// The row can be picked up: a press of a third of a second arms it, and a pan on the list's scroll view (`SidebarCarryRecognizer`) then carries it. A press that
    /// stays still instead offers the row's actions (`actions`), as its context menu would: the context menu cannot share the press with a carry.
    func sidebarCarriable(_ node: Node, state: SidebarDragState, actions: @escaping () -> Void) -> some View {
        modifier(CarriableRow(id: node.id, state: state, actions: actions))
    }

    /// The list's scroll view carries an armed row when the finger moves (see `SidebarCarryRecognizer`).
    /// A secondary click of a pointer (a mouse's right button, a trackpad's two-finger click or control-click) on a row asks for its actions (`actions`), as the context
    /// menu would have: it is the one way to the row's menu that a pointer has, the long press being the carry.
    func sidebarCarrying(state: SidebarDragState, store: TabStore, joined: @escaping (UUID) -> Void, actions: @escaping (UUID) -> Void) -> some View {
        background(SidebarCarryRecognizer(state: state, store: store, joined: joined, actions: actions))
    }

    /// Collects the frames, and draws the carried tab over the area.
    func sidebarDragSpace(state: SidebarDragState, store: TabStore, spaceID: UUID?, carryOff: Bool = false) -> some View {
        onChange(of: carryOff, initial: true) { _, off in state.carryOff = off }
        .background(GeometryReader { proxy in
            Color.clear.preference(key: AreaFrameKey.self, value: proxy.frame(in: SidebarDragState.space))
        })
        .onPreferenceChange(AreaFrameKey.self) { state.bounds = $0 }
        .onPreferenceChange(FramesKey.self) { frames in
            state.frames = frames
            if state.isDragging {
                state.layoutTick &+= 1
                if state.scrolling { state.move(to: state.location, in: store) }        // (the list moved under the tab: what it is over is asked again)
            }
        }
            .onChange(of: spaceID, initial: true) { _, new in state.spaceID = new }
            // (the carried tab is on top of everything; where a line is the drop, the tab stands just above it: `cardCenter`)
            .overlay { ZStack { DropIndicatorView(state: state, store: store); CarriedTab(state: state, store: store) } }
    }
}

private struct CarriableRow: ViewModifier {
    let id: UUID
    let state: SidebarDragState
    let actions: () -> Void

    func body(content: Content) -> some View {
        // (a plain long press, simultaneous with the row's tap, swipe actions and the list's scrolling: moving before a third of a second makes it fail and the list
        // scrolls; once it has succeeded the pan that carries the row takes over. A drag gesture of SwiftUI's on the row took the list's scrolling.)
        content.simultaneousGesture(
            LongPressGesture(minimumDuration: 0.3, maximumDistance: 12)
                .onEnded { _ in
                    let now = ProcessInfo.processInfo.systemUptime
                    state.armed = (id, now)
                    // a press that stays still a moment longer (the finger still down, the list not moving) is not a carry: the row's actions, as a context menu would
                    // offer them. The end of that press is not a tap on the row.
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) {
                        guard state.armed?.at == now, !state.isDragging, state.fingerDown, !state.scrollIsMoving() else { return }
                        state.armed = nil
                        state.suppressTap()
                        actions()
                    }
                }
        )
    }
}

private struct RowMark: ViewModifier {
    let id: UUID
    let state: SidebarDragState

    func body(content: Content) -> some View {
        // (a page that a drop would join in a split makes room beside itself, as Arc's does: the slot is drawn there by `DropIndicatorView`)
        let room = state.makesRoom(id)
        content
            .padding(.trailing, room ? (state.frames[.row(id)]?.width ?? 0) / 2 : 0)
            .animation(.snappy(duration: 0.2), value: room)
            .background(GeometryReader { proxy in
                Color.clear.preference(key: FramesKey.self, value: [.row(id): proxy.frame(in: SidebarDragState.space)])
            })
            .opacity(state.dragging == id ? 0.35 : 1)
    }
}

/// What the drop looks like over the list: a line (with a dot at its start) where the tab would go between rows, a fill and outline on a folder that would take it, a slot
/// beside a page that would join it. All of it is under the carried tab, which stands clear of a line (`SidebarDragState.cardCenter`).
private struct DropIndicatorView: View {
    let state: SidebarDragState
    let store: TabStore

    var body: some View {
        GeometryReader { proxy in
            let origin = proxy.frame(in: SidebarDragState.space).origin
            if state.dragging != nil, let indicator = state.indicator() {
                switch indicator {
                case .line(let rect):
                    ZStack(alignment: .leading) {
                        Capsule().fill(.tint).frame(width: rect.width, height: rect.height)
                        Circle().strokeBorder(.tint, lineWidth: 3).background(Circle().fill(.background)).frame(width: 11, height: 11).offset(x: -4)
                    }
                    .shadow(color: .black.opacity(0.18), radius: 2, y: 1)
                    .frame(width: rect.width, height: max(rect.height, 11))
                    .position(x: rect.midX - origin.x, y: rect.midY - origin.y)
                case .outline(let rect):
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .fill(.tint.opacity(0.14))
                        .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(.tint, lineWidth: 2))
                        .frame(width: rect.width, height: rect.height)
                        .position(x: rect.midX - origin.x, y: rect.midY - origin.y)
                case .slot(let rect):
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .fill(.tint.opacity(0.14))
                        .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(.tint, style: StrokeStyle(lineWidth: 1.5, dash: [5, 4])))
                        .overlay { if let id = state.dragging, let node = store.node(id) { SiteTile(url: node.url ?? node.savedURL, title: node.displayTitle, size: 22) } }
                        .frame(width: rect.width, height: rect.height)
                        .position(x: rect.midX - origin.x, y: rect.midY - origin.y)
                }
            }
        }
        .allowsHitTesting(false)
        .animation(.snappy(duration: 0.12), value: state.mark)           // (it moves between places; while the list scrolls under it, it stays on its separator)
    }
}

private struct SectionMark: ViewModifier {
    let section: NodeSection
    let state: SidebarDragState
    /// The section's empty text rather than its heading.
    let isBody: Bool

    func body(content: Content) -> some View {
        content
            .background(GeometryReader { proxy in
                Color.clear.preference(key: FramesKey.self, value: [isBody ? .sectionBody(section) : .section(section): proxy.frame(in: SidebarDragState.space)])
            })
            .background(lit ? AnyShapeStyle(.tint.opacity(0.22)) : AnyShapeStyle(.clear), in: RoundedRectangle(cornerRadius: 8, style: .continuous))
    }

    /// A heading is not lit when a tab is carried over it (owner, 2026-12-02: a bar over "Pinned" and "Today", and over the empty text under it as well, was
    /// unnecessary): the tab's card and the line between rows say where it goes. The text of an empty section is lit, and only while the finger is on it: with no rows there
    /// is no line, and it is the one place to see where the tab would land.
    private var lit: Bool {
        guard isBody, state.mark == .section(section),
              let place = state.regions().first(where: { $0.key == .sectionBody(section) })?.region else { return false }
        return state.location.y >= place.minY && state.location.y <= place.maxY
    }
}

private struct SpaceMark: ViewModifier {
    let space: Space
    let state: SidebarDragState

    func body(content: Content) -> some View {
        content
            .background(GeometryReader { proxy in
                Color.clear.preference(key: FramesKey.self, value: [.space(space.id): proxy.frame(in: SidebarDragState.space)])
            })
            .scaleEffect(state.mark == .space(space.id) ? 1.22 : 1)
            .animation(.snappy(duration: 0.15), value: state.mark)
    }
}

/// The tab that is being carried, on top of everything. Where the drop is a line, the tab stands just above the line (it is aimed with its centre, which is where the line
/// is, and it would cover it), and takes its horizontal place from the finger.
private struct CarriedTab: View {
    let state: SidebarDragState
    let store: TabStore

    var body: some View {
        GeometryReader { proxy in
            if let id = state.dragging, let node = store.node(id), !state.isOutside(state.location) {
                let origin = proxy.frame(in: SidebarDragState.space).origin
                let center = state.cardCenter()
                carried(node)
                    .position(x: center.x - origin.x, y: center.y - origin.y)
                    .animation(.snappy(duration: 0.14), value: state.mark)           // (it steps from line to line; it follows the finger between)
            }
        }
        .allowsHitTesting(false)
    }

    private func carried(_ node: Node) -> some View {
        HStack(spacing: 8) {
            SiteTile(url: node.url ?? node.savedURL, title: node.displayTitle, size: 22)
            Text(node.displayTitle).font(.subheadline.weight(.medium)).lineLimit(1)
        }
        .padding(.horizontal, 12).padding(.vertical, 8)
        .background(.regularMaterial, in: Capsule())
        .shadow(color: .black.opacity(0.25), radius: 10, y: 4)
        .frame(maxWidth: 280)
        .accessibilityIdentifier("carriedTab")
    }
}

/// The pan that carries a row. It sits on the list's own scroll view next to the scroll view's pan and only begins for a finger that rested on a row for a third of
/// a second before it moved: a swipe to scroll is the scroll view's alone. From the first movement the row is lifted and follows the finger, and the list does not
/// scroll under it. It is not a long press, which would take the row's context menu from it (a press that stays still is that menu), and a tap is the row's own.
struct SidebarCarryRecognizer: UIViewRepresentable {
    let state: SidebarDragState
    let store: TabStore
    let joined: (UUID) -> Void
    let actions: (UUID) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(state: state, store: store, joined: joined, actions: actions) }

    func makeUIView(context: Context) -> Probe {
        let probe = Probe()
        probe.isUserInteractionEnabled = false
        probe.coordinator = context.coordinator
        return probe
    }

    func updateUIView(_ probe: Probe, context: Context) {
        context.coordinator.state = state
        context.coordinator.store = store
        context.coordinator.joined = joined
        context.coordinator.actions = actions
    }

    static func dismantleUIView(_ probe: Probe, coordinator: Coordinator) { coordinator.detach() }

    /// Sits behind the list only to find the list's scroll view once it is in a window.
    final class Probe: UIView {
        weak var coordinator: Coordinator?
        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil { coordinator?.detach() } else { setNeedsLayout(); look(tries: 40) }
        }

        /// The list's scroll view can appear (or settle into its place) a moment after the probe is in a window, with no layout of the probe to show for it: it is looked
        /// for every quarter of a second for ten seconds, and on every layout.
        private func look(tries: Int) {
            guard tries > 0, window != nil, let coordinator else { return }
            coordinator.attach(near: self)
            guard !coordinator.isAttached else { return }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in self?.look(tries: tries - 1) }
        }

        /// (The list's scroll view may not exist yet, or not be in its place, when this is put in a window: it is looked for on each layout until it is found.)
        override func layoutSubviews() {
            super.layoutSubviews()
            if window != nil { DispatchQueue.main.async { [weak self] in self.map { $0.coordinator?.attach(near: $0) } } }
        }
    }

    /// The recogniser of a pointer's secondary click: a click of the right button and of nothing a finger does (a finger's long press is the carry).
    static func secondaryClick() -> UITapGestureRecognizer {
        let click = UITapGestureRecognizer()
        click.buttonMaskRequired = .secondary
        click.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.indirectPointer.rawValue)]
        click.cancelsTouchesInView = false
        return click
    }

    @MainActor
    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var state: SidebarDragState
        var store: TabStore
        var joined: (UUID) -> Void
        var actions: (UUID) -> Void
        private weak var scroll: UIScrollView?
        private var offsetObserver: NSKeyValueObservation?
        private let pan = CarryPan()
        private let secondary = SidebarCarryRecognizer.secondaryClick()
        /// The other recognisers of the list, switched off while a row is carried (a swipe action must not slide the row, and nothing else may take the finger).
        private var switchedOff: [UIGestureRecognizer] = []
        private var scrollPanSwitchedOff = false
        /// When the finger that is down now touched the screen.
        private var touchDown: TimeInterval = 0
        private var carrying = false
        /// Moves the list while a tab is carried near its top or bottom (`SidebarAutoScroll`); runs only during a carry.
        private var scrollLink: CADisplayLink?
        private var lastStep: CFTimeInterval = 0

        init(state: SidebarDragState, store: TabStore, joined: @escaping (UUID) -> Void, actions: @escaping (UUID) -> Void) {
            self.state = state
            self.store = store
            self.joined = joined
            self.actions = actions
            super.init()
            secondary.addTarget(self, action: #selector(clicked(_:)))
            pan.maximumNumberOfTouches = 1
            pan.onTouch = { [weak self] down in
                guard let self else { return }
                self.state.fingerDown = down
                if !down, !self.carrying { self.state.armed = nil }          // (lifted without moving: nothing was carried)
            }
            pan.addTarget(self, action: #selector(panned(_:)))
            pan.delegate = self
            pan.cancelsTouchesInView = false
        }

        /// The scroll view whose frame, on screen, is the probe's: the list this probe is behind.
        func attach(near probe: UIView) {
            guard scroll == nil, let window = probe.window else { return }
            let target = probe.convert(probe.bounds, to: window)
            guard let found = Self.scrollView(in: window, matching: target) else { return }
            scroll = found
            state.scrollFrameOwner = ObjectIdentifier(self)
            state.scrollFrame = { [weak found] in
                guard let found, let window = found.window else { return nil }
                return found.convert(found.bounds, to: window)
            }
            found.addGestureRecognizer(pan)
            found.addGestureRecognizer(secondary)
            // The Space's search box: scrolling the list puts its keyboard away. (`scrollDismissesKeyboard` alone left it up on the Simulator once the box had scrolled off.)
            offsetObserver = found.observe(\.contentOffset) { scroll, _ in
                guard scroll.isDragging else { return }
                MainActor.assumeIsolated { _ = UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil) }
            }
            state.scrollIsMoving = { [weak found] in found?.isDragging == true || found?.isDecelerating == true }
        }

        var isAttached: Bool { scroll != nil }

        func detach() {
            if carrying { state.cancel() }
            finish()                                        // (the list scrolls again, whatever took the probe out of the window)
            pan.view?.removeGestureRecognizer(pan)
            secondary.view?.removeGestureRecognizer(secondary)
            if state.scrollFrameOwner == ObjectIdentifier(self) { state.scrollFrame = nil; state.scrollFrameOwner = nil }
            offsetObserver = nil
            scroll = nil
            state.fingerDown = false
        }

        /// The collection view that is the list: the one covering most of the probe's place on screen, about as wide.
        private static func scrollView(in root: UIView, matching frame: CGRect) -> UIScrollView? {
            var best: (view: UIScrollView, overlap: CGFloat)?
            func visit(_ view: UIView) {
                if let scroll = view as? UICollectionView, let window = view.window {
                    let box = scroll.convert(scroll.bounds, to: window)
                    let overlap = box.intersection(frame)
                    if !overlap.isNull, abs(box.width - frame.width) < 8, overlap.width * overlap.height > (best?.overlap ?? 0) {
                        best = (scroll, overlap.width * overlap.height)
                    }
                }
                view.subviews.forEach(visit)
            }
            visit(root)
            return best.flatMap { $0.overlap > frame.width * frame.height * 0.6 ? $0.view : nil }
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
            touchDown = touch.timestamp
            state.clearTapSuppression()                     // (a new finger: the end of an earlier press is not its tap to swallow)
            if !state.isDragging { state.cardLift = touch.type == .indirectPointer ? 0 : SidebarDragState.fingerLift }      // (not while a tab is carried: a second touch must not move it)
            return true
        }

        /// Only a finger that pressed a row long enough: it went down before the row was armed, and not long before.
        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            guard !state.carryOff, let armed = state.armed, armed.at >= touchDown, armed.at - touchDown < 2, store.node(armed.id) != nil else { return false }
            return true
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }

        @objc private func clicked(_ recognizer: UITapGestureRecognizer) {
            if recognizer.state == .ended { secondaryClick(at: recognizer.location(in: nil)) }
        }

        /// A secondary click at `point` (on screen): the row under it is asked for its actions, unless a row is being carried.
        func secondaryClick(at point: CGPoint) {
            guard !carrying, !state.isDragging, let id = state.row(at: point), store.node(id) != nil else { return }
            actions(id)
        }

        @objc private func panned(_ recognizer: UIPanGestureRecognizer) {
            let finger = recognizer.location(in: nil)
            let point = CGPoint(x: finger.x, y: finger.y - state.cardLift)
            switch recognizer.state {
            case .began:
                guard let id = state.armed?.id else { return }
                carrying = true
                state.clearTapSuppression()
                scrollPanSwitchedOff = scroll?.panGestureRecognizer.isEnabled == true
                scroll?.panGestureRecognizer.isEnabled = false          // (the list stays under a finger that is carrying a row)
                switchedOff = (scroll?.gestureRecognizers ?? []).filter { $0 !== pan && $0 !== scroll?.panGestureRecognizer && $0.isEnabled }
                switchedOff.forEach { $0.isEnabled = false }
                state.lift(id, at: point, in: store)
                state.move(to: point, in: store)
                startScrolling()
            case .changed:
                if carrying { state.move(to: point, in: store) }
            case .ended:
                if carrying, let page = state.drop(at: point, in: store) { joined(page) }
                finish()
            case .cancelled, .failed:
                if carrying { state.cancel() }
                finish()
            default:
                break
            }
        }

        private func startScrolling() {
            guard scrollLink == nil else { return }
            let link = CADisplayLink(target: self, selector: #selector(scrollStep(_:)))
            link.add(to: .main, forMode: .common)
            lastStep = 0
            scrollLink = link
        }

        private func stopScrolling() {
            scrollLink?.invalidate()
            scrollLink = nil
            state.scrolling = false
        }

        /// One frame of the list moving: as far as the tab's place says (`SidebarAutoScroll`), never past either end of the list's content.
        @objc private func scrollStep(_ link: CADisplayLink) {
            guard carrying, let scroll else { stopScrolling(); return }
            let elapsed = lastStep == 0 ? link.duration : min(link.timestamp - lastStep, 0.1)
            lastStep = link.timestamp
            let list = state.listFrame
            let velocity = list.isEmpty ? 0 : SidebarAutoScroll.velocity(y: state.location.y, top: list.minY, bottom: list.maxY)
            let inset = scroll.adjustedContentInset
            let lowest = -inset.top, highest = max(lowest, scroll.contentSize.height - scroll.bounds.height + inset.bottom)
            let target = min(max(scroll.contentOffset.y + velocity * elapsed, lowest), highest)
            guard velocity != 0, abs(target - scroll.contentOffset.y) > 0.01 else { state.scrolling = false; return }
            state.scrolling = true
            scroll.contentOffset.y = target
        }

        private func finish() {
            stopScrolling()
            carrying = false
            state.armed = nil
            if scrollPanSwitchedOff { scroll?.panGestureRecognizer.isEnabled = true }          // (only what this carry switched off: not a pan that something else holds off)
            scrollPanSwitchedOff = false
            switchedOff.forEach { $0.isEnabled = true }
            switchedOff = []
        }
    }
}

/// A pan that says when a finger goes down on the list and when it comes up (a press that is let go without moving never becomes a pan).
private final class CarryPan: UIPanGestureRecognizer {
    var onTouch: ((Bool) -> Void)?
    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        super.touchesBegan(touches, with: event); onTouch?(true)
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) { super.touchesEnded(touches, with: event); onTouch?(false) }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) { super.touchesCancelled(touches, with: event); onTouch?(false) }
}
