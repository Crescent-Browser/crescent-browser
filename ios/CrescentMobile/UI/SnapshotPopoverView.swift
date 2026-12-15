import SwiftUI

/// Where a Snapshot goes and how it is made: Snapshot to.
struct SnapshotChoice: Equatable {
    var spaceID: UUID
    var mode: SnapshotCapture.Mode
}

/// Snapshot to: a card over the page sheet, built like Pin to (`PinPopoverView`, whose Space list it shares). The Spaces as a list, the current
/// one marked; tapping one saves the Snapshot there at once. Below the list, always in view, **Save as**: Full Page or Reader, with one line on
/// what the chosen one keeps. Reader is off, with a line saying why, when the page has no article. A tap outside cancels.
struct SnapshotPopoverView: View {
    let spaces: [PinPopoverView.SpaceTarget]
    /// The room above the page sheet's tiles; the list shows less on a smaller phone so the card never runs off the screen.
    var maxHeight: CGFloat = 420
    /// Whether the page has an article for Reader (the extractor's check).
    let readerAvailable: Bool
    /// Called when the person picks Full Page or Reader, so the choice is there next time.
    var onMode: (SnapshotCapture.Mode) -> Void = { _ in }
    let onChoose: (SnapshotChoice) -> Void

    @State private var mode: SnapshotCapture.Mode

    init(spaces: [PinPopoverView.SpaceTarget], maxHeight: CGFloat = 420, readerAvailable: Bool, remembered: SnapshotCapture.Mode,
         onMode: @escaping (SnapshotCapture.Mode) -> Void = { _ in }, onChoose: @escaping (SnapshotChoice) -> Void) {
        self.spaces = spaces
        self.maxHeight = maxHeight
        self.readerAvailable = readerAvailable
        self.onMode = onMode
        self.onChoose = onChoose
        _mode = State(initialValue: remembered)
    }

    static let width = PinPopoverView.width
    static let row: CGFloat = 46
    static let profileHeader: CGFloat = 30
    /// The card without its list: the title and the Save as section.
    static let chrome: CGFloat = 188
    static let background = PinPopoverView.background

    /// What is saved: Reader needs an article on the page, and falls back to the whole page without one (the person's choice is kept).
    static func effectiveMode(_ mode: SnapshotCapture.Mode, readerAvailable: Bool) -> SnapshotCapture.Mode {
        mode == .reader && !readerAvailable ? .page : mode
    }

    var effectiveMode: SnapshotCapture.Mode { Self.effectiveMode(mode, readerAvailable: readerAvailable) }

    /// The list's height: all of it when that fits, else as much as the room allows (at least two and a half rows, at most eight and a half).
    static func listHeight(for spaces: [PinPopoverView.SpaceTarget], maxHeight: CGFloat) -> CGFloat {
        let headers = Set(spaces.compactMap(\.profile)).count
        let content = CGFloat(spaces.count) * row + CGFloat(headers) * profileHeader
        return min(content, max(2.5 * row, min(maxHeight - chrome, 8.5 * row)))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("Snapshot to")
                .font(.footnote.weight(.semibold))
                .foregroundStyle(Prism.ink2)
                .padding(.horizontal, 16)
                .padding(.top, 14)
                .padding(.bottom, 4)
                .accessibilityAddTraits(.isHeader)
            ScrollView(.vertical) {
                LazyVStack(alignment: .leading, spacing: 0) {
                    ForEach(Array(spaces.enumerated()), id: \.element.id) { index, space in
                        if let profile = space.profile, index == 0 || spaces[index - 1].profile != profile {
                            Text("\(profile) Profile".uppercased())
                                .font(.caption2.weight(.semibold))
                                .foregroundStyle(Prism.ink3)
                                .padding(.horizontal, 16)
                                .frame(maxWidth: .infinity, minHeight: Self.profileHeader, maxHeight: Self.profileHeader, alignment: .bottomLeading)
                        }
                        spaceRow(space)
                    }
                }
            }
            .scrollBounceBehavior(.basedOnSize)
            .frame(height: Self.listHeight(for: spaces, maxHeight: maxHeight))
            .accessibilityIdentifier("snapshotSpaces")
            Rectangle().fill(.white.opacity(0.1)).frame(height: 1)
            saveAs
        }
        .frame(width: Self.width)
        .dynamicTypeSize(...DynamicTypeSize.xxLarge)          // fixed rows: the card's text stops growing here
        .background(Self.background)
        .environment(\.colorScheme, .dark)
        .accessibilityElement(children: .contain)            // a container: its rows keep their own names
        .accessibilityIdentifier("snapshotPopover")
    }

    private func spaceRow(_ space: PinPopoverView.SpaceTarget) -> some View {
        Button { onChoose(SnapshotChoice(spaceID: space.id, mode: effectiveMode)) } label: {
            HStack(spacing: 12) {
                SpaceGlyph(symbol: space.symbol, size: 18)
                    .foregroundStyle(SpaceTheme.theme(space.themeID).colorA)
                    .frame(width: 28)
                Text(space.name).font(.body).foregroundStyle(Prism.ink0).lineLimit(1)
                Spacer(minLength: 8)
                if space.isCurrent {
                    Text("Current").font(.subheadline).foregroundStyle(Prism.accent)
                }
            }
            .padding(.horizontal, 16)
            .frame(height: Self.row)
            .contentShape(Rectangle())
        }
        .buttonStyle(SnapshotRowStyle())
        .accessibilityLabel(space.isCurrent ? "\(space.name), current Space" : space.name)
        .accessibilityHint(effectiveMode == .reader ? "Saves the article in this Space" : "Saves a snapshot of the page in this Space")
        .accessibilityIdentifier("snapshotSpace-\(space.name)")
    }

    // MARK: Save as

    private var saveAs: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Save as").font(.footnote.weight(.semibold)).foregroundStyle(Prism.ink2)
            HStack(spacing: 0) {
                segment("Full Page", .page, enabled: true)
                segment("Reader", .reader, enabled: readerAvailable)
            }
            .padding(3)
            .background(Color.black.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("snapshotSaveAs")
            VStack(alignment: .leading, spacing: 2) {
                Text(effectiveMode == .reader ? "Just the article’s text and pictures." : "Everything on the page; video and widgets become pictures.")
                    .accessibilityIdentifier("snapshotExplanation")
                if !readerAvailable {
                    Text("No article found on this page.").accessibilityIdentifier("snapshotReaderUnavailable")
                }
            }
            .font(.caption2)
            .foregroundStyle(Prism.ink2)
            .fixedSize(horizontal: false, vertical: true)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
    }

    private func segment(_ title: String, _ value: SnapshotCapture.Mode, enabled: Bool) -> some View {
        let selected = effectiveMode == value
        return Button {
            guard enabled else { return }
            mode = value
            onMode(value)
        } label: {
            Text(title)
                .font(.subheadline.weight(selected ? .semibold : .regular))
                .foregroundStyle(selected ? Color.white : Prism.ink2)
                .frame(maxWidth: .infinity, minHeight: 34)
                .background(selected ? Prism.accent.opacity(0.3) : Color.clear, in: RoundedRectangle(cornerRadius: 9, style: .continuous))
                .opacity(enabled ? 1 : 0.4)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityValue(enabled ? "" : "Not available: no article found on this page")
        .accessibilityIdentifier("snapshotMode-\(value.rawValue)")
    }
}

/// A row of Snapshot to lights up while it is pressed.
private struct SnapshotRowStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.background(configuration.isPressed ? Color.white.opacity(0.08) : Color.clear)
    }
}
