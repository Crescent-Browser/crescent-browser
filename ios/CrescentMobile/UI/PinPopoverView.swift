import SwiftUI

/// Where a pin goes, and whether it snoozes: Pin to.
struct PinChoice: Equatable {
    var spaceID: UUID
    var folderID: UUID?
    var until: Date?
}

/// Pin to, as Arc's: a card over the page sheet. It lists the Spaces, each as a Space (its own coloured tile, "Space" under the name),
/// and under a Space its folders and subfolders, opened with the chevron; one Space is open at a time, and its row stays at the top of
/// the list while its folders scroll under it, so it can always be folded again. Tapping a Space or a folder pins the page there at once;
/// a tap outside cancels. Below the list, always in view, **Remind me** (snooze): Off by default, or one of the desktop's times.
struct PinPopoverView: View {
    enum Mode {
        case pin, snooze

        var showsOff: Bool { self == .pin }
        var initialPreset: Int { showsOff ? -1 : Snooze.tomorrowPresetID }
        var title: String { self == .pin ? "Pin to" : "Snooze to" }
        var subtitle: String {
            self == .pin ? "A Space, or a folder in it" : "Pinned there, hidden until it wakes"
        }
    }

    /// A Space and the folders in its Pinned section (depth first, each with its depth: 1 for a folder at the top of the Space).
    struct SpaceTarget: Identifiable, Equatable {
        struct Folder: Identifiable, Equatable {
            let id: UUID
            let name: String
            let depth: Int
        }
        let id: UUID
        let symbol: String
        let name: String
        let themeID: String
        /// The Profile, when the phone has more than one (the list is grouped under it).
        let profile: String?
        let folders: [Folder]
        /// The Space the page is in now: its folders are shown open.
        let isCurrent: Bool
    }

    let spaces: [SpaceTarget]
    let mode: Mode
    /// The room there is above the Pin tile; the list shows less on a smaller phone so the card never runs off the screen.
    var maxHeight: CGFloat = 420
    let onPin: (PinChoice) -> Void

    @State private var preset: Int
    @State private var opened = Date()
    /// The one Space whose folders are shown (the page's own Space at first, when it has folders).
    @State private var expanded: UUID?

    init(spaces: [SpaceTarget], mode: Mode = .pin, maxHeight: CGFloat = 420, onPin: @escaping (PinChoice) -> Void) {
        self.spaces = spaces
        self.mode = mode
        self.maxHeight = maxHeight
        self.onPin = onPin
        _preset = State(initialValue: mode.initialPreset)
        _expanded = State(initialValue: spaces.first { $0.isCurrent && !$0.folders.isEmpty }?.id)
    }

    static let width: CGFloat = 310
    static let spaceRow: CGFloat = 54
    static let folderRow: CGFloat = 44
    static let profileHeader: CGFloat = 30
    /// The popup without its list: the title, Remind me and the line under it.
    static let chrome: CGFloat = 140
    static let background = Prism.void4

    private var presets: [Snooze.Preset] { Snooze.presets(now: opened) }
    private var until: Date? { presets.first { $0.id == preset }?.until }

    // MARK: Building the list

    /// Every Space of every Profile, with its folders, for a page now in the `current` Space.
    @MainActor
    static func targets(in store: TabStore, current: UUID?) -> [SpaceTarget] {
        let several = store.profiles.count > 1
        var result: [SpaceTarget] = []
        for profile in store.profiles {
            for space in store.spaces(in: profile.id) {
                // depth first: a folder, then what is inside it, one step deeper
                var folders: [SpaceTarget.Folder] = []
                var stack: [(node: Node, depth: Int)] = store.pinned(in: space.id).filter { $0.kind == .folder }.reversed().map { ($0, 1) }
                while let (node, depth) = stack.popLast() {
                    folders.append(.init(id: node.id, name: node.title.isEmpty ? "Untitled Folder" : node.title, depth: depth))
                    stack += store.children(of: node.id).filter { $0.kind == .folder }.reversed().map { ($0, depth + 1) }
                }
                result.append(SpaceTarget(id: space.id, symbol: space.symbol, name: space.name, themeID: space.themeID,
                                          profile: several ? profile.name : nil, folders: folders, isCurrent: space.id == current))
            }
        }
        return result
    }

