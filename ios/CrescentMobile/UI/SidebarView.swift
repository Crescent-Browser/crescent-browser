import SwiftUI

/// Profiles, Spaces and the tab tree: Favorites, Pinned (with folders) and Today.
/// On an iPad it is a fixed column beside the page. On a phone it is the Spaces sheet, as on Arc for iPhone: one Space at a time over its
/// colours, its Favorites, pins and folders, and the Spaces along the bottom (the phone's tabs are in the tab switcher, not here).
struct SidebarView: View {
    enum Layout { case column, spacesSheet }

    let environment: AppEnvironment
    @Bindable var state: WindowState
    var layout: Layout = .column
    /// The Space the Spaces sheet opens on (the window's own by default).
    var initialSpaceID: UUID? = nil
    let onSelect: (UUID) -> Void
    let onNewTab: () -> Void
    let onOpenSettings: () -> Void
    let onSpaceChanged: () -> Void
    let dismiss: (() -> Void)?
    /// A new tab in the Space the sheet shows (and so in its Profile): + opens tabs in the Profile of the page on screen.
    var onNewTabInSpace: ((UUID) -> Void)? = nil
    /// Opens the page a Snapshot was taken from in a new tab.
    var onOpenLive: ((UUID) -> Void)? = nil
    /// The page beside the column, where a tab can be dropped to join it in a split (wide windows only).
    var pageSplit: PageSplitTarget? = nil
    /// Puts the column away (the sidebar beside a wide window's page): a button at the bottom left of the column.
    var onHide: (() -> Void)? = nil
    /// The column stands beside the page and reaches the bottom of the screen (a wide window): its footer sits low, where the home indicator is not (the indicator is
    /// under the page), and the rows get the height the footer used to leave empty. A drawer, which can be under the indicator, keeps clear of it.
    var edgeToEdge = false
    var onChooseSnooze: ((CardSource) -> Void)? = nil

    @State private var editingSpace: SpaceEditorTarget?
    @State private var renaming: Node?
    @State private var renameText = ""
    /// The Space a new folder is being named for: nothing is made until Create (Cancel makes nothing).
    @State private var creatingFolderIn: UUID?
    @State private var newFolderName = ""
    @State private var showingArchive = false
    @State private var showingAllSnoozed = false
    /// The item "Move to Folder" was asked for.
    @State private var movingToFolder: MoveTarget?
    struct MoveTarget: Identifiable { let id: UUID }
    /// A pin whose Snooze swipe button was tapped: the desktop's four times are offered for it.
    @State private var snoozing: Node?
    /// The Space the Spaces sheet shows. Looking at another Space does not change the page the window shows.
    @State private var shownSpaceID: UUID?
    /// Where the rows and headings are, and the tab being carried (see `SidebarDragState`).
    @State private var dropState = SidebarDragState()
    /// The row whose actions are offered after a still press (the context menu cannot share the press with carrying the row).
    @State private var actionsFor: UUID?
    /// Which way the Spaces slide. A box that `show` sets just before the Space changes and the transition reads when it runs: SwiftUI keeps the
    /// leaving view's transition as it was last drawn, so a value held in view state could still be the one from the swipe before.
    @State private var slide = SpaceSlide.Direction()
    /// The time snoozes are read against, moved on every 20 seconds so countdowns tick and due pins come back while the sheet is open.
    @State private var now = Date()
    /// Moves `now` on, so countdowns change and a due pin comes back while the sidebar is open. Held in state: a publisher made in `body`
    /// would start over on every redraw and, with a page that keeps changing its title, never fire.
    @State private var clock = Timer.publish(every: 20, on: .main, in: .common).autoconnect()
    /// What is typed in the search box at the top of the list, and the query the list is filtered by: the same a moment later (a pause in typing), at once when it is emptied.
    @State private var searchText = ""
    @State private var searchQuery = ""
    @State private var searchDebounce: Task<Void, Never>?
    /// Folders the person closed while the list is filtered (every folder that holds a match is shown open). Starts over with each query.
    @State private var filterClosed: Set<UUID> = []
    @State private var searchCache = SpaceSearchCache()
    @FocusState private var searchFocused: Bool

    private var store: TabStore { environment.store }

    /// What the search box shows of the displayed Space: nil when nothing is typed. Worked out once per query and change of the library (`SpaceSearchCache`), not per row.
    private var activeFilter: SpaceSearch.Result? {
        searchCache.result(for: searchQuery, in: displayedSpaceID, store: store, now: now)
    }

    /// Which side of a row its actions open on. Beside the column's row, in the page's room; under the Spaces sheet's (above it for a row in the lower half, so the
    /// card has its room and no choice is left to scroll to), because its rows run the whole width of the screen: there is no room beside one, and a popover is only as wide
    /// as its room, so it was narrower than its choices and cut them (owner, 2026-12-02).
    private func actionsArrowEdge(for node: Node) -> Edge {
        guard layout == .spacesSheet else { return .leading }
        guard let row = dropState.frames[.row(node.id)], !dropState.bounds.isEmpty else { return .top }
        return row.midY > dropState.bounds.midY ? .bottom : .top
    }

    /// The Spaces sheet's rows, headings and notes are given their insets, and not left to the list's own: on the owner's phone (iOS 27.0.1) the list's own put the icons of a
    /// Space's rows 12 pt left of their highlighted box and the headings out to the screen's edge, while the buttons that had insets of their own stood where they should
    /// (2026-12-02). The column keeps the list's.
    private func sheetInsets(_ insets: EdgeInsets) -> EdgeInsets? { layout == .spacesSheet ? insets : nil }
    private static let sheetRowInsets = EdgeInsets(top: 15, leading: 20, bottom: 15, trailing: 20)
    private static let sheetNoteInsets = EdgeInsets(top: 12, leading: 20, bottom: 12, trailing: 20)
    private static let sheetHeadingInsets = EdgeInsets(top: 12, leading: 20, bottom: 6, trailing: 20)

    /// The Space on screen: the window's in the column, the one picked along the bottom in the Spaces sheet.
    private var displayedSpaceID: UUID {
        guard layout == .spacesSheet else { return state.spaceID }
        if let id = shownSpaceID ?? initialSpaceID, store.space(id) != nil { return id }
        return state.spaceID
    }

