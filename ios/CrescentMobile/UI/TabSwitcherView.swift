import SwiftUI

/// The phone's tabs as cards, as on Arc for iPhone: a deck of pictures of the pages, newest on the right, the one in the middle on top and
/// the others tucked under it on either side (tighter once there are more than two), over the dark ground the desktop's design uses, lit
/// by the current Space's colours. Tap a card to go back to it, swipe it up (or touch and hold it) to close it. Along the bottom: the desktop's Spaces, a new tab
/// and Settings. The cloud tabs button opens the Spaces page with a tap and, held, a menu of every Space to jump straight to (the Spaces tip
/// teaches the hold, in a bubble over that button, once it would help). The pins and Favorites open on this phone are cards in the deck, first among the tabs and marked
/// with a pin in the row of their name (pages from the computer's Spaces are not the phone's tabs, but whatever is on screen can always be found here, and closed: closing one unloads
/// it, it stays pinned).
struct TabSwitcherView: View {
    let environment: AppEnvironment
    let state: WindowState
    let snapshots: TabSnapshots
    /// The pins and Favorites open now (asked again after each close: the engine's pages are not observed).
    var openPins: () -> [Node] = { [] }
    /// The × of an open pin (a pin in a split closes with its split).
    var onClosePin: ((UUID) -> Void)? = nil
    /// "Close All" in the open pins row: every open pin closes (each stays pinned).
    var onCloseAllPins: (() -> Void)? = nil
    /// The switcher went (with a tab chosen or not).
    var onClosed: (() -> Void)? = nil
    /// The Private side was left (the page under the switcher stops being a private one when the lock is on).
    var onLeavePrivateSide: (() -> Void)? = nil
    let onSelect: (UUID) -> Void
    let onClose: (UUID) -> Void
    let onNewTab: () -> Void
    let onSpaces: () -> Void
    /// A Space chosen from the cloud tabs button's hold menu.
    let onSpace: (UUID) -> Void
    let onSettings: () -> Void
    let onDismiss: () -> Void
    /// Opens the page a Snapshot was taken from in a new tab.
    var onOpenLive: ((UUID) -> Void)? = nil

    var chooseDestination: (CardSource, PinPopoverView.Mode, @escaping (PageOrganization) -> Void) -> Void = { _, _, _ in }
    var performOrganization: (CardSource, PageOrganization) -> CardPlacementResult = { _, _ in .refused(.changed) }

    @AccessibilityFocusState private var focusedCard: UUID?
    @AccessibilityFocusState private var focusEmpty: Bool
    // Each neighbouring page has its own scroll anchor before it comes on screen.
    @State private var centres: [UUID?: UUID] = [:]
    @Environment(\.layoutDirection) private var layoutDirection
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @GestureState private var spaceGestureActive = false
    @State private var tracksSpaceDrag = false
    @State private var spaceTravel: CGFloat = 0
    @State private var previewSpaceID: UUID?
    @State private var jumpFrom: UUID?
    @State private var settlingSpace = false
    @State private var spaceFeedback = 0
    @State private var dragging: UUID?
    @State private var lift: CGFloat = 0
    /// The Spaces tip is due and showing.
    @State private var showsTip = false
    /// The cloud tabs button's hold menu is open, and the Space under the finger as it slides.
    @State private var holdMenu = false
    @State private var hovered: UUID?
    @State private var rowFrames: [UUID: CGRect] = [:]
    /// When the finger came down on the cloud tabs button, and the timer that opens the menu if it stays.
    @State private var pressStarted: Date?
    @State private var holdTimer: DispatchWorkItem?
    @State private var pins: [Node] = []
    /// The system's side column on the folded iPhone Duo, when there is one: the bar's buttons stand in it.
    @State private var column: SideColumn? = SideColumn.lastKnown
    /// The Space whose tabs the deck shows (with several Spaces): the one the page on screen is in until another is chosen in the row above the +.
    @State private var shownSpaceID: UUID?

