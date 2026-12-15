import SwiftUI

/// One choice among a sidebar row's actions: what it is called and shows, whether it is destructive, and what it does (or the choices it opens).
///
/// The actions are described once, here, and drawn twice: by the system's own menu (`RowActionNative`, the Favorites tiles' context menu) and by `RowActionsPopover`
/// (the popover a still press on a row opens). The popover is not the system's menu and is not a `List` either: a grouped list inside a popover is a card inside a card,
/// and a list has no height of its own, so the popover was a fixed 400 pt tall with the choices at the top of it (owner, 2026-12-02).
struct RowAction: Identifiable {
    enum Kind {
        case run(() -> Void)
        case choices([RowAction])
    }

    let id: String
    let title: String
    var symbol: String? = nil
    var destructive = false
    /// For a UI test (set only where one looks for the choice by it).
    var identifier: String? = nil
    var accessibilityHint: String = ""
    var sectionTitle: String? = nil
    let kind: Kind

    var choices: [RowAction]? {
        if case .choices(let all) = kind { return all }
        return nil
    }
}

/// A choice drawn as the system's menu item (a context menu, or a menu in a menu).
struct RowActionNative: View {
    let item: RowAction

    var body: some View {
        switch item.kind {
        case .run(let run):
            Button(role: item.destructive ? .destructive : nil, action: run) { label }
                .accessibilityIdentifier(item.identifier ?? "")
                .accessibilityHint(item.accessibilityHint)
        case .choices(let choices):
            Menu {
                if let title = item.sectionTitle {
                    Section(title) { ForEach(choices) { RowActionNative(item: $0) } }
                } else {
                    ForEach(choices) { RowActionNative(item: $0) }
                }
            } label: { label }
        }
    }

    @ViewBuilder private var label: some View {
        if let symbol = item.symbol { Label(item.title, systemImage: symbol) } else { Text(item.title) }
    }
}

/// The choices as one card: icon and name on every line, a hairline between them, the red of Delete, and a line that opens its own choices (Remind Me, Move to Space)
/// takes the card over with a way back at the top. As tall as its lines (a name that does not fit one line takes two), and no taller than there is room: the card is a
/// scroll view whose ideal height is its content's, so a popover the system makes shorter than that (a row near the middle of a short screen) scrolls to the last choice
/// and does not cut it off.
struct RowActionsPopover: View {
    let items: [RowAction]
    /// Called once a choice that does something has been made, so the popover can be put away.
    let didChoose: () -> Void

    /// The line that opened its own choices, by id: its choices are read from `items` each time the card is drawn, so a Space that sync renamed or removed while the
    /// card was open is not offered as it was.
    @State private var openID: String?
    @State private var measured: CGFloat = 0
    @ScaledMetric(relativeTo: .body) private var lineHeight: CGFloat = 46
    @Environment(\.displayScale) private var scale

    static let width: CGFloat = 280
    static var tallest: CGFloat { UITestHooks.shortActions ? 150 : 440 }

    var body: some View {
        let open = openID.flatMap { id in items.first { $0.id == id && $0.choices != nil } }
        let shown = open?.choices ?? items
        let lines = shown.count + (open == nil ? 0 : 1)
        let estimate = CGFloat(lines) * lineHeight + CGFloat(max(0, lines - 1)) / scale
        ScrollView {
            VStack(spacing: 0) {
                if let open {
                    back(open)
                    divider
                }
                ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                    line(item)
                    if index < shown.count - 1 { divider }
                }
            }
            .background(GeometryReader { content in Color.clear.preference(key: ContentHeight.self, value: content.size.height) })
        }
        .onPreferenceChange(ContentHeight.self) { measured = $0 }
        .scrollBounceBehavior(.basedOnSize)
        .frame(width: Self.width)
        .frame(minHeight: 0, idealHeight: min(measured > 0 ? measured : estimate, Self.tallest), maxHeight: Self.tallest)
        .animation(.easeInOut(duration: 0.18), value: openID)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("rowActions")
    }

    private var divider: some View {
        Rectangle().fill(.primary.opacity(0.12)).frame(height: 1 / scale).padding(.leading, 54)
    }

    private func line(_ item: RowAction) -> some View {
        Button {
            if item.choices != nil {
                openID = item.id
            } else if case .run(let run) = item.kind {
                run()
                didChoose()
            }
        } label: {
            HStack(spacing: 12) {
                if let symbol = item.symbol {
                    Image(systemName: symbol).frame(width: 26).accessibilityHidden(true)
                }
                // (a long name wraps: two Spaces of the same name in two Profiles differ only at the end of it)
                Text(item.title).lineLimit(2).fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 8)
                if item.choices != nil {
                    Image(systemName: "chevron.right").font(.footnote.weight(.semibold)).foregroundStyle(.secondary).accessibilityHidden(true)
                }
            }
            .foregroundStyle(item.destructive ? Color.red : Color.primary)
            .padding(.horizontal, 16)
            .padding(.vertical, 8)
            .frame(minHeight: lineHeight)
            .contentShape(Rectangle())
        }
        .buttonStyle(PressedLine())
        .accessibilityLabel(item.title)
        .accessibilityIdentifier(item.identifier ?? "")
    }

    private func back(_ parent: RowAction) -> some View {
        Button { openID = nil } label: {
            HStack(spacing: 12) {
                Image(systemName: "chevron.left").font(.footnote.weight(.semibold)).frame(width: 26).accessibilityHidden(true)
                Text(parent.title).fontWeight(.semibold).lineLimit(2).fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            .foregroundStyle(Color.primary)
            .padding(.horizontal, 16)
            .padding(.vertical, 8)
            .frame(minHeight: lineHeight)
            .contentShape(Rectangle())
        }
        .buttonStyle(PressedLine())
        .accessibilityLabel("Back")
        .accessibilityIdentifier("rowActionsBack")
    }
}