    var body: some View {
        Group {
            if layout == .spacesSheet { spacesSheet } else { column }
        }
        .onReceive(clock) { now = $0 }
        .onChange(of: searchText) { _, text in applySearch(text) }
        .onChange(of: displayedSpaceID) { _, _ in clearSearch() }       // (each Space's list has its own search)
        .sheet(item: $editingSpace) { target in
            SpaceEditorView(environment: environment, target: target) { createdOrSelected in
                if let id = createdOrSelected {
                    if layout == .spacesSheet { show(id) } else { state.spaceID = id; onSpaceChanged() }
                }
                editingSpace = nil
            }
        }
        .sheet(item: $movingToFolder) { target in
            MoveToFolderView(environment: environment, nodeID: target.id)
                .presentationDetents([.medium, .large])
                .presentationBackground(Color(uiColor: .systemGroupedBackground))
        }
        .sheet(isPresented: $showingAllSnoozed) {
            AllSnoozedView(environment: environment,
                           onOpen: { id in showingAllSnoozed = false; onSelect(id) },
                           onShowInSpace: { id in
                               showingAllSnoozed = false
                               if layout == .spacesSheet { show(id) } else { state.spaceID = id; onSpaceChanged() }
                           })
        }
        .sheet(isPresented: $showingArchive) {
            ArchiveView(environment: environment, spaceID: displayedSpaceID) { id in
                showingArchive = false
                if let restored = store.restore(id) { onSelect(restored.id) }
            }
        }
        .confirmationDialog("Remind Me", isPresented: Binding(get: { snoozing != nil }, set: { if !$0 { snoozing = nil } }),
                            titleVisibility: .visible, presenting: snoozing) { node in
            ForEach(Snooze.presets()) { preset in
                Button("\(preset.chip) · \(Snooze.wakeText(preset.until))") { store.setSnooze(node.id, until: preset.until) }
            }
        } message: { node in
            Text("“\(node.displayTitle)” sleeps until then and comes back marked Due.")
        }
        .alert("New Folder", isPresented: Binding(get: { creatingFolderIn != nil }, set: { if !$0 { creatingFolderIn = nil } })) {
            TextField("Name", text: $newFolderName)
            Button("Cancel", role: .cancel) { creatingFolderIn = nil }
            Button("Create") {
                if let space = creatingFolderIn { createFolder(named: newFolderName, in: space) }
                creatingFolderIn = nil
            }
        }
        .alert("Rename", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("Name", text: $renameText)
            Button("Cancel", role: .cancel) { renaming = nil }
            Button("Save") {
                if let node = renaming { store.rename(node.id, to: renameText) }
                renaming = nil
            }
        }
    }

    // MARK: The Spaces sheet (phone)