    /// The most the list grows to: eight and a half Space rows (a half row says there is more).
    static let maxList: CGFloat = 8.5 * spaceRow

    /// The list's height: all of it, with the Space that has the most folders open, when that fits; else as much as the room allows (at
    /// least two and a half Space rows, at most `maxList`). Worked out once for the card, so opening a Space never makes the card jump.
    static func listHeight(for spaces: [SpaceTarget], maxHeight: CGFloat) -> CGFloat {
        let headers = Set(spaces.compactMap(\.profile)).count
        let content = CGFloat(spaces.count) * spaceRow + CGFloat(spaces.map(\.folders.count).max() ?? 0) * folderRow
            + CGFloat(headers) * profileHeader
        let room = min(maxHeight - chrome, maxList)
        return min(content, max(2.5 * spaceRow, room))
    }

    // MARK: The card

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 1) {
                Text(mode.title).font(.headline).foregroundStyle(Prism.ink0)
                Text(mode.subtitle).font(.caption).foregroundStyle(Prism.ink2)
            }
            .padding(.horizontal, 16)
            .padding(.top, 14)
            .padding(.bottom, 6)
            .accessibilityElement(children: .combine)
            ScrollView(.vertical) {
                // each Space is a section whose row stays at the top while its folders scroll under it
                LazyVStack(alignment: .leading, spacing: 0, pinnedViews: [.sectionHeaders]) {
                    ForEach(Array(spaces.enumerated()), id: \.element.id) { index, space in
                        if let profile = space.profile, index == 0 || spaces[index - 1].profile != profile {
                            Text("\(profile) Profile".uppercased())
                                .font(.caption2.weight(.semibold))
                                .foregroundStyle(Prism.ink3)
                                .padding(.horizontal, 16)
                                .frame(maxWidth: .infinity, minHeight: Self.profileHeader, maxHeight: Self.profileHeader, alignment: .bottomLeading)
                        }
                        Section {
                            if expanded == space.id {
                                ForEach(space.folders) { folderRow($0, in: space) }
                            }
                        } header: {
                            spaceRow(space).background(Self.background)
                        }
                    }
                }
            }
            .scrollBounceBehavior(.basedOnSize)
            .frame(height: Self.listHeight(for: spaces, maxHeight: maxHeight))
            .accessibilityIdentifier("pinSpaces")
            Rectangle().fill(.white.opacity(0.1)).frame(height: 1)
            remindMe
        }
        .frame(width: Self.width)
        .dynamicTypeSize(...DynamicTypeSize.xxLarge)      // fixed rows: the card's text stops growing here
        .background(Self.background)
        .environment(\.colorScheme, .dark)
        .accessibilityElement(children: .contain)        // a container: its rows and chips keep their own names
        .accessibilityIdentifier("pinPopover")
    }

    private func spaceRow(_ space: SpaceTarget) -> some View {
        let theme = SpaceTheme.theme(space.themeID)
        let isOpen = expanded == space.id
        return HStack(spacing: 0) {
            Button { onPin(PinChoice(spaceID: space.id, folderID: nil, until: until)) } label: {
                HStack(spacing: 12) {
                    SpaceGlyph(symbol: space.symbol, size: 15)
                        .foregroundStyle(.white)
                        .frame(width: 32, height: 32)
                        .background(theme.gradient, in: RoundedRectangle(cornerRadius: 9, style: .continuous))
                    VStack(alignment: .leading, spacing: 1) {
                        Text(space.name).font(.body.weight(.semibold)).foregroundStyle(Prism.ink0).lineLimit(1)
                        Text(space.folders.isEmpty ? "Space" : "Space · \(space.folders.count) folder\(space.folders.count == 1 ? "" : "s")")
                            .font(.caption).foregroundStyle(Prism.ink2).lineLimit(1)
                    }
                    Spacer(minLength: 8)
                }
                .padding(.leading, 16)
                .frame(height: Self.spaceRow)
                .contentShape(Rectangle())
            }
            .buttonStyle(PinRowStyle())
            .accessibilityLabel("\(space.name) Space")
            .accessibilityHint(until == nil ? "Pins the page in this Space" : "Pins the page in this Space and snoozes it")
            .accessibilityIdentifier("pinSpace-\(space.name)")
            if !space.folders.isEmpty {
                Button {
                    withAnimation(.easeInOut(duration: 0.2)) { expanded = isOpen ? nil : space.id }     // one Space open at a time
                } label: {
                    Image(systemName: "chevron.right")
                        .font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(Prism.ink2)
                        .rotationEffect(.degrees(isOpen ? 90 : 0))
                        .frame(width: 48, height: Self.spaceRow)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(isOpen ? "Hide folders in \(space.name)" : "Show folders in \(space.name)")
                .accessibilityIdentifier("pinExpand-\(space.name)")
            } else {
                Spacer().frame(width: 16)
            }
        }
    }

    private func folderRow(_ folder: SpaceTarget.Folder, in space: SpaceTarget) -> some View {
        Button { onPin(PinChoice(spaceID: space.id, folderID: folder.id, until: until)) } label: {
            HStack(spacing: 10) {
                Image(systemName: "folder.fill")
                    .font(.system(size: 15))
                    .foregroundStyle(SpaceTheme.theme(space.themeID).colorA)
                    .frame(width: 22)
                Text(folder.name).font(.callout).foregroundStyle(Prism.ink0).lineLimit(1)
                Spacer(minLength: 8)
            }
            .padding(.leading, 16 + 32 + 12 + CGFloat(folder.depth - 1) * 20)     // under the Space's name, then a step per level
            .padding(.trailing, 16)
            .frame(height: Self.folderRow)
            .contentShape(Rectangle())
        }
        .buttonStyle(PinRowStyle())
        .accessibilityLabel("\(folder.name), folder in \(space.name)")
        .accessibilityHint(until == nil ? "Pins the page in this folder" : "Pins the page in this folder and snoozes it")
        .accessibilityIdentifier("pinFolder-\(folder.name)")
    }

    /// Remind me: Off (the default) or the desktop's four times, and one line on what that does.
    private var remindMe: some View {
        VStack(alignment: .leading, spacing: 8) {
            Label("Remind me", systemImage: "alarm")
                .font(.footnote.weight(.semibold))
                .foregroundStyle(Prism.ink2)
            let chips = HStack(spacing: 4) {
                if mode.showsOff { chip("Off", index: -1) }
                ForEach(presets) { chip($0.chip, index: $0.id) }
            }
            ViewThatFits(in: .horizontal) {
                chips
                ScrollView(.horizontal, showsIndicators: false) { chips }
            }
            Text(explanation)
                .font(.caption2)
                .foregroundStyle(Prism.ink2)
                .lineLimit(1)
                .minimumScaleFactor(0.8)
                .accessibilityIdentifier("remindMeExplanation")
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
    }

    private var explanation: String {
        guard let until else { return "Pick a time to snooze it, like Remind Me Later." }
        return "Back \(Snooze.wakeText(until, now: opened)), marked Due."
    }

    private func chip(_ text: String, index: Int) -> some View {
        let selected = preset == index
        return Button { preset = index } label: {
            Text(text)
                .font(.caption.weight(.semibold))
                .lineLimit(1)
                .fixedSize()
                .padding(.horizontal, 7)
                .frame(minWidth: 34, minHeight: 30)
                .background(selected ? Prism.accent : Color.white.opacity(0.1), in: Capsule())
                .foregroundStyle(selected ? Color.white : Prism.ink0)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(index < 0 ? "Remind me: Off" : "Remind me: \(text)")
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier("remind-\(text)")
    }
}

/// A row of Pin to lights up while it is pressed.
private struct PinRowStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.background(configuration.isPressed ? Color.white.opacity(0.08) : Color.clear)
    }
}
