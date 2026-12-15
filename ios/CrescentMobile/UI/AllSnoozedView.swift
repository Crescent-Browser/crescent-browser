import SwiftUI

/// Everything that is asleep now, across every Space and Profile, soonest first: one place to see what will come back and when (docs/plans/all-snoozed-list.md).
/// A Space's own sleeping pins are in its Snoozed section; this is all of them. No summary and nothing leaves the phone.
struct AllSnoozedView: View {
    let environment: AppEnvironment
    /// Opens the page (and so wakes it, as everywhere else) and shows its Space.
    let onOpen: (UUID) -> Void
    /// Shows the pin's Space without opening the page.
    let onShowInSpace: (UUID) -> Void
    @Environment(\.dismiss) private var dismiss
    @Environment(\.dynamicTypeSize) private var textSize

    /// The time snoozes are read against, moved on every minute so the times left change and a pin that wakes leaves the list while it is open.
    @State private var now = Date()
    @State private var clock = Timer.publish(every: 60, on: .main, in: .common).autoconnect()

    private var store: TabStore { environment.store }

    var body: some View {
        NavigationStack {
            let sleeping = store.allSnoozed(now: now)
            Group {
                if sleeping.isEmpty { emptyState } else { list(sleeping) }
            }
            .navigationTitle("Snoozed")
            .toolbar { ToolbarItem(placement: .topBarTrailing) { Button("Done") { dismiss() } } }
        }
        .onReceive(clock) { now = $0 }
    }

    private var emptyState: some View {
        VStack(spacing: 8) {
            Image(systemName: "alarm").font(.system(size: 34)).foregroundStyle(.secondary)
            Text("Nothing is snoozed").font(.headline)
            Text("Pins you snooze with Remind Me wait here until they wake.")
                .font(.subheadline).foregroundStyle(.secondary).multilineTextAlignment(.center)
        }
        .padding(32)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("allSnoozedEmpty")
    }

    private func list(_ sleeping: [Node]) -> some View {
        List {
            ForEach(sleeping) { node in row(node) }
        }
        .accessibilityIdentifier("allSnoozedList")
    }

    /// The Profile's name as the row says it ("" when it has none: then nothing is said of it).
    private func profileName(of node: Node) -> String {
        guard store.profiles.count > 1 else { return "" }
        return store.profile(node.profileID)?.name.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
    }

    /// "Space › Folder", with the Profile in front when the phone has more than one.
    private func place(of node: Node) -> String {
        let folders = store.ancestors(of: node.id).filter { $0.kind == .folder }.reversed().map(\.displayTitle)
        let path = ([node.spaceID.flatMap { store.space($0) }?.name ?? ""] + folders).filter { !$0.isEmpty }.joined(separator: " › ")
        let profile = profileName(of: node)
        return profile.isEmpty ? path : "\(profile) · \(path)"
    }

    private func row(_ node: Node) -> some View {
        let left = node.snoozeUntil.map { Snooze.chipText($0, now: now) } ?? ""
        let spaceName = node.spaceID.flatMap { store.space($0) }?.name ?? ""
        let space = spaceName.isEmpty ? "" : ", in \(spaceName)"
        let profile = profileName(of: node).isEmpty ? "" : ", \(profileName(of: node)) Profile"
        let timeLeft = Label(left, systemImage: "alarm")
            .font(.caption.monospacedDigit().weight(.semibold))
            .foregroundStyle(.secondary)
            .labelStyle(.titleAndIcon)
        return Button { onOpen(node.id) } label: {
            HStack(spacing: 10) {
                SiteTile(url: node.savedURL ?? node.url, title: node.displayTitle, size: 30)
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 6) {
                        Text(node.displayTitle).lineLimit(textSize.isAccessibilitySize ? 3 : 1)
                        if node.capture != nil { Image(systemName: "camera.viewfinder").font(.caption.weight(.semibold)).foregroundStyle(.secondary) }
                    }
                    Text(place(of: node)).font(.caption).foregroundStyle(.secondary).lineLimit(textSize.isAccessibilitySize ? 3 : 1)
                    if textSize.isAccessibilitySize { timeLeft }          // at the largest sizes the time goes under the title, which keeps the width
                }
                if !textSize.isAccessibilitySize {
                    Spacer(minLength: 8)
                    timeLeft
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(node.displayTitle)
        .accessibilityValue("snoozed, \(left) left\(space)\(profile)")
        .accessibilityIdentifier("allSnoozed-\(node.displayTitle)")
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            // From the edge inwards, as in a Space's Snoozed section: Delete (red), Wake, Unpin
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
            if store.canSnooze(node.id) {
                Menu("Remind Me", systemImage: "alarm") {
                    ForEach(Snooze.presets()) { preset in
                        Button("\(preset.chip) · \(Snooze.wakeText(preset.until))") { store.setSnooze(node.id, until: preset.until) }
                    }
                }
            }
            if let space = node.spaceID { Button("Show in Space", systemImage: "square.stack") { onShowInSpace(space) } }
        }
    }
}