    private var spacesSheet: some View {
        let space = store.space(displayedSpaceID)
        let theme = SpaceTheme.theme(space?.themeID ?? "aurora")
        return ZStack {
            Prism.ground(theme, strength: 1.25)
            VStack(spacing: 0) {
                sheetHeader(space)
                // The Space's rows slide away and the next Space's slide in, the way the Spaces bar reads. A new List per Space also starts each at the top.
                ZStack {
                    List {
                        if let space {
                            planRow
                            searchRow
                            favoritesSection(space)
                            pinnedSection(space)
                            snoozedSection(space)
                            todaySection(space)          // this Space's open tabs, as on the desktop (the switcher lists every Space's, together)
                            addSection(space)
                        }
                    }
                    .listStyle(.plain)
                    .scrollContentBackground(.hidden)
                    .scrollDismissesKeyboard(.immediately)
                    .environment(\.defaultMinListRowHeight, 50)
                    .sidebarCarrying(state: dropState, store: store, joined: { onSelect($0) }, actions: { actionsFor = $0 })
                    .background(GeometryReader { list in
                        Color.clear.onAppear { dropState.listFrame = list.frame(in: .global) }
                            .onChange(of: list.frame(in: .global)) { _, new in dropState.listFrame = new }
                    })
                    .accessibilityIdentifier("sidebarList")
                    .id(displayedSpaceID)
                    .transition(SpaceSlide(direction: slide))
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .clipped()
                sheetSpaceSwitcher
            }
        }
        .sidebarDragSpace(state: dropState, store: store, spaceID: space?.id, carryOff: activeFilter != nil)
        .onAppear { dropState.rowPadding = Self.sheetRowInsets.top }
        .background(SpaceSwipe { forward in
            // (the end of a tab being carried sideways is not a swipe between Spaces)
            guard !dropState.isDragging, Date().timeIntervalSince(dropState.endedAt) > 0.5 else { return }
            step(forward: forward)
        })
        .preferredColorScheme(.dark)
        .tint(Prism.ink0)
        .animation(.easeInOut(duration: 0.25), value: displayedSpaceID)
        .sensoryFeedback(.selection, trigger: displayedSpaceID)
    }

    /// Shows the Space beside the one on screen; at the first or last Space there is nowhere to go.
    private func step(forward: Bool) {
        guard let next = store.neighbourSpace(of: displayedSpaceID, forward: forward) else { return }
        show(next.id, forward: forward)
    }

    /// Shows a Space in the Spaces sheet (the window's page does not change), sliding the way the bar would take you.
    private func show(_ id: UUID, forward: Bool? = nil) {
        guard id != displayedSpaceID else { return }
        let order = store.spacesInBarOrder.map(\.id)
        slide.forward = forward ?? ((order.firstIndex(of: id) ?? 0) > (order.firstIndex(of: displayedSpaceID) ?? 0))
        shownSpaceID = id
    }

    private func sheetHeader(_ space: Space?) -> some View {
        let profile = space.flatMap { store.profile($0.profileID) }
        return HStack(alignment: .top, spacing: 10) {
            VStack(alignment: .leading, spacing: 4) {
                Text(space?.name ?? "Spaces")
                    .font(.system(size: 34, weight: .bold))
                    .foregroundStyle(Prism.ink0)
                    .lineLimit(1)
                    .minimumScaleFactor(0.6)
                    .accessibilityIdentifier("spaceTitle")
                if let profile {
                    Text([profile.icon, "\(profile.name) Profile"].compactMap { $0 }.joined(separator: " "))
                        .font(.subheadline)
                        .foregroundStyle(Prism.ink1.opacity(0.85))
                        .accessibilityIdentifier("profileLabel")
                }
            }
            Spacer(minLength: 8)
            Menu {
                if let space {
                    Button("Edit Space", systemImage: "pencil") { editingSpace = .edit(space.id) }
                }
                Button("All Snoozed", systemImage: "alarm") { showingAllSnoozed = true }
                    .accessibilityIdentifier("allSnoozed")
                Button("Archive", systemImage: "archivebox") { showingArchive = true }
                Button("Settings", systemImage: "gearshape", action: onOpenSettings)
            } label: {
                Image(systemName: "ellipsis")
                    .font(.system(size: 15, weight: .bold))
                    .frame(width: 36, height: 36)
                    .background(.white.opacity(0.16), in: Circle())
            }
            .foregroundStyle(Prism.ink0)
            .accessibilityLabel("More")
            .accessibilityIdentifier("spaceMenu")
            if let dismiss {
                Button(action: dismiss) {
                    Image(systemName: "xmark")
                        .font(.system(size: 14, weight: .bold))
                        .frame(width: 36, height: 36)
                        .background(.white.opacity(0.16), in: Circle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(Prism.ink0)
                .accessibilityLabel("Close")
                .accessibilityIdentifier("closeSpaces")
            }
        }
        .padding(.horizontal, 22)
        .padding(.top, 24)
        .padding(.bottom, 10)
    }

    /// Every Space, as glyphs along the bottom (Arc's space bar); Profiles are separated by a rule. A Space's menu has Edit Space but no
    /// Delete Space: Spaces (and Profiles) are deleted on the desktop only (owner, 2026-11-25); a deletion there reaches the phone by sync.
    private var sheetSpaceSwitcher: some View {
        let profiles = store.profiles
        let row = HStack(spacing: 6) {
                ForEach(profiles) { profile in
                    ForEach(store.spaces(in: profile.id)) { space in
                        let selected = space.id == displayedSpaceID
                        Button { show(space.id) } label: {
                            SpaceGlyph(symbol: space.symbol, size: 22)
                                .frame(width: 46, height: 46)
                                .background(.white.opacity(selected ? 0.18 : 0), in: Circle())
                                .opacity(selected ? 1 : 0.5)
                        }
                        .buttonStyle(.plain)
                        .foregroundStyle(Prism.ink0)
                        .sidebarSpaceTarget(space, state: dropState)
                        .accessibilityLabel(space.name)
                        .accessibilityIdentifier("space-\(space.name)")
                        .accessibilityAddTraits(selected ? .isSelected : [])
                        .contextMenu {
                            Button("Edit Space", systemImage: "pencil") { editingSpace = .edit(space.id) }
                        }
                    }
                    if profile.id != profiles.last?.id {
                        Rectangle().fill(.white.opacity(0.2)).frame(width: 1, height: 24).padding(.horizontal, 4)
                    }
                }
                Button { editingSpace = .create(profileID: store.space(displayedSpaceID)?.profileID ?? store.profiles[0].id) } label: {
                    Image(systemName: "plus").font(.system(size: 16, weight: .semibold)).frame(width: 46, height: 46)
                }
                .buttonStyle(.plain)
                .foregroundStyle(Prism.ink1)
                .accessibilityLabel("New Space")
                .accessibilityIdentifier("newSpace")
        }
        .padding(.horizontal, 16)
        // Centred while they fit, as on Arc; scrolling once there are more than the width holds.
        return ViewThatFits(in: .horizontal) {
            row.frame(maxWidth: .infinity)
            ScrollView(.horizontal, showsIndicators: false) { row }
        }
        .padding(.vertical, 8)
        .background(Prism.void0.opacity(0.35).ignoresSafeArea(edges: .bottom))
    }

    /// What is to be said about a Crescent Cloud plan that is ending, as the first row of the list (it scrolls away like the rest).
    @ViewBuilder private var planRow: some View {
        if let notice = environment.planNotice {
            PlanBanner(notice: notice)
                .padding(12)
                .background(.primary.opacity(0.08), in: RoundedRectangle(cornerRadius: 12))
                .listRowBackground(Color.clear)
                .listRowSeparator(.hidden)
        }
    }

    // MARK: The column (iPad)

    private var column: some View {
        let space = store.space(state.spaceID)
        let theme = SpaceTheme.theme(space?.themeID ?? "aurora")
        return NavigationStack {
            VStack(spacing: 0) {
                spaceStrip
                List {
                    if let space {
                        planRow
                        searchRow
                        favoritesSection(space)
                        pinnedSection(space)
                        snoozedSection(space)
                        todaySection(space)
                    }
                }
                .listStyle(.sidebar)
                .scrollContentBackground(.hidden)
                .scrollDismissesKeyboard(.immediately)
                // (no rule between rows: a tab list is long, and the rows are the closer for it. They are 38 pt, not the sidebar's 52)
                .listRowSeparator(.hidden)
                .environment(\.defaultMinListRowHeight, 38)
                .sidebarCarrying(state: dropState, store: store, joined: { onSelect($0) }, actions: { actionsFor = $0 })
                .background(GeometryReader { list in
                    Color.clear.onAppear { dropState.listFrame = list.frame(in: .global) }
                        .onChange(of: list.frame(in: .global)) { _, new in dropState.listFrame = new }
                })
                .accessibilityIdentifier("sidebarList")
                footer
            }
            .ignoresSafeArea(.container, edges: edgeToEdge ? .bottom : [])
            .sidebarDragSpace(state: dropState, store: store, spaceID: space?.id, carryOff: activeFilter != nil)
            .onAppear { dropState.pageTarget = pageSplit }
            .background(
                LinearGradient(colors: [theme.colorA.opacity(0.22), theme.colorB.opacity(0.06), .clear],
                               startPoint: .top, endPoint: .bottom).ignoresSafeArea()
            )
            .navigationTitle(space?.name ?? "Crescent")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    if let dismiss { Button("Done", action: dismiss) }
                }
            }
        }
    }

    // MARK: Search

    /// The search box, the first row of the Space's list: it scrolls away with the list and takes no room once it has. It filters the Space's pins and folders (and the Favorites
    /// that match) and leaves the Snoozed and Today rows as they are.
    private var searchRow: some View {
        let dark = layout == .spacesSheet
        return HStack(spacing: 8) {
            Image(systemName: "magnifyingglass")
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(dark ? Prism.ink2 : Color.secondary)
                .accessibilityHidden(true)
            TextField("", text: $searchText, prompt: Text("Search").foregroundStyle(dark ? Prism.ink2 : Color.secondary))
                .font(.system(size: 15))
                .foregroundStyle(dark ? Prism.ink0 : Color.primary)
                .focused($searchFocused)
                .submitLabel(.search)
                .onSubmit { searchFocused = false }
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .accessibilityLabel("Search this Space")
                .accessibilityIdentifier("spaceSearchField")
            if !searchText.isEmpty {
                Button { clearSearch() } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 15))
                        .foregroundStyle(dark ? Prism.ink2 : Color.secondary)
                        .frame(width: 28, height: 28)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Clear search")
                .accessibilityIdentifier("spaceSearchClear")
            }
        }
        .padding(.horizontal, 10)
        .frame(height: 34)
        .background(dark ? AnyShapeStyle(.white.opacity(0.12)) : AnyShapeStyle(.quaternary), in: RoundedRectangle(cornerRadius: Prism.Radius.md, style: .continuous))
        .overlay { if dark { RoundedRectangle(cornerRadius: Prism.Radius.md, style: .continuous).strokeBorder(.white.opacity(0.16), lineWidth: 1) } }
        .listRowBackground(Color.clear)
        .listRowSeparator(.hidden)
        .listRowInsets(layout == .spacesSheet ? EdgeInsets(top: 4, leading: 20, bottom: 8, trailing: 20) : EdgeInsets(top: 2, leading: 14, bottom: 6, trailing: 12))
    }

    /// The list follows what is typed after a short pause (a word is not worked out letter by letter); emptying the box restores the list at once.
    private func applySearch(_ text: String) {
        searchDebounce?.cancel()
        if text.isEmpty || SpaceSearch.words(text).isEmpty {
            searchQuery = ""
            filterClosed = []
            return
        }
        searchDebounce = Task { @MainActor in
            try? await Task.sleep(for: .milliseconds(150))
            guard !Task.isCancelled else { return }
            searchQuery = text
            filterClosed = []
        }
    }

    private func clearSearch() {
        searchDebounce?.cancel()
        searchText = ""
        searchQuery = ""
        filterClosed = []
    }

    // MARK: Spaces

    private var spaceStrip: some View {
        let current = store.space(state.spaceID)
        let profiles = store.profiles
        return VStack(alignment: .leading, spacing: 8) {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 12) {
                    ForEach(profiles) { profile in
                        ForEach(store.spaces(in: profile.id)) { space in
                            Button {
                                state.spaceID = space.id
                                onSpaceChanged()
                            } label: {
                                SpaceBadge(space: space, size: 40)
                                    .overlay(Circle().strokeBorder(.primary.opacity(space.id == state.spaceID ? 0.9 : 0), lineWidth: 2).padding(-3))
                            }
                            .sidebarSpaceTarget(space, state: dropState)
                            .accessibilityLabel(space.name)
                            .accessibilityIdentifier("space-\(space.name)")
                            .accessibilityAddTraits(space.id == state.spaceID ? .isSelected : [])
                            .contextMenu {
                                Button("Edit Space", systemImage: "pencil") { editingSpace = .edit(space.id) }
                            }
                        }
                        if profile.id != profiles.last?.id { Divider().frame(height: 28) }
                    }
                    Button { editingSpace = .create(profileID: current?.profileID ?? store.profiles[0].id) } label: {
                        Image(systemName: "plus").font(.system(size: 16, weight: .semibold))
                            .frame(width: 40, height: 40)
                            .background(.quaternary, in: Circle())
                    }
                    .accessibilityLabel("New Space")
                    .accessibilityIdentifier("newSpace")
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 6)
            }
            if let current, let profile = store.profile(current.profileID) {
                Text("\(profile.name) Profile").font(.caption).foregroundStyle(.secondary).padding(.horizontal, 16)
                    .accessibilityIdentifier("profileLabel")
            }
        }
        .padding(.top, 8)
    }

    // MARK: Sections

    @ViewBuilder
    private func favoritesSection(_ space: Space) -> some View {
        let filter = activeFilter
        let favorites = store.favorites(in: space.profileID).filter { filter == nil || SpaceSearch.matches($0, words: filter?.words ?? []) }
        if !favorites.isEmpty {
            Section("Favorites") {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 12), count: 5), spacing: 12) {
                    ForEach(favorites) { node in
                        Button { onSelect(node.id) } label: { SiteTile(url: node.url, title: node.displayTitle, size: 46) }
                            .buttonStyle(.plain)
                            .accessibilityLabel(node.displayTitle)
                            .contextMenu { rowMenu(node) }
                    }
                }
                .listRowBackground(Color.clear)
                .listRowSeparator(.hidden)
            }
        }
    }

    @ViewBuilder
    private func pinnedSection(_ space: Space) -> some View {
        let filter = activeFilter
        let pinned = store.pinned(in: space.id).filter { !store.isAsleep($0, now: now) && (filter?.visible.contains($0.id) ?? true) }     // sleeping pins are under Snoozed
        Section {
            ForEach(pinned) { node in nodeRow(node) }
                // (a place among the rows of a filtered list is not a place among the Space's)
                .onMove(perform: filter == nil ? { source, destination in move(pinned, from: source, to: destination) } : nil)
                .listRowBackground(Color.clear)
                .listRowSeparator(.hidden)
            if filter != nil, pinned.isEmpty {
                Text("No matches").font(.footnote).foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .listRowBackground(Color.clear)
                    .listRowInsets(sheetInsets(Self.sheetNoteInsets))
                    .listRowSeparator(.hidden)
                    .accessibilityIdentifier("spaceSearchNoMatches")
            } else if pinned.isEmpty {
                Text(layout == .spacesSheet
                     ? "Pin a page to keep it here: drag a tab here, or open the page, tap the chevron at the bottom right, then Pin."
                     : "Pin a page to keep it here: drag a tab here, or use the chevron at the bottom right of a page, then Pin.")
                    .font(.footnote).foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .sidebarSectionTarget(.pinned, state: dropState, body: true)
                    .listRowBackground(Color.clear)
                    .listRowInsets(sheetInsets(Self.sheetNoteInsets))
                    .listRowSeparator(.hidden)
            }
            if layout == .column {   // in the Spaces sheet the buttons are at the end of the list (`addSection`)
                Button { addFolder(in: space) } label: {
                    Label("New Folder", systemImage: "folder.badge.plus")
                }
                .font(.footnote)
                .listRowBackground(Color.clear)
            }
        } header: {
            Text("Pinned").frame(maxWidth: .infinity, alignment: .leading).sidebarSectionTarget(.pinned, state: dropState)
                .listRowInsets(sheetInsets(Self.sheetHeadingInsets))
        }
    }

    /// The Spaces sheet's two ways to add to the Space, always at the end of its list: a new tab in it (and so in its Profile: the + on the bar opens tabs in the Profile of
    /// the page on screen) and a new folder, named as it is made. They were in the ••• menu, where a Space with nothing pinned looked as if they were not there.
    @ViewBuilder
    private func addSection(_ space: Space) -> some View {
        let theme = SpaceTheme.theme(space.themeID)
        Section {
            HStack(spacing: 12) {
                if let onNewTabInSpace {
                    addButton("New Tab", symbol: "plus", id: "newTabInSpace", theme: theme) { onNewTabInSpace(space.id) }
                }
                addButton("New Folder", symbol: "folder.badge.plus", id: "newFolderInSpace", theme: theme) { addFolder(in: space) }
            }
            .listRowBackground(Color.clear)
            .listRowSeparator(.hidden)
            .listRowInsets(EdgeInsets(top: 14, leading: 20, bottom: 28, trailing: 20))
        }
    }

    private func addButton(_ title: String, symbol: String, id: String, theme: SpaceTheme, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 10) {
                Image(systemName: symbol)
                    .font(.system(size: 14, weight: .bold))
                    .foregroundStyle(Prism.void1)
                    .frame(width: 30, height: 30)
                    .background(theme.gradient, in: Circle())
                Text(title)
                    .font(.system(size: 16, weight: .semibold))
                    .foregroundStyle(Prism.ink0)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
            }
            .frame(maxWidth: .infinity, minHeight: 52)
            .background(.white.opacity(0.12), in: RoundedRectangle(cornerRadius: Prism.Radius.xl, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: Prism.Radius.xl, style: .continuous).strokeBorder(.white.opacity(0.16), lineWidth: 1))
            .contentShape(RoundedRectangle(cornerRadius: Prism.Radius.xl, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(id)
    }

    /// Asks for a new folder's name. The folder is made only when the person taps Create: Cancel makes nothing (owner, 2026-12-01: it was made first and only then named).
    private func addFolder(in space: Space) {
        newFolderName = ""
        creatingFolderIn = space.id
    }

    /// Makes the folder, called what was typed ("New Folder" when nothing was).
    private func createFolder(named name: String, in spaceID: UUID) {
        // (a folder the person has just made is open: they are about to put pins in it)
        if let folder = store.createFolder(named: TabStore.folderTitle(typed: name), in: spaceID) { store.setFolderOpen(folder.id, true) }
    }

    /// The Space's sleeping pins, soonest first, each with the time left; tap one to open (and wake) it.
    @ViewBuilder
    private func snoozedSection(_ space: Space) -> some View {
        let sleeping = store.snoozed(in: space.id, now: now)
        if !sleeping.isEmpty {
            Section {
                ForEach(sleeping) { node in snoozedRow(node) }
            } header: {
                Label("Snoozed · \(sleeping.count)", systemImage: "alarm").accessibilityIdentifier("snoozedHeader")
                    .listRowInsets(sheetInsets(Self.sheetHeadingInsets))
            }
        }
    }

    private func snoozedRow(_ node: Node) -> some View {
        let left = node.snoozeUntil.map { Snooze.chipText($0, now: now) } ?? ""
        let snooze = organizationMenu(node).primary.first { $0.id == "snooze" }
        return Button { onSelect(node.id) } label: {
            HStack(spacing: 10) {
                SiteTile(url: node.savedURL ?? node.url, title: node.displayTitle, size: 26)
                if node.capture != nil { Image(systemName: "camera.viewfinder").font(.caption.weight(.semibold)).foregroundStyle(.secondary) }
                Text(node.displayTitle).lineLimit(1)
                Spacer(minLength: 8)
                Label(left, systemImage: "alarm")
                    .font(.caption.monospacedDigit().weight(.semibold))
                    .foregroundStyle(.secondary)
                    .labelStyle(.titleAndIcon)
            }
            .opacity(0.85)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .listRowBackground(Color.clear)
        .listRowInsets(sheetInsets(Self.sheetRowInsets))
        .listRowSeparator(.hidden)
        .accessibilityLabel(node.displayTitle)
        .accessibilityValue("snoozed, \(left) left")
        .accessibilityIdentifier("snoozed-\(node.displayTitle)")
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            // From the edge inwards: Delete (red), Wake, Unpin
            Button(role: .destructive) { store.remove(node.id) } label: { Label("Delete", systemImage: "trash") }
                .tint(.red)
                .accessibilityIdentifier("swipeDelete")
            Button { store.setSnooze(node.id, until: nil) } label: { Label("Wake", systemImage: "alarm.waves.left.and.right") }
                .tint(.teal)
                .accessibilityIdentifier("swipeWake")
            Button { store.unpin(node.id) } label: { Label("Unpin", systemImage: "pin.slash") }
                .tint(.orange)
                .accessibilityIdentifier("swipeUnpin")
        }
        .contextMenu {
            Button("Wake Now", systemImage: "alarm.waves.left.and.right") { store.setSnooze(node.id, until: nil) }
            if store.canSnooze(node.id) { remindMenu(node) }
            if let snooze { RowActionNative(item: snooze) }
        }
        .accessibilityActions {
            if let snooze { RowActionNative(item: snooze) }
        }
    }

    /// Remind Me: the desktop's four times, from now.
    private func remindMenu(_ node: Node) -> some View {
        Menu("Remind Me", systemImage: "alarm") {
            ForEach(Snooze.presets()) { preset in
                Button("\(preset.chip) · \(Snooze.wakeText(preset.until))") { store.setSnooze(node.id, until: preset.until) }
            }
        }
    }

    @ViewBuilder
    private func todaySection(_ space: Space) -> some View {
        let today = store.today(in: space.id)
        Section {
            ForEach(today) { node in nodeRow(node) }
                .onMove { source, destination in move(today, from: source, to: destination) }
                .listRowSeparator(.hidden)
            if today.isEmpty {
                Text(layout == .spacesSheet ? "No open tabs in this Space." : "No open tabs").font(.footnote).foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .sidebarSectionTarget(.today, state: dropState, body: true)
                    .listRowBackground(Color.clear)
                    .listRowInsets(sheetInsets(Self.sheetNoteInsets))
            }
        } header: {
            HStack {
                Text("Today")
                Spacer()
                if !today.isEmpty {
                    Button("Clear") { clearToday(space.id, except: state.activeNodeID) }
                        .font(.footnote)
                        .accessibilityIdentifier("clearToday")
                }
            }
            .sidebarSectionTarget(.today, state: dropState)
            .listRowInsets(sheetInsets(Self.sheetHeadingInsets))
        }
    }

    private func clearToday(_ spaceID: UUID, except keep: UUID?) {
        // Let go of the pages' web views first, then archive them (nothing is deleted).
        let kept = keep.flatMap { store.node($0) }.map { $0.parentID ?? $0.id }
        for node in store.today(in: spaceID) where node.id != kept {
            let ids = node.kind == .split ? store.panes(of: node.id).map(\.id) : [node.id]
            ids.forEach { environment.engine.discard($0, keepState: false) }
        }
        store.clearToday(in: spaceID, keeping: keep)
    }

    // MARK: Rows

    private func nodeRow(_ node: Node) -> AnyView {
        switch node.kind {
        case .folder:
            AnyView(folderRow(node))
        case .split:
            AnyView(splitRow(node))
        case .page:
            AnyView(pageRow(node))
        }
    }

    private func folderRow(_ folder: Node) -> some View {
        let filter = activeFilter
        let children = store.children(of: folder.id).filter { !store.isAsleep($0, now: now) && (filter?.visible.contains($0.id) ?? true) }
        // Closed unless opened since the app started. While the list is filtered every folder that holds a match is open, whatever was remembered: the person sees the matches,
        // and what was opened or closed before is as it was when the query is cleared.
        let isOpen = filter == nil ? store.isFolderOpen(folder.id) : !filterClosed.contains(folder.id)
        return DisclosureGroup(isExpanded: Binding(get: { isOpen },
                                                    set: { open in
            if filter == nil { store.setFolderOpen(folder.id, open) } else if open { filterClosed.remove(folder.id) } else { filterClosed.insert(folder.id) }
        })) {
            ForEach(children) { child in nodeRow(child) }
                .onMove(perform: filter == nil ? { source, destination in move(children, from: source, to: destination) } : nil)
                .listRowSeparator(.hidden)
        } label: {
            Label {
                Text(folder.displayTitle).lineLimit(1)
            } icon: {
                Image(systemName: isOpen ? "folder.fill" : "folder")
                    .foregroundStyle(layout == .spacesSheet ? SpaceTheme.theme(store.space(folder.spaceID ?? state.spaceID)?.themeID ?? "aurora").colorA : .accentColor)
            }
            .modifier(RowInteractions(node: folder, dropState: dropState, actionsFor: $actionsFor, arrowEdge: { actionsArrowEdge(for: folder) },
                                      actions: { rowActions(folder) }, accessible: { accessibleActions(folder) }))
        }
        .listRowInsets(sheetInsets(Self.sheetRowInsets))
        .accessibilityIdentifier("folder-\(folder.displayTitle)")
    }

    private func splitRow(_ split: Node) -> some View {
        let panes = store.panes(of: split.id)
        return VStack(alignment: .leading, spacing: 4) {
            ForEach(panes) { pane in pageRow(pane) }
        }
        .padding(.vertical, 2)
        .overlay(alignment: .leading) {
            RoundedRectangle(cornerRadius: 2).fill(.tint).frame(width: 3).padding(.vertical, 4).offset(x: -10)
        }
    }

    private func pageRow(_ node: Node) -> some View {
        pageRowContent(node)
            .modifier(RowInteractions(node: node, dropState: dropState, actionsFor: $actionsFor, arrowEdge: { actionsArrowEdge(for: node) },
                                      actions: { rowActions(node) }, accessible: { accessibleActions(node) }))
    }

    private func pageRowContent(_ node: Node) -> some View {
        let isActive = node.id == state.activeNodeID
        return Button { if !dropState.consumeTapSuppression() { onSelect(node.id) } } label: {
            HStack(spacing: 10) {
                SiteTile(url: node.url, title: node.displayTitle, size: layout == .column ? 24 : 26)
                VStack(alignment: .leading, spacing: 1) {
                    HStack(spacing: 5) {
                        // a Snapshot has its icon in front of its title, so it is never taken for a live page
                        if node.capture != nil {
                            Image(systemName: "camera.viewfinder").font(.caption.weight(.semibold)).foregroundStyle(.secondary)
                        }
                        Text(node.displayTitle).lineLimit(1).fontWeight(isActive ? .semibold : .regular)
                    }
                    if node.section == .pinned, let saved = node.savedURL, saved != node.url, node.url != nil {
                        Text("Saved: \(URLResolver.displayHost(saved))").font(.caption2).foregroundStyle(.secondary)
                    }
                }
                Spacer(minLength: 0)
                if Snooze.state(node.snoozeUntil, now: now) == .due {
                    Text("Due")
                        .font(.caption2.weight(.bold))
                        .padding(.horizontal, 7).padding(.vertical, 2)
                        .background(Color.orange.opacity(0.85), in: Capsule())
                        .foregroundStyle(.white)
                        .accessibilityLabel("Due")
                        .accessibilityIdentifier("dueBadge")
                }
                if environment.engine.existingSession(for: node.id) == nil, node.url != nil {
                    Circle().fill(.secondary.opacity(0.4)).frame(width: 6, height: 6)
                        .accessibilityLabel("Not loaded")
                }
            }
            .opacity(environment.engine.existingSession(for: node.id) == nil && !isActive ? 0.62 : 1)
            .contentShape(Rectangle())          // the whole row opens the page, not only its icon and the words
        }
        .buttonStyle(.plain)
        .listRowBackground(isActive ? AnyView(activeRowBackground) : AnyView(Color.clear))
        .listRowInsets(layout == .column ? EdgeInsets(top: 2, leading: 14, bottom: 2, trailing: 12) : Self.sheetRowInsets)
        .accessibilityIdentifier("tab-\(node.displayTitle)")
        .accessibilityValue(node.capture != nil ? "Snapshot" : "")
        .accessibilityAddTraits(isActive ? .isSelected : [])
        .swipeActions(edge: .trailing, allowsFullSwipe: node.section == .today) {
            // From the edge inwards: Delete (red), then for a pin Snooze and Unpin. A pin is never deleted by a full swipe.
            if node.section == .today {
                Button(role: .destructive) { closeFromSidebar(node) } label: { Label("Close", systemImage: "xmark") }
                    .tint(.red)
            } else {
                Button(role: .destructive) { store.remove(node.id) } label: { Label("Delete", systemImage: "trash") }
                    .tint(.red)
                    .accessibilityIdentifier("swipeDelete")
                if node.section == .pinned {
                    if store.canSnooze(node.id) {
                        Button { snoozing = node } label: { Label("Snooze", systemImage: "alarm") }
                            .tint(Prism.accent)
                            .accessibilityIdentifier("swipeSnooze")
                    }
                    Button { store.unpin(node.id) } label: { Label("Unpin", systemImage: "pin.slash") }
                        .tint(.orange)
                        .accessibilityIdentifier("swipeUnpin")
                }
            }
        }
        .swipeActions(edge: .leading) {
            if node.section == .today {
                Button { store.togglePin(node.id) } label: { Label("Pin", systemImage: "pin") }
                    .tint(.orange)
            }
        }
    }

    @ViewBuilder
    private var activeRowBackground: some View {
        if layout == .spacesSheet {
            RoundedRectangle(cornerRadius: Prism.Radius.lg, style: .continuous).fill(.white.opacity(0.14)).padding(.horizontal, 10)
        } else {
            // a rounded rectangle on all four corners, inside the list's edges (the list's own selection runs out to them and is rounded on one side only)
            RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Color.accentColor.opacity(0.16)).padding(.horizontal, 8).padding(.vertical, 2)
        }
    }

    private func closeFromSidebar(_ node: Node) {
        environment.engine.discard(node.id, keepState: false)
        store.close(node.id)
    }

    /// The same actions for VoiceOver and Switch Control, and the keyboard's "Actions" (a press that stays still, which they have no way to make, opens the popover).
    @ViewBuilder
    private func accessibleActions(_ node: Node) -> some View {
        let organization = organizationMenu(node)
        AccessibleRowActions(items: organization.items)
        Button("Rename") { renameText = node.userTitle ?? (node.isPage ? node.displayTitle : node.title); renaming = node }
        if let split = node.parentID.flatMap({ store.node($0) }), split.kind == .split {
            Button("Unsplit") { store.dissolveSplit(split.id) }
        }
        if let active = state.activeNodeID, active != node.id, let activeNode = store.node(active), node.isPage,
           activeNode.isPage, activeNode.parentID == nil, node.parentID == nil, activeNode.section == node.section, activeNode.spaceID == node.spaceID, node.section != .favorite {
            Button("Split with Current Tab") { _ = store.makeSplit([active, node.id]) }
        }
        if !node.isPage {
            ForEach(store.spaces.filter { $0.id != node.spaceID }) { space in
                Button("Move to \(space.name)") {
                    store.move(node.id, to: Placement(section: node.section, spaceID: space.id, parentID: nil, index: nil))
                }
            }
        }
        if MoveToFolder.isOffered(for: node, in: store) { Button("Move to Folder…") { presentMoveToFolder(node) } }
        Button("Delete") {
            environment.engine.discard(node.id, keepState: false)
            if node.section == .today, node.isPage { store.close(node.id) } else { store.remove(node.id) }
        }
        Button("Actions") { actionsFor = node.id }
    }

    /// Opens "Move to Folder" for a row (a sheet is not shown over the actions popover that is still on its way out).
    private func presentMoveToFolder(_ node: Node) {
        if actionsFor != nil {
            actionsFor = nil
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) { movingToFolder = MoveTarget(id: node.id) }
        } else {
            movingToFolder = MoveTarget(id: node.id)
        }
    }

    /// The row's actions as a popover: what its context menu holds, offered after a still press. A choice closes it (one that changes what the popover is about, a pin or a
    /// move, closes it as well, whatever way it was made).
    private func rowActions(_ node: Node) -> some View {
        let signature = store.node(node.id).map { "\($0.section.rawValue)|\($0.parentID?.uuidString ?? "")|\($0.spaceID?.uuidString ?? "")|\($0.userTitle ?? "")" }
        return RowActionsPopover(items: rowActionItems(node)) { if actionsFor == node.id { actionsFor = nil } }
            .presentationCompactAdaptation(.popover)
            // (closes when what it is about changed or went: a pin or a move, not any other page's title)
            .onChange(of: signature) { _, _ in actionsFor = nil }
    }

    private func organizationMenu(_ node: Node) -> PageOrganizationMenu {
        let source = CardSource(node)
        return PageOrganizationMenu(node: node, store: store, shownElsewhere: environment.pagesShownOutside(state),
                                    displayedSpace: state.spaceID, chooseSnooze: onChooseSnooze.map { choose in
            {
                if actionsFor == node.id {
                    actionsFor = nil
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) { choose(source) }
                } else {
                    choose(source)
                }
            }
        }) { action in
            store.organize(source, action: action, keepSwitcherCard: false, shownElsewhere: environment.pagesShownOutside(state))
        }
    }

    /// What a row's menu offers, in order: the same choices in its context menu (the Favorites' tiles) and in the popover of a still press.
    @ViewBuilder
    private func rowMenu(_ node: Node) -> some View {
        ForEach(rowActionItems(node)) { RowActionNative(item: $0) }
    }

    private func rowActionItems(_ node: Node) -> [RowAction] {
        var items: [RowAction] = []
        if node.capture != nil, let onOpenLive {
            items.append(RowAction(id: "openLive", title: "Open Live Page in New Tab", symbol: "safari", kind: .run { onOpenLive(node.id) }))
        }
        if let split = node.parentID.flatMap({ store.node($0) }), split.kind == .split {
            items.append(RowAction(id: "unsplit", title: "Unsplit", symbol: "rectangle.split.2x1.slash", kind: .run { store.dissolveSplit(split.id) }))
        }
        if node.isPage {
            let organization = organizationMenu(node)
            items += organization.primary
            if node.section == .favorite {
                items.append(RowAction(id: "favorite", title: "Remove from Favorites", symbol: "star.slash", kind: .run { store.setFavorite(node.id, false) }))
            } else {
                items.append(RowAction(id: "favorite", title: "Add to Favorites", symbol: "star", kind: .run { store.setFavorite(node.id, true) }))
            }
            if let active = state.activeNodeID, active != node.id, let activeNode = store.node(active),
               activeNode.isPage, activeNode.parentID == nil, node.parentID == nil,
               activeNode.section == node.section, activeNode.spaceID == node.spaceID, node.section != .favorite {
                items.append(RowAction(id: "split", title: "Split with Current Tab", symbol: "rectangle.split.2x1", kind: .run { _ = store.makeSplit([active, node.id]) }))
            }
            if let move = organization.move { items.append(move) }
        }
        // (a page or a folder: the panel offers every folder of the Space, nested ones too, with a filter, the last used, and the top level)
        if MoveToFolder.isOffered(for: node, in: store) {
            items.append(RowAction(id: "moveToFolder", title: "Move to Folder…", symbol: "folder", identifier: "moveToFolder", kind: .run { presentMoveToFolder(node) }))
        }
        if node.kind != .split {
            items.append(RowAction(id: "rename", title: "Rename", symbol: "pencil", kind: .run {
                renameText = node.userTitle ?? (node.isPage ? node.displayTitle : node.title)
                // (an alert is not shown over a popover that is still on its way out)
                if actionsFor != nil { actionsFor = nil; DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) { renaming = node } } else { renaming = node }
            }))
        }
        items.append(RowAction(id: "delete", title: "Delete", symbol: "trash", destructive: true, kind: .run {
            environment.engine.discard(node.id, keepState: false)
            if node.section == .today, node.isPage { store.close(node.id) } else { store.remove(node.id) }
        }))
        return items
    }

    /// `siblings` are the rows shown; sleeping pins may sit between them in the store, so the drop is placed before the same visible
    /// neighbour in the store's own order.
    private func move(_ siblings: [Node], from source: IndexSet, to destination: Int) {
        guard let from = source.first, siblings.indices.contains(from) else { return }
        let moving = siblings[from]
        let to = destination > from ? destination - 1 : destination
        let all: [Node]
        if let parent = moving.parentID { all = store.children(of: parent) }
        else if let space = moving.spaceID { all = moving.section == .pinned ? store.pinned(in: space) : store.today(in: space) }
        else { all = siblings }
        let others = all.filter { $0.id != moving.id }
        let visibleOthers = siblings.filter { $0.id != moving.id }
        let index = to < visibleOthers.count ? (others.firstIndex { $0.id == visibleOthers[to].id } ?? others.count) : others.count
        store.reorder(moving.id, toSiblingIndex: index)
    }

    // MARK: Footer

    /// Icons close together at the bottom left and the new tab button at the right, as low on the screen as a wide window lets them stand.
    private var footer: some View {
        HStack(spacing: 2) {
            if let onHide {
                // (the column already shows the Space, in the ring round its icon at the top: the toggle keeps the sidebar symbol, owner 2026-12-01)
                Button(action: onHide) { Label("Hide Sidebar", systemImage: "sidebar.leading") }
                    .accessibilityIdentifier("hideSidebar")
            }
            Button(action: onOpenSettings) { Label("Settings", systemImage: "gearshape") }
                .accessibilityIdentifier("openSettings")
            Button { showingAllSnoozed = true } label: { Label("All Snoozed", systemImage: "alarm") }
                .accessibilityIdentifier("openAllSnoozed")
            Button { showingArchive = true } label: { Label("Archive", systemImage: "archivebox") }
                .accessibilityIdentifier("openArchive")
            Spacer()
            Button(action: onNewTab) { Label("New Tab", systemImage: "plus") }
                .buttonStyle(.borderedProminent)
                .accessibilityIdentifier("newTab")
        }
        .labelStyle(.iconOnly)
        .buttonStyle(FooterIconStyle())
        .padding(.horizontal, 10).padding(.top, 6).padding(.bottom, edgeToEdge ? 8 : 6)
        .background(.bar)
    }
}

