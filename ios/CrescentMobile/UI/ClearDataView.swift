import SwiftUI
import WebKit

/// Settings › Clear Browsing Data. Each Profile is a section (its cookies, site data and cache are shared by its Spaces, so that is the unit they are cleared
/// in) with its Spaces listed under it, each with its icon and what it holds. A Profile's Clear Data wipes everything of it; a Space's Clear forgets only its
/// closed tabs. Select picks several Profiles; Clear All Data wipes every Profile. Nothing is cleared before it is confirmed.
struct ClearDataView: View {
    let environment: AppEnvironment

    /// A clearing that waits for the person's confirmation.
    enum Pending: Identifiable, Equatable {
        case closedTabs(space: UUID)
        case profiles([UUID])
        var id: String {
            switch self {
            case .closedTabs(let space): "space-\(space)"
            case .profiles(let ids): "profiles-\(ids.map(\.uuidString).joined(separator: ","))"
            }
        }
    }

    @State private var selecting = false
    @State private var picked: Set<UUID> = []
    @State private var pending: Pending?
    /// Sites with data, per Profile (asked of WebKit; absent until it answers).
    @State private var sites: [UUID: Int] = [:]
    /// What was just cleared (a Profile's or a Space's id), until the page is left.
    @State private var cleared: Set<UUID> = []
    /// A clearing is under way: nothing else is started meanwhile.
    @State private var clearing = false

    private var store: TabStore { environment.store }

    var body: some View {
        List {
            ForEach(store.profiles) { profile in
                Section {
                    profileRow(profile)
                    ForEach(store.spaces(in: profile.id)) { space in spaceRow(space) }
                }
            }
            Section {} footer: {
                Text("Cookies, site data and cache belong to a Profile and are shared by its Spaces, so Clear Data wipes them for all of them, along with their closed tabs and any private tabs. A Space's Clear forgets only its closed tabs. Open tabs and pins always stay.")
            }
        }
        .disabled(clearing)
        .navigationTitle("Clear Browsing Data")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar { bottomBar }
        .task { await refreshSites() }
        .confirmationDialog(title(for: pending), isPresented: Binding(get: { pending != nil }, set: { if !$0 { pending = nil } }),
                            titleVisibility: .visible, presenting: pending) { item in
            Button(item.isClosedTabs ? "Clear Closed Tabs" : "Clear Data", role: .destructive) { Task { await clear(item) } }
                .accessibilityIdentifier("confirmClear")
        } message: { item in
            Text(message(for: item))
        }
    }

    // MARK: Rows

    private func profileRow(_ profile: Profile) -> some View {
        let isPicked = picked.contains(profile.id)
        return HStack(spacing: 12) {
            if selecting {
                Image(systemName: isPicked ? "checkmark.circle.fill" : "circle")
                    .font(.title3).foregroundStyle(isPicked ? Color.accentColor : Color.secondary)
                    .accessibilityHidden(true)
            }
            ProfileBadge(profile: profile, size: 36)
            VStack(alignment: .leading, spacing: 2) {
                Text(profile.name).font(.headline).lineLimit(1)
                Text(profileSummary(profile)).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                if cleared.contains(profile.id) { clearedLabel }
            }
            Spacer(minLength: 8)
            if !selecting {
                Button("Clear Data") { pending = .profiles([profile.id]) }
                    .buttonStyle(.bordered).tint(.red).controlSize(.small)
                    .accessibilityIdentifier("clearProfile-\(profile.name)")
                    .accessibilityLabel("Clear all browsing data for \(profile.name)")
            }
        }
        .contentShape(Rectangle())
        .onTapGesture { if selecting { toggle(profile.id) } }
        .accessibilityElement(children: selecting ? .combine : .contain)
        .accessibilityAddTraits(selecting && isPicked ? .isSelected : [])
        .accessibilityIdentifier("profileRow-\(profile.name)")
    }

    private func spaceRow(_ space: Space) -> some View {
        let closed = store.closedTabCount(in: space.id)
        return HStack(spacing: 12) {
            SpaceBadge(space: space, size: 30)
            VStack(alignment: .leading, spacing: 2) {
                Text(space.name).font(.body).lineLimit(1)
                Text(spaceSummary(space)).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                if cleared.contains(space.id) { clearedLabel }
            }
            Spacer(minLength: 8)
            if !selecting {
                Button("Clear") { pending = .closedTabs(space: space.id) }
                    .buttonStyle(.bordered).controlSize(.small)
                    .disabled(closed == 0)
                    .accessibilityIdentifier("clearSpace-\(space.name)")
                    .accessibilityLabel("Clear the closed tabs in \(space.name)")
            }
        }
        .padding(.leading, 20)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("spaceRow-\(space.name)")
    }

    private var clearedLabel: some View {
        HStack(spacing: 4) {
            Image(systemName: "checkmark.circle.fill")
            Text("Cleared")
        }
        .font(.caption.weight(.semibold)).foregroundStyle(.green)
        .accessibilityElement(children: .combine)
    }

    // MARK: The bar at the bottom