    var body: some View {
        let store = environment.store
        let isPrivate = state.isPrivate
        let filtersBySpace = choosesSpace
        let shown = shownSpace
        let tabs = deck(shown: shown, openPins: pins)
        let spaces = orderedSpaces
        let selected = filtersBySpace ? spaces.firstIndex { $0.id == shown } : nil
        let theme = SpaceTheme.theme(store.space(filtersBySpace ? shown : state.spaceID)?.themeID ?? "aurora")
        GeometryReader { geometry in
            // the grid when chosen, or by default wherever the window is large; the deck on a phone
            let large = AdaptiveLayout.make(size: geometry.size).isLarge
            let choice = environment.settings.tabSwitcherLayout
            let grid = choice == .grid || (choice == .automatic && large)
            let width = min(geometry.size.width * 0.68, 360)
            // (the toggle takes its room from the deck: in landscape the bar would otherwise go under the home indicator)
            let height = min(width * 1.9, (geometry.size.height - 50) * 0.62)
            ZStack {
                Group {
                    if isPrivate { Self.privateGround } else { Prism.ground(theme) }
                }
                .contentShape(Rectangle())
                .onTapGesture(perform: onDismiss)
                VStack(spacing: 0) {
                    modeToggle(privateCount: environment.privateLock.isLocked ? 0 : store.privateTabs.count, tabCount: isPrivate ? store.phoneTabs().count + pins.count : tabs.count)     // (a locked list does not say how long it is; the Tabs side says how many the other side has)
                        .padding(.top, 6)
                    if let selected {
                        spacePages(spaces, selected: selected, size: geometry.size, grid: grid, cardWidth: width, cardHeight: height)
                        spaceRow(spaces, selected: selected, width: geometry.size.width).padding(.bottom, 6)
                    } else {
                        switcherPage(tabs, key: nil, current: true, size: geometry.size, grid: grid, cardWidth: width, cardHeight: height)
                    }
                    if column == nil { bar }
                }
                if let column { columnBar(column, in: geometry) }
                if showsTip, let column {
                    columnTip(column, buttonTop: spacesButtonTop(column, in: geometry))
                } else if showsTip {
                    // the Spaces tip, pointing down at the cloud tabs button
                    VStack(alignment: .leading, spacing: 0) {
                        SpacesTipBubble(onClose: closeTip)
                            .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                            .shadow(color: .black.opacity(0.35), radius: 14, y: 6)
                        TipArrow().fill(Prism.void4).frame(width: 22, height: 10).padding(.leading, 32)
                    }
                    .padding(.leading, 9)
                    .padding(.bottom, 70)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomLeading)
                    .transition(.opacity.combined(with: .scale(scale: 0.9, anchor: .bottomLeading)))
                }
                if holdMenu { holdMenuView(maxHeight: column.map { geometry.size.height - spacesButtonTop($0, in: geometry) - 16 } ?? geometry.size.height - 120, column: column, buttonTop: column.map { spacesButtonTop($0, in: geometry) } ?? 0) }
            }
            .background(SideColumnReader(column: $column).ignoresSafeArea())
            .coordinateSpace(name: Self.coordinates)
        }
        .preferredColorScheme(.dark)
        .task {
            for await due in SpacesHoldTip().shouldDisplayUpdates { withAnimation(.easeOut(duration: 0.25)) { showsTip = due } }
        }
        // the tip shows once: seen and left behind, it does not come back on the next visit
        .onDisappear {
            if showsTip { SpacesHoldTip().invalidate(reason: .tipClosed); SpacesHoldTip.isDue = false }
            onClosed?()
        }
        // (sync may remove, rename or snooze a pin while the switcher is up)
        .onChange(of: store.revision) { pins = openPins() }
        .onAppear { pins = openPins() }
        .onChange(of: spaces.map(\.id)) { clearSpaceDrag() }
        .onChange(of: spaceGestureActive) { _, active in
            if !active && tracksSpaceDrag {
                withAnimation(pageAnimation) { clearSpaceDrag() }
            }
        }
        .sensoryFeedback(.selection, trigger: spaceFeedback)
    }

    // MARK: The deck

    private var shownPageKey: UUID? { choosesSpace ? shownSpace : nil }

    private func preferredCentre(in tabs: [Node]) -> UUID? {
        state.activeNodeID.flatMap { id in tabs.contains { $0.id == id } ? id : nil } ?? tabs.last?.id
    }

    private func centre(of tabs: [Node], key: UUID?, current: Bool) -> Binding<UUID?> {
        Binding(get: {
            centres[key]
        }, set: { id in
            if current, let id, tabs.contains(where: { $0.id == id }) { centres[key] = id }
        })
    }

    @ViewBuilder
    private func switcherPage(_ tabs: [Node], key: UUID?, current: Bool, size: CGSize, grid: Bool,
                              cardWidth: CGFloat, cardHeight: CGFloat) -> some View {
        let centre = centre(of: tabs, key: key, current: current)
        VStack(spacing: 0) {
            if tabs.isEmpty {
                Spacer(minLength: 12)
                if state.isPrivate { privateEmpty } else { empty.accessibilityFocused($focusEmpty) }
                Spacer(minLength: 12)
            } else if grid {
                gridView(tabs, size: size, centre: centre, current: current)
            } else {
                Spacer(minLength: 12)
                carousel(tabs, centre: centre, size: size, width: cardWidth, height: cardHeight, current: current)
                Spacer(minLength: 12)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .accessibilityHidden(!current)
        .allowsHitTesting(current && !tracksSpaceDrag)
        .onAppear { centres[key] = preferredCentre(in: tabs) }
        .onDisappear { if key != nil { centres[key] = nil } }
        .onChange(of: tabs.map(\.id)) { before, after in
            // The card in the middle was closed: its neighbour takes the middle.
            let activeCardAppeared = state.activeNodeID.map { !before.contains($0) && after.contains($0) } ?? false
            if before.isEmpty || activeCardAppeared {
                centres[key] = preferredCentre(in: tabs)
                return
            }
            guard let centred = centres[key], !after.contains(centred) else { return }
            let index = before.firstIndex(of: centred) ?? 0
            centres[key] = after.isEmpty ? nil : after[min(index, after.count - 1)]
        }
    }

    private func carousel(_ tabs: [Node], centre: Binding<UUID?>, size: CGSize, width: CGFloat, height: CGFloat,
                          current: Bool) -> some View {
        // A little overlap with two cards, more with a larger deck.
        let overlap = width * (tabs.count > 2 ? 0.6 : 0.24)
        return ScrollView(.horizontal, showsIndicators: false) {
            LazyHStack(alignment: .top, spacing: -overlap) {
                let focus = tabs.firstIndex { $0.id == centre.wrappedValue } ?? tabs.count - 1
                ForEach(Array(tabs.enumerated()), id: \.element.id) { index, tab in
                    card(tab, index: index, width: width, height: height, offFocus: index - focus,
                         titleWidth: index == focus ? width : width - overlap - 8)
                        .id(tab.id)
                        .zIndex(-Double(abs(index - focus)))
                        .scrollTransition(.interactive, axis: .horizontal) { content, phase in
                            content.scaleEffect(phase.isIdentity ? 1 : 0.96)
                        }
                }
            }
            .scrollTargetLayout()
            .padding(.horizontal, (size.width - width) / 2)
        }
        .scrollTargetBehavior(.viewAligned(limitBehavior: .never))
        .scrollPosition(id: centre, anchor: .center)
        .frame(width: size.width, height: height + 34)
        .clipped()
        .accessibilityIdentifier(current ? "tabSwitcher" : "")
        .accessibilityLabel("Tabs")
        .accessibilityValue("Carousel")
        .accessibilityHidden(!current)
    }

    /// What the deck holds (see `SwitcherDeck`).
    private func deck(shown: UUID, openPins: [Node]) -> [Node] {
        SwitcherDeck.cards(store: environment.store, isPrivate: state.isPrivate, filtersBySpace: choosesSpace, shown: shown, openPins: openPins)
    }

    /// Whether a card is a pin or a Favorite (its × and its menu close it without deleting it).
    private func isPin(_ tab: Node) -> Bool { SwitcherDeck.isPin(tab) }

    /// The pin (a star for a Favorite) in the row of a pin's name, after the name (owner, 2026-12-02: it was on the corner of the picture; it belongs in the row of the name).
    @ViewBuilder
    private func pinSign(_ tab: Node) -> some View {
        if isPin(tab) {
            Image(systemName: tab.section == .favorite ? "star.fill" :
                      (environment.store.isAsleep(tab) ? "moon.zzz.fill" : "pin.fill"))
                .font(.caption2.weight(.semibold))
                .foregroundStyle(Prism.ink2)
                .accessibilityHidden(true)
        }
    }

    private func pinWord(_ tab: Node) -> String? {
        if tab.section == .pinned, environment.store.isAsleep(tab) { return "Snoozed pin" }
        return switch tab.section {
        case .pinned: "Pinned"
        case .favorite: "Favorite"
        case .today: nil
        }
    }

    /// What a held card offers: open it, close it (a pin or Favorite stays pinned), and with several open pins close them all.
    @ViewBuilder
    private func cardMenu(_ tab: Node) -> some View {
        Button("Open", systemImage: "arrow.up.forward.square") { onSelect(tab.id) }
        if tab.capture != nil, let onOpenLive {
            Button("Open Live Page in New Tab", systemImage: "safari") { onOpenLive(tab.id) }
        }
        organizationActions(tab)
        if isPin(tab) {
            Button("Close (Stays Pinned)", systemImage: "xmark", role: .destructive) { closePin(tab.id) }
            if pins.count > 1, onCloseAllPins != nil {
                Button("Close All Pins", systemImage: "xmark.circle", role: .destructive, action: closeAllPins)
            }
        } else {
            Button("Close Tab", systemImage: "xmark", role: .destructive) { close(tab.id) }
        }
    }

    @ViewBuilder
    private func organizationActions(_ tab: Node, accessibility: Bool = false) -> some View {
        let source = CardSource(tab)
        let store = environment.store
        let elsewhere = environment.pagesShownOutside(state)
        if let reason = store.cardRefusal(source, shownElsewhere: elsewhere) {
            if !accessibility && reason != .privatePage { Button(reason.rawValue) {}.disabled(true) }
        } else {
            let menu = PageOrganizationMenu(node: tab, store: store, shownElsewhere: elsewhere,
                                            displayedSpace: shownSpace, choosePin: {
                chooseDestination(source, .pin) { organize(source, $0) }
            }, chooseSnooze: {
                chooseDestination(source, .snooze) { organize(source, $0) }
            }, perform: { organize(source, $0) })
            if accessibility {
                AccessibleRowActions(items: menu.items)
            } else {
                ForEach(menu.items) { RowActionNative(item: $0) }
            }
        }
    }

    private func organize(_ source: CardSource, _ action: PageOrganization) {
        let before = deck(shown: shownSpace, openPins: pins)
        guard performOrganization(source, action) == .applied else { return }
        pins = openPins()
        let after = deck(shown: shownSpace, openPins: pins)
        let index = before.firstIndex { $0.id == source.id } ?? 0
        let centre = after.contains { $0.id == source.id } ? source.id : (after.isEmpty ? nil : after[min(index, after.count - 1)].id)
        centres[shownPageKey] = centre
        focusedCard = centre
        focusEmpty = after.isEmpty
    }

    // MARK: Private or not

    /// What private tabs are shown on: darker than any Space's colours, so the switcher says which side it is on at a glance.
    static var privateGround: some View {
        LinearGradient(colors: [Color(hex: 0x241A4A), Color(hex: 0x0B0914)], startPoint: .top, endPoint: .bottom).ignoresSafeArea()
    }

    /// The switch between the private tabs and the others, at the top (the bar at the bottom stays as it is).
    private func modeToggle(privateCount: Int, tabCount: Int) -> some View {
        HStack(spacing: 4) {
            segment(privateCount > 0 ? "Private · \(privateCount)" : "Private", selected: state.isPrivate, id: "modePrivate") { setPrivate(true) }
            segment(tabCount == 1 ? "1 Tab" : "\(tabCount) Tabs", selected: !state.isPrivate, id: "modeTabs") { setPrivate(false) }
        }
        .padding(4)
        .background(.white.opacity(0.1), in: Capsule())
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("modeToggle")
    }

    private func segment(_ title: String, selected: Bool, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.subheadline.weight(.semibold))
                .foregroundStyle(selected ? Prism.ink0 : Prism.ink2)
                .padding(.horizontal, 18)
                .frame(minWidth: 96)
                .frame(minHeight: 34)
                .background(selected ? .white.opacity(0.2) : .clear, in: Capsule())
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier(id)
    }

    private func setPrivate(_ on: Bool) {
        guard on != state.isPrivate else { return }
        // With Locked Private Browsing closed the Private side opens once the person has unlocked it (backing out of Face ID leaves the switcher as it was).
        let lock = environment.privateLock
        if on, lock.isLocked {
            Task { if await lock.unlock() { showSide(true) } }
            return
        }
        showSide(on)
    }

    private func showSide(_ on: Bool) {
        withAnimation(.easeInOut(duration: 0.2)) {
            state.isPrivate = on
            if !on { onLeavePrivateSide?() }          // (the page under the switcher changes first: it is the one the deck centres)
            let tabs = deck(shown: shownSpace, openPins: pins)
            centres[shownPageKey] = preferredCentre(in: tabs)
        }
    }

    private var privateEmpty: some View {
        VStack(spacing: 10) {
            Image(systemName: "hand.raised.fill").font(.system(size: 38)).foregroundStyle(Prism.ink2)
            Text("Private Browsing").font(.headline).foregroundStyle(Prism.ink0)
            Text("Private tabs aren't saved or synced to your computer. Their cookies and website data are erased when you close the last one, or when Crescent quits.")
                .font(.subheadline).foregroundStyle(Prism.ink2)
                .multilineTextAlignment(.center)
            Text("Tap + to open a private tab.").font(.subheadline.weight(.semibold)).foregroundStyle(Prism.ink1)
                .padding(.top, 4)
        }
        .padding(32)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("noPrivateTabs")
    }

    // MARK: Grid

    /// Cards in columns, scrolled up and down (Settings › Tab Switcher › Grid, or by default on a large window), each about the size of a card on a normal iPhone (a
    /// little larger on a big screen), as tall as they are wide and a third: two columns on a phone, at most four anywhere, and an even number when the window is
    /// wider than it is tall (the fold of the unfolded Duo then falls between columns).
    private func gridView(_ tabs: [Node], size: CGSize, centre: Binding<UUID?>, current: Bool) -> some View {
        let spacing: CGFloat = Self.gridSpacing, side: CGFloat = Self.gridSide
        let columns = Self.gridColumns(forWidth: size.width, height: size.height)
        let cardWidth = Self.gridCardWidth(forWidth: size.width, height: size.height)
        let cardHeight = cardWidth * 1.3
        return ScrollView(.vertical, showsIndicators: false) {
            LazyVGrid(columns: Array(repeating: GridItem(.fixed(cardWidth), spacing: spacing), count: columns), spacing: 18) {
                ForEach(Array(tabs.enumerated()), id: \.element.id) { index, tab in
                    gridCard(tab, index: index, width: cardWidth, height: cardHeight).id(tab.id)
                }
            }
            .scrollTargetLayout()
            .padding(.horizontal, side)
            .padding(.vertical, 14)
            .frame(maxWidth: .infinity)
        }
        .scrollPosition(id: centre, anchor: .center)
        .accessibilityIdentifier(current ? "tabSwitcher" : "")
        .accessibilityLabel("Tabs")
        .accessibilityValue("Grid")
        .accessibilityHidden(!current)
    }

    static let gridSpacing: CGFloat = 16
    static let gridSide: CGFloat = 20
    /// The smallest a card is let get: a little over a normal iPhone's (167 pt wide on a 390 pt screen), so a big screen shows fewer, not smaller, cards.
    static let gridMinimumCard: CGFloat = 190
    static let gridMaxColumns = 4

    /// How many columns fit a window: as many as keep a card at least 190 pt wide, between two and four; in a window wider than it is tall an even number. A phone
    /// on its side (under 500 pt tall) keeps its smaller cards, up to six, as a card as tall as it is wide and a third would not fit it.
    static func gridColumns(forWidth width: CGFloat, height: CGFloat) -> Int {
        if height < AdaptiveLayout.shortHeight {
            let fit = Int(((width - gridSide * 2 + gridSpacing) / (140 + gridSpacing)).rounded(.down))
            return min(6, max(2, fit - fit % 2))
        }
        let fit = Int(((width - gridSide * 2 + gridSpacing) / (gridMinimumCard + gridSpacing)).rounded(.down))
        let columns = width > height ? fit - fit % 2 : fit
        return min(gridMaxColumns, max(2, columns))
    }

    static func gridCardWidth(forWidth width: CGFloat, height: CGFloat) -> CGFloat {
        let columns = CGFloat(gridColumns(forWidth: width, height: height))
        return max(80, (width - gridSide * 2 - gridSpacing * (columns - 1)) / columns)
    }

    private func gridCard(_ tab: Node, index: Int, width: CGFloat, height: CGFloat) -> some View {
        let active = tab.id == state.activeNodeID
        return VStack(spacing: 8) {
            picture(tab, width: width, height: height)
                .contentShape(RoundedRectangle(cornerRadius: Prism.Radius.card, style: .continuous))
                .onTapGesture { onSelect(tab.id) }
                .accessibilityElement(children: .ignore)
                .accessibilityAddTraits(.isButton)
                .accessibilityAction { onSelect(tab.id) }
                .accessibilityLabel(tab.displayTitle)
                .accessibilityValue([pinWord(tab), environment.store.placeLabel(of: tab), URLResolver.displayHost(tab.url)].compactMap { $0 }.joined(separator: ", "))
                .accessibilityAddTraits(active ? .isSelected : [])
                .accessibilityIdentifier("tabCard-\(index)")
                .accessibilityAction(named: "Close") { close(tab.id) }
                .overlay(
                    RoundedRectangle(cornerRadius: Prism.Radius.card, style: .continuous)
                        .strokeBorder(active ? Prism.accent : .white.opacity(0.12), lineWidth: active ? 2.5 : 1)
                        .allowsHitTesting(false)
                )
                .overlay(alignment: .topTrailing) {
                    Button { close(tab.id) } label: {
                        Image(systemName: "xmark")
                            .font(.system(size: 12, weight: .bold)).foregroundStyle(.white)
                            .frame(width: 26, height: 26)
                            .background(.black.opacity(0.55), in: Circle())
                            .padding(7)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Close \(tab.displayTitle)")
                    .accessibilityHint(isPin(tab) ? "It stays pinned" : "")
                    .accessibilityIdentifier("closeCard-\(index)")
                }
                .shadow(color: .black.opacity(0.35), radius: 10, y: 5)
                .contextMenu { cardMenu(tab) }
                .accessibilityActions { organizationActions(tab, accessibility: true) }
                .accessibilityFocused($focusedCard, equals: tab.id)
            HStack(spacing: 6) {
                spaceMark(tab, size: 16)
                SiteTile(url: tab.url, title: tab.displayTitle, size: 16)
                if tab.capture != nil { Image(systemName: "camera.viewfinder").font(.caption2.weight(.semibold)).foregroundStyle(Prism.ink2) }
                Text(tab.displayTitle)
                    .font(.footnote.weight(.semibold))
                    .foregroundStyle(Prism.ink0)
                    .lineLimit(1)
                pinSign(tab)
            }
            .frame(width: width)
            .accessibilityHidden(true)
        }
    }

    // MARK: Cards

    /// `offFocus`: where the card is from the one in the middle (negative: to its left). `titleWidth`: how much of the card shows from under
    /// its neighbour, so its title sits on that part (the left end for cards on the left, the right end for cards on the right).
    private func card(_ tab: Node, index: Int, width: CGFloat, height: CGFloat, offFocus: Int, titleWidth: CGFloat) -> some View {
        let active = tab.id == state.activeNodeID
        let lifted = dragging == tab.id ? min(0, lift) : 0
        return VStack(spacing: 10) {
            HStack(spacing: 7) {
                if !choosesSpace { spaceMark(tab, size: 18) }
                SiteTile(url: tab.url, title: tab.displayTitle, size: 18)
                if tab.capture != nil { Image(systemName: "camera.viewfinder").font(.caption.weight(.semibold)).foregroundStyle(Prism.ink2) }
                Text(tab.displayTitle)
                    .font(.footnote.weight(.semibold))
                    .foregroundStyle(Prism.ink0)
                    .lineLimit(1)
                pinSign(tab)
            }
            .frame(width: max(titleWidth, 26), alignment: .leading)
            .frame(width: width, alignment: offFocus > 0 ? .trailing : .leading)
            .accessibilityHidden(true)
            // A tap, not a Button: inside the scrolling deck (and beside the swipe-up gesture) a Button could take a quick swipe for a
            // tap and pick a card. A tap gesture fires only for a touch that did not move. Still a button to VoiceOver.
            picture(tab, width: width, height: height)
                .contentShape(RoundedRectangle(cornerRadius: Prism.Radius.card, style: .continuous))
                .onTapGesture { onSelect(tab.id) }
                .accessibilityElement(children: .ignore)
                .accessibilityAddTraits(.isButton)
                .accessibilityAction { onSelect(tab.id) }
                .overlay(
                    RoundedRectangle(cornerRadius: Prism.Radius.card, style: .continuous)
                        .strokeBorder(active ? Prism.accent : .white.opacity(0.12), lineWidth: active ? 2.5 : 1)
                )
                .shadow(color: .black.opacity(0.5), radius: 18, x: offFocus < 0 ? 6 : offFocus > 0 ? -6 : 0, y: 8)   // over the card behind
                .contextMenu { cardMenu(tab) }
                .accessibilityActions { organizationActions(tab, accessibility: true) }
                .accessibilityFocused($focusedCard, equals: tab.id)
                .accessibilityLabel(tab.displayTitle)
                .accessibilityValue([pinWord(tab), environment.store.placeLabel(of: tab), tab.capture != nil ? "Snapshot, \(URLResolver.displayHost(tab.url))" : URLResolver.displayHost(tab.url)].compactMap { $0 }.joined(separator: ", "))
                .accessibilityAddTraits(active ? .isSelected : [])
                .accessibilityIdentifier("tabCard-\(index)")
                .accessibilityAction(named: "Close") { close(tab.id) }
        }
        .offset(y: lifted)
        .opacity(1 + Double(lifted) / 360)
        .simultaneousGesture(
            DragGesture(minimumDistance: 18)
                .onChanged { value in
                    guard abs(value.translation.height) > abs(value.translation.width) else { return }
                    dragging = tab.id
                    lift = value.translation.height
                }
                .onEnded { value in
                    defer { dragging = nil; lift = 0 }
                    if dragging == tab.id, value.translation.height < -110 || value.predictedEndTranslation.height < -260 { close(tab.id) }
                }
        )
        .animation(.spring(duration: 0.3), value: lifted)
    }

    /// The Space a tab is in, as its icon on the Space's colours: told apart at a glance, even on a card mostly under its neighbour. Not shown with only one Space.
    @ViewBuilder
    private func spaceMark(_ tab: Node, size: CGFloat) -> some View {
        if environment.store.placeLabel(of: tab) != nil, let id = tab.spaceID, let space = environment.store.space(id) {
            SpaceBadge(space: space, size: size)
        }
    }

    /// "Studio · Work" over the foot of a card.
    @ViewBuilder
    private func placeLabel(_ tab: Node) -> some View {
        if let label = environment.store.placeLabel(of: tab) {
            Text(label)
                .font(.caption2.weight(.semibold))
                .foregroundStyle(.white)
                .lineLimit(1)
                .padding(.horizontal, 9).padding(.vertical, 5)
                .background(.black.opacity(0.55), in: Capsule())
                .padding(8)
                .accessibilityHidden(true)
        }
    }

    @ViewBuilder
    private func picture(_ tab: Node, width: CGFloat, height: CGFloat) -> some View {
        ZStack {
            if let image = snapshots.image(for: tab.id) {
                Color(uiColor: TabSnapshots.pageGround)
                Image(uiImage: image)
                    .resizable()
                    .scaledToFill()
                    .frame(width: width, height: height, alignment: .top)
            } else {
                Prism.ink0
                VStack(spacing: 14) {
                    SiteTile(url: tab.url, title: tab.displayTitle, size: 64)
                    Text(tab.url == nil ? "New Tab" : URLResolver.displayHost(tab.url))
                        .font(.subheadline.weight(.medium))
                        .foregroundStyle(Prism.void4)
                        .lineLimit(1)
                }
                .padding(20)
            }
        }
        .frame(width: width, height: height)
        .clipShape(RoundedRectangle(cornerRadius: Prism.Radius.card, style: .continuous))
        .overlay(alignment: .bottomLeading) { if !choosesSpace { placeLabel(tab) } }
    }

    /// Closes a card: a tab closes; a pin or Favorite is unloaded and stays pinned (a pin in a split closes with its split).
    private func close(_ id: UUID) {
        if environment.store.node(id).map(isPin) == true { closePin(id); return }
        withAnimation(.spring(duration: 0.3)) {
            keepWindowSpace()
            onClose(id)
            pins = openPins()
        }
    }

    /// The close that a pin's card promises, "stays pinned": only ever for a node that still is a pin or a Favorite. One that was unpinned meanwhile (in another window,
    /// or by sync) is a tab now, and closing it would archive it: the deck is drawn again instead.
    private func closePin(_ id: UUID) {
        withAnimation(.spring(duration: 0.3)) {
            keepWindowSpace()
            if environment.store.node(id).map(isPin) == true {
                if let onClosePin { onClosePin(id) } else { onClose(id) }
            }
            pins = openPins()
        }
    }

    /// The window's Space is the one the switcher shows when a card is closed: the window lands on another tab of that Space, or on none (see `closeTab`).
    private func keepWindowSpace() {
        if choosesSpace { state.spaceID = shownSpace }
    }

    private func closeAllPins() {
        withAnimation(.spring(duration: 0.3)) {
            keepWindowSpace()
            onCloseAllPins?()
            pins = openPins()
        }
    }

    private var empty: some View {
        VStack(spacing: 10) {
            Image(systemName: "square.on.square.dashed").font(.system(size: 40)).foregroundStyle(Prism.ink2)
            Text("No open tabs").font(.headline).foregroundStyle(Prism.ink0)
            Text(choosesSpace ? "None are open on this phone in this Space. Tap + to open one here, or open a pin from your Spaces." : "Tap + to open one, or open a pin from your Spaces.")
                .font(.subheadline).foregroundStyle(Prism.ink2)
                .multilineTextAlignment(.center)
        }
        .padding(32)
        .accessibilityIdentifier("noTabs")
    }

    // MARK: The Spaces

    /// With several Spaces (and not on the Private side) the deck is one Space's: the one shown.
    private var choosesSpace: Bool { !state.isPrivate && environment.store.spaces.count > 1 }

    /// The Space the deck shows: the one chosen in the row, else the one the page on screen is in, else the window's.
    private var shownSpace: UUID {
        let store = environment.store
        if let id = shownSpaceID, store.space(id) != nil { return id }
        if let id = state.activeNodeID.flatMap(store.node)?.spaceID, store.space(id) != nil { return id }
        return state.spaceID
    }

    private var orderedSpaces: [Space] {
        let store = environment.store
        return store.profiles.flatMap { store.spaces(in: $0.id) }
    }

    private var pageAnimation: Animation {
        reduceMotion ? .easeInOut(duration: 0.2) : .spring(response: 0.34, dampingFraction: 0.9)
    }

    private var rightToLeft: Bool { layoutDirection == .rightToLeft }

    private func spacePages(_ spaces: [Space], selected: Int, size: CGSize, grid: Bool,
                            cardWidth: CGFloat, cardHeight: CGFloat) -> some View {
        let position = CGFloat(selected) + spaceTravel
        let direction = SpacePager.direction(rightToLeft: rightToLeft)
        let jump = jumpFrom.flatMap { id in spaces.firstIndex { $0.id == id } }
        // During a tap across several Spaces only the two endpoints take part in the slide.
        let pages = jump.map { [$0, selected] } ?? Array(max(0, selected - 1)...min(spaces.count - 1, selected + 1))
        return ZStack {
            ForEach(pages.map { spaces[$0] }) { space in
                let index = spaces.firstIndex { $0.id == space.id } ?? selected
                let distance = min(1, max(-1, CGFloat(index - selected)))
                let offset = (distance - spaceTravel) * size.width * direction
                let arrival = jump.map { selected > $0 ? size.width * direction : -size.width * direction }
                let transition: AnyTransition = if index == selected, let arrival {
                    reduceMotion ? .opacity : .offset(x: arrival)
                } else { .identity }
                switcherPage(deck(shown: space.id, openPins: pins), key: space.id, current: index == selected,
                             size: size, grid: grid, cardWidth: cardWidth, cardHeight: cardHeight)
                    .offset(x: reduceMotion ? 0 : offset)
                    .opacity(reduceMotion ? SpacePager.progress(of: index, at: position) : 1)
                    .transition(transition)
            }
        }
        .clipped()
    }

    /// The Space row is the pager's touch target. The deck and grid keep their own gestures.
    private func spaceRow(_ spaces: [Space], selected: Int, width: CGFloat) -> some View {
        let store = environment.store
        let selectedID = spaces[selected].id
        let position = CGFloat(selected) + spaceTravel
        let label = store.space(previewSpaceID ?? selectedID).flatMap { store.placeLabel(ofSpace: $0) }
        let row = HStack(spacing: 10) {
            ForEach(Array(spaces.enumerated()), id: \.element.id) { index, space in
                if index > 0 && spaces[index - 1].profileID != space.profileID {
                    Rectangle().fill(.white.opacity(0.2)).frame(width: 1, height: 22).padding(.horizontal, 2)
                        .accessibilityHidden(true)
                }
                let progress = SpacePager.progress(of: index, at: position)
                Button { settleSpace(from: selectedID, to: space.id, spaces: spaces) } label: {
                    SpaceBadge(space: space, size: 38)
                        .overlay(Circle().strokeBorder(.white.opacity(0.95 * progress), lineWidth: 2.5).padding(-4))
                        .opacity(0.58 + 0.42 * progress)
                        .frame(width: 46, height: 46)
                        .contentShape(Circle())
                }
                .buttonStyle(.plain)
                .id(space.id)
                .accessibilityLabel(space.name)
                .accessibilityAddTraits(index == selected ? .isSelected : [])
                .accessibilityIdentifier("switcherSpace-\(space.name)")
            }
        }
        return VStack(spacing: 2) {
            ScrollViewReader { proxy in
                ViewThatFits(in: .horizontal) {
                    row.padding(.horizontal, 18).fixedSize(horizontal: true, vertical: false)
                        .frame(maxWidth: .infinity)
                    ScrollView(.horizontal, showsIndicators: false) {
                        row.padding(.horizontal, max(18, width / 2 - 23))
                    }
                    .scrollDisabled(true)
                }
                .onAppear { proxy.scrollTo(selectedID, anchor: .center) }
                .onChange(of: selectedID) { _, new in
                    withAnimation(reduceMotion ? nil : pageAnimation) { proxy.scrollTo(new, anchor: .center) }
                }
            }
            .frame(height: 50)
            if let label {
                Text(label).font(.caption.weight(.semibold)).foregroundStyle(Prism.ink1).lineLimit(1)
                    .accessibilityIdentifier("switcherSpaceName")
            }
        }
        .frame(maxWidth: .infinity)
        .contentShape(Rectangle())
        .highPriorityGesture(spaceGesture(spaces, selected: selected, width: width))
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Spaces")
        .accessibilityValue(store.placeLabel(ofSpace: spaces[selected]) ?? spaces[selected].name)
        .accessibilityAdjustableAction { adjustment in
            let step: Int
            switch adjustment {
            case .increment: step = 1
            case .decrement: step = -1
            @unknown default: return
            }
            let destination = selected + step
            if spaces.indices.contains(destination) { settleSpace(from: selectedID, to: spaces[destination].id, spaces: spaces) }
        }
        .accessibilityIdentifier("switcherSpaces")
    }

    private func spaceGesture(_ spaces: [Space], selected: Int, width: CGFloat) -> some Gesture {
        DragGesture(minimumDistance: 10, coordinateSpace: .global)
            .updating($spaceGestureActive) { _, active, _ in active = true }
            .onChanged { value in
                let x = value.translation.width
                guard !settlingSpace, tracksSpaceDrag || abs(x) > abs(value.translation.height) else { return }
                tracksSpaceDrag = true
                spaceTravel = SpacePager.position(translation: x, width: width, index: selected, count: spaces.count,
                                                  rightToLeft: rightToLeft)
                let threshold = SpacePager.target(translation: x, velocity: 0, width: width, index: selected,
                                                  count: spaces.count, rightToLeft: rightToLeft)
                let preview = threshold == selected ? nil : spaces[threshold].id
                if preview != previewSpaceID {
                    previewSpaceID = preview
                    spaceFeedback += 1
                }
            }
            .onEnded { value in
                guard tracksSpaceDrag else { return }
                let target = SpacePager.target(translation: value.translation.width, velocity: value.velocity.width,
                                               width: width, index: selected, count: spaces.count, rightToLeft: rightToLeft)
                settleSpace(from: spaces[selected].id, to: spaces[target].id, spaces: spaces)
            }
    }

    private func clearSpaceDrag() {
        tracksSpaceDrag = false
        spaceTravel = 0
        previewSpaceID = nil
    }

    private func settleSpace(from source: UUID, to destination: UUID, spaces: [Space]) {
        guard !settlingSpace, source == shownSpace, let from = spaces.firstIndex(where: { $0.id == source }),
              let to = spaces.firstIndex(where: { $0.id == destination }),
              environment.store.space(destination) != nil else {
            clearSpaceDrag()
            return
        }
        guard from != to || tracksSpaceDrag else { return }
        settlingSpace = true
        withAnimation(pageAnimation, completionCriteria: .removed) {
            clearSpaceDrag()
            if abs(to - from) > 1 { jumpFrom = source }
            if from != to {
                shownSpaceID = destination
                state.spaceID = destination
            }
        } completion: {
            jumpFrom = nil
            settlingSpace = false
            spaceFeedback += 1
            if from != to {
                if abs(to - from) == 1 { centres[source] = preferredCentre(in: deck(shown: source, openPins: pins)) }
                let space = spaces[to]
                UIAccessibility.post(notification: .announcement,
                                     argument: environment.store.placeLabel(ofSpace: space) ?? space.name)
            }
        }
    }

    // MARK: Bar

    /// The cloud tabs button: a tap opens the Spaces page. A touch and hold opens the menu of every Space *above* the button, so the finger
    /// never covers it: slide up without lifting and let go on a Space to open it, or lift and tap one.
    private var spacesButton: some View {
        CloudTabsGlyph(size: 46 * 0.4)
            .frame(width: 46, height: 46)
            .background(.white.opacity(holdMenu ? 0.24 : 0.12), in: Circle())
            .foregroundStyle(Prism.ink0)
            .contentShape(Circle())
            // One touch does both: lifted quickly it is a tap (the Spaces page); held, the menu opens and the same touch slides through
            // it. (SwiftUI's long press sequenced before a drag would swallow the tap.)
            .gesture(
                DragGesture(minimumDistance: 0, coordinateSpace: .named(Self.coordinates))
                    .onChanged { drag in
                        if pressStarted == nil {
                            pressStarted = Date()
                            let opening = DispatchWorkItem { if pressStarted != nil && !holdMenu { openHoldMenu() } }
                            holdTimer = opening
                            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35, execute: opening)
                        }
                        if holdMenu { hovered = space(at: drag.location) }
                    }
                    .onEnded { drag in
                        holdTimer?.cancel()
                        holdTimer = nil
                        let held = pressStarted.map { Date().timeIntervalSince($0) >= 0.35 } ?? false
                        pressStarted = nil
                        if holdMenu, held {
                            // let go on a Space: open it; anywhere else, the menu stays open for a tap
                            if let id = space(at: drag.location) { choose(id) } else { hovered = nil }
                        } else if !holdMenu, hypot(drag.translation.width, drag.translation.height) < 20 {
                            openSpacesPanel()
                        }
                    }
            )
            .accessibilityElement()
            .accessibilityLabel("Spaces")
            .accessibilityHint("Touch and hold for every Space")
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { openSpacesPanel() }
            .accessibilityAction(named: "Every Space") { openHoldMenu() }
            .accessibilityIdentifier("spacesButton")
    }

    static let coordinates = "switcher"

    /// A tap on the cloud tabs button: the Spaces panel opens on the Space the switcher is showing (this phone's tabs of that Space, and the pins and other devices' pages
    /// beside them), not on the one the person last looked at (which the panel's own swipes can change while the switcher stays as it was).
    private func openSpacesPanel() {
        if choosesSpace { state.spaceID = shownSpace }
        onSpaces()
    }

    private func space(at point: CGPoint) -> UUID? { rowFrames.first { $0.value.contains(point) }?.key }

    private func openHoldMenu() {
        UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        withAnimation(.spring(duration: 0.25, bounce: 0.2)) { holdMenu = true }
        usedTheHold()
    }

    private func choose(_ id: UUID) {
        withAnimation(.easeOut(duration: 0.15)) { holdMenu = false }
        hovered = nil
        onSpace(id)
    }

    private func closeHoldMenu() {
        withAnimation(.easeOut(duration: 0.15)) { holdMenu = false }
        hovered = nil
    }

    /// The bar's three buttons in the folded phone's side column, in the order they have along the bottom turned to run top to bottom (the cloud tabs button, the +,
    /// Settings), gathered at the end of the column away from the camera, as the page's rail is. The column is outside the switcher's safe area: placed by its own measure.
    private func columnBar(_ column: SideColumn, in geometry: GeometryProxy) -> some View {
        VStack(spacing: Self.columnGap) {
            spacesButton
            ChromePlusButton(isPrivate: state.isPrivate, vertical: true, action: onNewTab)
                .accessibilityIdentifier("switcherNewTab")
            ChromeCircleButton(systemImage: "gearshape", label: "Settings", action: onSettings)
                .accessibilityIdentifier("openSettings")
        }
        .frame(width: column.width, height: Self.columnGroupHeight)
        .position(x: column.onLeft ? -column.width / 2 : geometry.size.width + column.width / 2,
                  y: spacesButtonTop(column, in: geometry) + Self.columnGroupHeight / 2)
    }

    static let columnGap: CGFloat = 14
    /// The cloud tabs button (46), the + (92) and Settings (46), with a gap between each.
    static let columnGroupHeight: CGFloat = 46 + 92 + 46 + 2 * 14

    /// Where the cloud tabs button stands, in the switcher's own coordinates (the window's, less the safe-area top the switcher begins under): the top of the group
    /// of three. The tip and the hold menu line up with it.
    private func spacesButtonTop(_ column: SideColumn, in geometry: GeometryProxy) -> CGFloat {
        column.groupTop(height: Self.columnGroupHeight) - geometry.safeAreaInsets.top
    }

    /// The Spaces tip beside the column, pointing at the cloud tabs button at its head.
    private func columnTip(_ column: SideColumn, buttonTop: CGFloat) -> some View {
        HStack(alignment: .top, spacing: 0) {
            if column.onLeft { TipArrow().fill(Prism.void4).frame(width: 22, height: 10).rotationEffect(.degrees(90)).frame(width: 10, height: 22).padding(.top, 12) }
            SpacesTipBubble(onClose: closeTip)
                .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                .shadow(color: .black.opacity(0.35), radius: 14, y: 6)
            if !column.onLeft { TipArrow().fill(Prism.void4).frame(width: 22, height: 10).rotationEffect(.degrees(-90)).frame(width: 10, height: 22).padding(.top, 12) }
        }
        .padding(column.onLeft ? .leading : .trailing, 6)
        .padding(.top, max(6, buttonTop - 12))                       // (its arrow, 12 pt down it, is level with the middle of the cloud tabs button)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: column.onLeft ? .topLeading : .topTrailing)
        .transition(.opacity)
    }

    /// Every Space, grouped by Profile, in a menu standing above the cloud tabs button (beside the column, level with its head, when the button is in the
    /// folded phone's side column); more Spaces than there is room for scroll in it.
    private func holdMenuView(maxHeight: CGFloat, column: SideColumn?, buttonTop: CGFloat) -> some View {
        let store = environment.store
        let rows = store.spaces.count * 46 + store.profiles.count * 30 + 6
        let corner: Alignment = column.map { $0.onLeft ? .topLeading : .topTrailing } ?? .bottomLeading
        return ZStack(alignment: corner) {
            Color.black.opacity(0.001)                      // a tap outside closes it (the side column too)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: closeHoldMenu)
                .accessibilityHidden(true)
            ScrollView(.vertical) { VStack(alignment: .leading, spacing: 0) {
                ForEach(store.profiles) { profile in
                    Text(store.profiles.count > 1 ? "\(profile.name) Profile".uppercased() : "SPACES")
                        .font(.caption2.weight(.bold)).foregroundStyle(Prism.ink2)
                        .padding(.horizontal, 14).padding(.top, 10).padding(.bottom, 4)
                    ForEach(store.spaces(in: profile.id)) { space in
                        let lit = hovered == space.id
                        Button { choose(space.id) } label: {
                            HStack(spacing: 10) {
                                SpaceGlyph(symbol: space.symbol, size: 13).foregroundStyle(.white)
                                    .frame(width: 28, height: 28)
                                    .background(SpaceTheme.theme(space.themeID).gradient, in: RoundedRectangle(cornerRadius: 8, style: .continuous))
                                Text(space.name).font(.body.weight(.medium)).foregroundStyle(Prism.ink0).lineLimit(1)
                                Spacer(minLength: 8)
                                if space.id == state.spaceID { Image(systemName: "checkmark").font(.footnote.weight(.semibold)).foregroundStyle(Prism.ink2) }
                            }
                            .padding(.horizontal, 14)
                            .frame(height: 46)
                            .background(lit ? Prism.accent.opacity(0.55) : .clear)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .background(GeometryReader { geometry in
                            Color.clear.preference(key: RowFrames.self, value: [space.id: geometry.frame(in: .named(Self.coordinates))])
                        })
                        .accessibilityLabel(space.name)
                        .accessibilityIdentifier("holdSpace-\(space.name)")
                    }
                }
            }
            .padding(.bottom, 6) }
            .scrollBounceBehavior(.basedOnSize)
            .frame(width: 250, height: min(CGFloat(rows), max(160, maxHeight)))
            .background(Prism.void4, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
            .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
            .shadow(color: .black.opacity(0.45), radius: 18, y: 8)
            .padding(column == nil ? .leading : (column!.onLeft ? .leading : .trailing), column == nil ? 16 : 8)
            .padding(column == nil ? .bottom : .top, column == nil ? 80 : max(6, buttonTop))      // above the bar: the button and the finger on it stay clear
            .transition(.scale(scale: 0.6, anchor: column.map { $0.onLeft ? UnitPoint.topLeading : .topTrailing } ?? .bottomLeading).combined(with: .opacity))
            .accessibilityElement(children: .contain)
            .accessibilityAddTraits(.isModal)
            .accessibilityAction(.escape, closeHoldMenu)       // VoiceOver's two-finger scrub closes it
            .accessibilityIdentifier("spacesHoldMenu")
        }
        .onPreferenceChange(RowFrames.self) { rowFrames = $0 }    // kept current as the list scrolls
    }

    private func usedTheHold() {
        SpacesHoldNudge().noteHold()
        SpacesHoldTip.isDue = false
        SpacesHoldTip().invalidate(reason: .actionPerformed)
        withAnimation { showsTip = false }
    }

    /// The tip's ×: seen and closed, it does not come back.
    private func closeTip() {
        SpacesHoldTip().invalidate(reason: .tipClosed)
        SpacesHoldTip.isDue = false
        withAnimation { showsTip = false }
    }

    private var bar: some View {
        HStack {
            spacesButton
            Spacer()
            ChromePlusButton(isPrivate: state.isPrivate, action: onNewTab)
                .accessibilityIdentifier("switcherNewTab")
            Spacer()
            ChromeCircleButton(systemImage: "gearshape", label: "Settings", action: onSettings)
                .accessibilityIdentifier("openSettings")
        }
        .padding(.horizontal, 20)
        .padding(.bottom, 10)
    }
}

/// What the tab switcher's deck holds, as a rule apart from the screen (so it is tested as one): the pins and Favorites open on this phone first (Favorites at the head, then
/// the pins, each in the order the store lists them), then the phone's tabs, oldest first. With several Spaces it is one Space's: its pins, its tabs, and the Favorites of
/// its Profile (a Favorite belongs to a Profile and is in each of its Spaces, never in another Profile's). The Private side has the private tabs only. The pins are read from
/// the store as they are now: `openPins` says which are open, and one that was unpinned since is a tab and is listed once, as one.
@MainActor
enum SwitcherDeck {
    static func isPin(_ node: Node) -> Bool { node.section == .pinned || node.section == .favorite }

    static func cards(store: TabStore, isPrivate: Bool, filtersBySpace: Bool, shown: UUID, openPins: [Node]) -> [Node] {
        if isPrivate { return store.privateTabs }
        let tabs = filtersBySpace ? store.phoneTabs(in: shown) : store.phoneTabs()
        let open = Set(openPins.map(\.id))
        let profile = store.space(shown)?.profileID
        let current = store.nodes.filter { open.contains($0.id) && isPin($0) && (!filtersBySpace || ($0.spaceID == nil ? $0.profileID == profile : $0.spaceID == shown)) }
        return current.filter { $0.section == .favorite } + current.filter { $0.section == .pinned } + tabs
    }
}

/// The little point under the Spaces tip.
private struct TipArrow: Shape {
    func path(in rect: CGRect) -> Path {
        var path = Path()
        path.move(to: CGPoint(x: rect.minX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.midX, y: rect.maxY))
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.minY))
        path.closeSubpath()
        return path
    }
}