/// The footer's icon buttons: a 36 x 32 pt target each, so they can stand close together and still be hit.
private struct FooterIconStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .foregroundStyle(.tint)
            .frame(width: 36, height: 32)
            .contentShape(Rectangle())
            .opacity(configuration.isPressed ? 0.45 : 1)
    }
}

// MARK: - Archive

struct ArchiveView: View {
    let environment: AppEnvironment
    let spaceID: UUID
    let onRestore: (UUID) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            let items = environment.store.archive.filter { $0.spaceID == spaceID }
            List {
                if items.isEmpty { Text("Closed tabs appear here.").foregroundStyle(.secondary) }
                ForEach(items) { item in
                    Button { onRestore(item.id) } label: {
                        HStack {
                            SiteTile(url: item.url, title: item.title, size: 26)
                            VStack(alignment: .leading) {
                                Text(item.title).lineLimit(1)
                                Text(item.archivedAt, style: .relative).font(.caption).foregroundStyle(.secondary)
                            }
                        }
                    }
                }
            }
            .navigationTitle("Archive")
            .toolbar { ToolbarItem(placement: .topBarTrailing) { Button("Done") { dismiss() } } }
        }
    }
}

// MARK: - Space editor

enum SpaceEditorTarget: Identifiable {
    case create(profileID: UUID)
    case edit(UUID)
    var id: String {
        switch self {
        case .create(let profile): "create-\(profile)"
        case .edit(let space): "edit-\(space)"
        }
    }
}