/// How tall the card's lines are, as drawn.
private struct ContentHeight: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = nextValue() }
}

/// A line of the card is lit while it is pressed.
private struct PressedLine: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.background(configuration.isPressed ? Color.primary.opacity(0.14) : .clear)
    }
}

/// Organization choices shared by the Spaces rows, the switcher and their accessibility actions.
@MainActor
struct PageOrganizationMenu {
    private(set) var primary: [RowAction] = []
    private(set) var move: RowAction?
    var items: [RowAction] { primary + [move].compactMap { $0 } }

    init(node: Node, store: TabStore, shownElsewhere: Set<UUID>, displayedSpace: UUID,
         choosePin: (() -> Void)? = nil, chooseSnooze: (() -> Void)? = nil,
         perform: @escaping (PageOrganization) -> Void) {
        let source = CardSource(node)
        guard store.cardRefusal(source, shownElsewhere: shownElsewhere) == nil else { return }
        func allowed(_ action: PageOrganization) -> Bool {
            store.organizationRefusal(source, action: action, shownElsewhere: shownElsewhere) == nil
        }
        if node.section == .today, let home = node.spaceID {
            let action = PageOrganization.pin(PinChoice(spaceID: home, folderID: nil, until: nil))
            if allowed(action) {
                primary.append(RowAction(id: "pin", title: choosePin == nil ? "Pin" : "Pin to…", symbol: "pin",
                                         identifier: choosePin == nil ? nil : "card-organize-\(node.id)", kind: .run(choosePin ?? { perform(action) })))
            }
        } else if node.section == .pinned, let home = node.spaceID {
            primary.append(RowAction(id: "pin", title: "Unpin", symbol: "pin.slash", identifier: choosePin == nil ? nil : "card-organize-\(node.id)",
                                     accessibilityHint: "Clears the saved address and keeps the current page", kind: .run { perform(.unpin(home)) }))
            let reminders = Snooze.presets().filter { allowed(.remind($0.until)) }.map { preset in
                RowAction(id: "remind-\(preset.chip)", title: "\(preset.chip) · \(Snooze.wakeText(preset.until))",
                          kind: .run { perform(.remind(preset.until)) })
            }
            if !reminders.isEmpty {
                primary.append(RowAction(id: "remind", title: "Remind Me", symbol: "alarm", kind: .choices(reminders)))
            }
            if node.snoozeUntil != nil {
                primary.append(RowAction(id: "wake", title: "Wake Now", symbol: "alarm.waves.left.and.right", kind: .run { perform(.remind(nil)) }))
            }
        } else if node.section == .favorite, choosePin != nil, store.space(displayedSpace)?.profileID == node.profileID {
            primary.append(RowAction(id: "unfavorite", title: "Unpin to This Space", symbol: "star.slash",
                                     kind: .run { perform(.unpin(displayedSpace)) }))
        }
        if let home = node.spaceID, let chooseSnooze {
            let choice = PinChoice(spaceID: home, folderID: nil, until: Date().addingTimeInterval(3600))
            if allowed(node.section == .pinned ? .snooze(choice) : .pin(choice)) {
                primary.append(RowAction(id: "snooze", title: "Snooze…", symbol: "moon.zzz",
                                         kind: .run(chooseSnooze)))
            }
        }
        let others = store.spaces.filter { $0.id != node.spaceID && allowed(.move($0.id)) }
        if !others.isEmpty {
            let choices = others.map { space in
                RowAction(id: "to-\(space.id)", title: "\(space.name) · \(store.profile(space.profileID)?.name ?? "")",
                          kind: .run { perform(.move(space.id)) })
            }
            move = RowAction(id: "moveToSpace", title: "Move to Space", symbol: "arrow.right.square",
                             sectionTitle: choosePin == nil ? nil : node.spaceID.flatMap(store.space).map {
                                 "In \($0.name) · \(store.profile($0.profileID)?.name ?? "")"
                             }, kind: .choices(choices))
        }
    }
}

struct AccessibleRowActions: View {
    let items: [RowAction]

    var body: some View {
        ForEach(items) { item in
            if let choices = item.choices {
                ForEach(choices) { choice in
                    if case .run(let run) = choice.kind {
                        Button("\(item.title), \(choice.title)", action: run)
                    }
                }
            } else {
                RowActionNative(item: item)
            }
        }
    }
}