/// Where each Space's row of the hold menu is, so a sliding finger can light the one under it.
private struct RowFrames: PreferenceKey {
    static let defaultValue: [UUID: CGRect] = [:]
    static func reduce(value: inout [UUID: CGRect], nextValue: () -> [UUID: CGRect]) { value.merge(nextValue()) { $1 } }
}

/// The picture on the phone's button to the Spaces page: a stack of tabs with a small cloud at its corner, because the page lists
/// the tabs and pins your other devices share as well as this phone's (owner, 2026-12-02: a cloud tabs icon on the phone; the iPad's sidebar
/// toggle keeps the sidebar symbol, since there it shows and hides a real sidebar; of five drawn, the owner chose the stack). A gap is cut round the cloud
/// so it stands clear of the tabs.
struct CloudTabsGlyph: View {
    /// The point size of the tabs; the cloud is about half of it.
    let size: CGFloat
    var weight: Font.Weight = .medium

    var body: some View {
        let cloud = Image(systemName: "cloud.fill").font(.system(size: size * 0.5, weight: .semibold))
        let corner = CGSize(width: size * 0.3, height: size * 0.24)
        Image(systemName: "rectangle.stack")
            .font(.system(size: size, weight: weight))
            .overlay(alignment: .bottomTrailing) {
                cloud.padding(size * 0.09).background(Capsule()).blendMode(.destinationOut).offset(corner)
            }
            .compositingGroup()
            .overlay(alignment: .bottomTrailing) { cloud.padding(size * 0.09).offset(corner) }
            .offset(x: -size * 0.1, y: -size * 0.07)
            .accessibilityHidden(true)
    }
}