struct SpaceEditorView: View {
    let environment: AppEnvironment
    let target: SpaceEditorTarget
    let onFinish: (UUID?) -> Void

    @State private var name = ""
    @State private var themeID = "aurora"
    @State private var symbol = "🌙"
    @State private var profileID: UUID?
    @State private var newProfileName = ""
    @State private var creatingProfile = false
    @State private var loaded = false

    /// Emoji, as the desktop's Spaces use (it accepts a single emoji as a Space's icon). A Space that still has an older symbol keeps it
    /// until the person picks another.
    private static let symbols = ["🌙", "🏠", "💼", "🎓", "🛒", "🎮", "❤️", "✈️", "🔨", "📚", "⭐️", "🌿",
                                  "⚡️", "🎨", "🎵", "💰", "🧪", "☕️"]

    var body: some View {
        NavigationStack {
            Form {
                Section("Name") {
                    TextField("Space name", text: $name).accessibilityIdentifier("spaceName")
                }
                if case .create = target {
                    Section {
                        Picker("Profile", selection: Binding(get: { creatingProfile ? nil : profileID },
                                                              set: { profileID = $0; creatingProfile = false })) {
                            ForEach(environment.store.profiles) { profile in Text(profile.name).tag(Optional(profile.id)) }
                        }
                        Toggle("New Profile", isOn: $creatingProfile).accessibilityIdentifier("newProfileToggle")
                        if creatingProfile {
                            TextField("Profile name", text: $newProfileName).accessibilityIdentifier("profileName")
                        }
                    } header: { Text("Profile") } footer: {
                        Text("A Profile keeps its own logins and site data, separate from every other Profile.")
                    }
                }
                Section("Colour") {
                    LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 5), spacing: 12) {
                        ForEach(SpaceTheme.all) { theme in
                            Circle().fill(theme.gradient).frame(width: 38, height: 38)
                                .overlay(Circle().strokeBorder(.primary, lineWidth: theme.id == themeID ? 2 : 0).padding(-3))
                                .onTapGesture { themeID = theme.id }
                                .accessibilityLabel(theme.name)
                        }
                    }.padding(.vertical, 4)
                }
                Section("Icon") {
                    LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 6), spacing: 12) {
                        ForEach((Self.symbols.contains(symbol) ? [] : [symbol]) + Self.symbols, id: \.self) { name in
                            SpaceGlyph(symbol: name, size: 20).frame(width: 38, height: 38)
                                .background(symbol == name ? Color.accentColor.opacity(0.25) : .clear, in: RoundedRectangle(cornerRadius: 10))
                                .onTapGesture { symbol = name }
                        }
                    }
                }
            }
            .navigationTitle(isCreate ? "New Space" : "Edit Space")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { onFinish(nil) } }
                ToolbarItem(placement: .confirmationAction) {
                    Button(isCreate ? "Create" : "Save", action: save)
                        .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty
                                  || (creatingProfile && newProfileName.trimmingCharacters(in: .whitespaces).isEmpty))
                        .accessibilityIdentifier("saveSpace")
                }
            }
        }
        .onAppear(perform: load)
    }

    private var isCreate: Bool { if case .create = target { true } else { false } }

    private func load() {
        guard !loaded else { return }
        loaded = true
        switch target {
        case .create(let id):
            profileID = id
            themeID = SpaceTheme.all[environment.store.spaces.count % SpaceTheme.all.count].id
        case .edit(let id):
            if let space = environment.store.space(id) {
                name = space.name; themeID = space.themeID; symbol = space.symbol
            }
        }
    }

    private func save() {
        let trimmed = name.trimmingCharacters(in: .whitespaces)
        let store = environment.store
        switch target {
        case .create(let fallback):
            var owner = profileID ?? fallback
            if creatingProfile {
                let profile = store.addProfile(named: newProfileName.trimmingCharacters(in: .whitespaces))
                owner = profile.id
                // The new Profile starts with a Space; this one replaces its default name and look.
                if let first = store.spaces(in: profile.id).first {
                    store.updateSpace(first.id, name: trimmed, themeID: themeID, symbol: symbol)
                    onFinish(first.id)
                    return
                }
            }
            let space = store.addSpace(named: trimmed, in: owner, themeID: themeID, symbol: symbol)
            onFinish(space?.id)
        case .edit(let id):
            store.updateSpace(id, name: trimmed, themeID: themeID, symbol: symbol)
            onFinish(nil)
        }
    }
}


/// What a sidebar row does when it is pressed and when it is dragged: a carry (the iPad's sidebar and drawer, and the phone's Spaces sheet), with the row's actions as a
/// popover after a still press and as VoiceOver actions.
private struct RowInteractions<Actions: View, Accessible: View>: ViewModifier {
    let node: Node
    let dropState: SidebarDragState
    @Binding var actionsFor: UUID?
    /// Asked when the actions are opened, not before: where the row is then decides.
    let arrowEdge: () -> Edge
    @ViewBuilder let actions: () -> Actions
    @ViewBuilder let accessible: () -> Accessible

    func body(content: Content) -> some View {
        // (read here, so that opening the actions runs this again, with the edge asked for at that moment)
        let open = actionsFor == node.id
        content
            .sidebarDropTarget(node, state: dropState)
            .sidebarCarriable(node, state: dropState) { actionsFor = node.id }
            .accessibilityActions { accessible() }
            .popover(isPresented: Binding(get: { actionsFor == node.id }, set: { if !$0, actionsFor == node.id { actionsFor = nil } }),
                     attachmentAnchor: .rect(.bounds), arrowEdge: open ? arrowEdge() : .top) { actions() }
    }
}