    @ToolbarContentBuilder
    private var bottomBar: some ToolbarContent {
        ToolbarItemGroup(placement: .bottomBar) {
            if selecting {
                Button("Cancel") { selecting = false; picked = [] }
                    .disabled(clearing)
                    .accessibilityIdentifier("clearCancelSelect")
                Spacer()
                Button("Clear Selected (\(picked.count))", role: .destructive) { pending = .profiles(store.profiles.map(\.id).filter(picked.contains)) }
                    .disabled(picked.isEmpty || clearing)
                    .accessibilityIdentifier("clearSelected")
            } else {
                if store.profiles.count > 1 {
                    Button("Select") { selecting = true }
                        .disabled(clearing)
                        .accessibilityIdentifier("clearSelect")
                }
                Spacer()
                Button("Clear All Data", role: .destructive) { pending = .profiles(store.profiles.map(\.id)) }
                    .disabled(clearing)
                    .accessibilityIdentifier("clearAll")
            }
        }
    }

    private func toggle(_ id: UUID) {
        if picked.contains(id) { picked.remove(id) } else { picked.insert(id) }
    }

    // MARK: Words

    static func count(_ n: Int, _ one: String, _ many: String) -> String { "\(n) \(n == 1 ? one : many)" }

    private func spaceSummary(_ space: Space) -> String {
        [Self.count(store.openTabCount(in: space.id), "tab", "tabs"),
         Self.count(store.pinCount(in: space.id), "pin", "pins"),
         Self.count(store.closedTabCount(in: space.id), "closed tab", "closed tabs")].joined(separator: " · ")
    }

    private func profileSummary(_ profile: Profile) -> String {
        var parts = [Self.count(store.spaces(in: profile.id).count, "Space", "Spaces")]
        if let count = sites[profile.id] { parts.append(count == 0 ? "no website data" : Self.count(count, "site with data", "sites with data")) }
        // (while private browsing is locked the person has not shown it is theirs: how many private tabs a Profile has is not told, nor which Profiles have any)
        let privateTabs = environment.privateLock.isLocked ? 0 : store.privateTabCount(in: profile.id)
        if privateTabs > 0 { parts.append(Self.count(privateTabs, "private tab", "private tabs")) }
        return parts.joined(separator: " · ")
    }

    private func title(for item: Pending?) -> String { item.map { Self.title(for: $0, store: store) } ?? "" }
    private func message(for item: Pending) -> String { Self.message(for: item, store: store, privateLocked: environment.privateLock.isLocked) }

    static func title(for item: Pending, store: TabStore) -> String {
        switch item {
        case .closedTabs(let id):
            let name = store.space(id)?.name ?? "this Space"
            return "Clear \(count(store.closedTabCount(in: id), "closed tab", "closed tabs")) in \(name)?"
        case .profiles(let ids):
            if ids.count == 1, let profile = store.profile(ids[0]) { return "Clear all browsing data for \(profile.name)?" }
            return ids.count == store.profiles.count ? "Clear all browsing data?" : "Clear browsing data for \(ids.count) Profiles?"
        }
    }

    /// What a clearing will do, and what it leaves, in words.
    static func message(for item: Pending, store: TabStore, privateLocked: Bool = false) -> String {
        switch item {
        case .closedTabs:
            return "They leave the Archive for good. Open tabs, pins, cookies and site data are not touched."
        case .profiles(let ids):
            let names = ids.compactMap { store.profile($0)?.name }.formatted(.list(type: .and))
            let closed = ids.flatMap { store.spaces(in: $0) }.reduce(0) { $0 + store.closedTabCount(in: $1.id) }
            let privateTabs = privateLocked ? 0 : ids.reduce(0) { $0 + store.privateTabCount(in: $1) }
            var text = "Clears the cookies, site data and cache of \(names) (shared by their Spaces), \(count(closed, "closed tab", "closed tabs"))"
            text += privateLocked ? ", their private tabs and the tab-switcher pictures of their tabs" : privateTabs > 0 ? ", \(count(privateTabs, "private tab", "private tabs")) and the tab-switcher pictures of their tabs" : " and the tab-switcher pictures of their tabs"
            if ids.count == store.profiles.count { text += ", and zoom levels" }
            return text + ". Open tabs and pins stay."
        }
    }

    // MARK: Clearing

    private func refreshSites() async {
        for profile in store.profiles { sites[profile.id] = await environment.engine.profileStores.siteCount(profileID: profile.id) }
    }

    private func clear(_ item: Pending) async {
        switch item {
        case .closedTabs(let id):
            store.clearArchive(spaceIDs: [id])
            cleared.insert(id)
        case .profiles(let ids):
            clearing = true
            let known = ids.filter { store.profile($0) != nil }
            await environment.clearBrowsingData(profileIDs: known)
            for id in known { cleared.insert(id); for space in store.spaces(in: id) { cleared.insert(space.id) } }
            selecting = false
            picked = []
            await refreshSites()
            clearing = false
        }
    }
}

private extension ClearDataView.Pending {
    var isClosedTabs: Bool { if case .closedTabs = self { true } else { false } }
}

/// A Profile's icon: its emoji as the desktop has it, else a person.
struct ProfileBadge: View {
    let profile: Profile
    var size: CGFloat = 32

    var body: some View {
        ZStack {
            Circle().fill(Color.secondary.opacity(0.18))
            if let icon = profile.icon, !icon.isEmpty {
                Text(icon).font(.system(size: size * 0.52))
            } else {
                Image(systemName: "person.fill").font(.system(size: size * 0.45, weight: .semibold)).foregroundStyle(.secondary)
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}
