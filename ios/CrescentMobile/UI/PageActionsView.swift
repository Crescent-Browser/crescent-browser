import SwiftUI
import UIKit

/// What the bar's chevron opens, laid out as on Arc for iPhone:
/// - the address row: back and forward at its left end, the page's host (tap it to type another address), copy link and reload at its right;
/// - five tiles: Find on Page, Reader Mode, Pin, Snapshot, Share;
/// - Display Options (page zoom, desktop site), Favorites and the page's extension actions;
/// - Close Tab and Settings.
struct PageActionsView: View {
    struct Page {
        var title: String
        var url: URL?
        var canGoBack = false
        var canGoForward = false
        var isLoading = false
        var isPinned = false
        var isFavorite = false
        var pinRefusal: String?
        var prefersDesktopSite = false
        var zoom: Double = 1
        /// Whether blocking is off for this page's site (`SiteBlocking`); nil when the row is not offered (no web address, a Snapshot, or all three switches off).
        var siteBlockingOff: Bool?
        /// Why the Snapshot tile cannot be used for this page, in one line (nil when it can).
        var snapshotRefusal: String?
        /// A private tab: nothing that would keep the page (Pin, Favorites, Snapshot) is offered.
        var isPrivate = false
        /// The page is a file the browser shows by itself (a PDF, a picture…): Download is offered.
        var file: FilePage?
        /// The tile whose popup is open, drawn with a ring around it.
        var highlighted: Tile?
    }

    enum Tile: Equatable { case pin, snapshot }

    enum Action: Equatable {
        case editAddress, back, forward, reloadOrStop, copyLink
        /// `choosePin`: the Pin tile was tapped on a page that is not pinned; the rect is the tile, in the window, for the Pin to popup.
        case find, reader, pin, choosePin(CGRect), share
        /// The Snapshot tile was tapped; the rect is the tile, in the window, for the Snapshot to popup.
        case snapshot(CGRect)
        /// The blocking switch, for the site it was shown for and the state it showed (`off`: blocking is off there now). A page that went elsewhere while the sheet was open is not
        /// the site the person tapped for.
        case favorite, desktopSite, siteBlocking(host: String?, off: Bool), zoom(Double)
        case closeTab, settings
        /// Saves the file the page is (see `Page.file`).
        case download
    }

    /// The zoom steps Safari offers.
    static let zoomSteps: [Double] = [0.5, 0.75, 0.85, 1, 1.15, 1.25, 1.5, 1.75, 2, 2.5, 3]

    let page: Page
    /// The page's extension actions (iOS 18.4+), as the extension manager builds them.
    let extensionsMenu: UIMenu?
    let perform: (Action) -> Void

    @State private var zoom: Double?
    @State private var pinTile: CGRect = .zero
    @State private var snapshotTile: CGRect = .zero
    /// Why the Snapshot tile was dimmed, shown under the tiles when it is tapped.
    @State private var snapshotNote: String?
    @State private var showsDisplayOptions = true

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                addressRow
                HStack(spacing: 8) {
                    tile("doc.text.magnifyingglass", "Find", label: "Find on Page", id: "pageFind", enabled: page.url != nil) { perform(.find) }
                    tile("doc.plaintext", "Reader", label: "Reader Mode", id: "pageReader", enabled: page.url != nil) { perform(.reader) }
                    // A Favorite belongs to its Profile, not to a Space, so it cannot be pinned (remove it from Favorites first).
                    tile(page.isPinned ? "pin.slash" : "pin", page.isPinned ? "Unpin" : "Pin", id: "pagePin",
                         enabled: !page.isFavorite && !page.isPrivate && page.url != nil && (page.isPinned || page.pinRefusal == nil),
                         ring: page.highlighted == .pin, note: page.isPinned ? nil : page.pinRefusal) { page.isPinned ? perform(.pin) : perform(.choosePin(pinTile)) }
                        .onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { pinTile = $0 }
                    // Snapshot: a saved copy of the page. Where it cannot be taken the tile is dimmed, and a tap says why.
                    tile("camera.viewfinder", "Snapshot", id: "pageSnapshot", enabled: page.url != nil && page.snapshotRefusal == nil,
                         ring: page.highlighted == .snapshot, note: page.url == nil ? nil : page.snapshotRefusal) {
                        if let reason = page.snapshotRefusal { say(reason) } else { perform(.snapshot(snapshotTile)) }
                    }
                    .onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { snapshotTile = $0 }
                    tile("square.and.arrow.up", "Share", id: "pageShare", enabled: page.url != nil) { perform(.share) }
                }
                if let snapshotNote {
                    Label(snapshotNote, systemImage: "camera.viewfinder")
                        .font(.footnote)
                        .foregroundStyle(Prism.ink1)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 14)
                        .padding(.vertical, 10)
                        .background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: Prism.Radius.md, style: .continuous))
                        .transition(.opacity)
                        .accessibilityIdentifier("snapshotReason")
                }
                if let file = page.file {
                    group {
                        row("arrow.down.circle", "Download \(file.kindName)", id: "pageDownload") { perform(.download) }
                            .accessibilityHint("Saves \(file.name) to Downloads")
                    }
                }
                group {
                    Button { withAnimation(.easeInOut(duration: 0.2)) { showsDisplayOptions.toggle() } } label: {
                        rowLabel("textformat.size", "Display Options") {
                            Image(systemName: "chevron.down")
                                .font(.system(size: 14, weight: .semibold))
                                .foregroundStyle(Prism.ink2)
                                .rotationEffect(.degrees(showsDisplayOptions ? 0 : -90))
                        }
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("pageDisplayOptions")
                    .accessibilityValue(showsDisplayOptions ? "Expanded" : "Collapsed")
                    if showsDisplayOptions {
                        divider
                        zoomRow
                        divider
                        row(page.prefersDesktopSite ? "iphone" : "laptopcomputer",
                            page.prefersDesktopSite ? "Request Mobile Site" : "Request Desktop Site", id: "pageDesktopSite",
                            enabled: page.url != nil) { perform(.desktopSite) }
                        if let off = page.siteBlockingOff {
                            divider
                            row(off ? "shield" : "shield.slash", off ? "Turn On Blocking on This Site" : "Turn Off Blocking on This Site", id: "pageSiteBlocking") { perform(.siteBlocking(host: page.url?.host, off: off)) }
                                .accessibilityValue("Blocking is \(off ? "off" : "on") for \(SiteBlocking.key(page.url?.host) ?? "this site")")
                                .accessibilityHint("Reloads the page")
                        }
                    }
                }
                group {
                    row(page.isFavorite ? "star.slash" : "star", page.isFavorite ? "Remove from Favorites" : "Add to Favorites",
                        id: "pageFavorite", enabled: !page.isPrivate && (page.isFavorite || (page.url != nil && page.pinRefusal == nil))) { perform(.favorite) }
                    if let extensionsMenu, !extensionsMenu.children.isEmpty {
                        divider
                        MenuRow(menu: extensionsMenu)
                            .frame(height: 52)
                            .accessibilityIdentifier("pageExtensions")
                    }
                }
                group {
                    row("xmark.square", "Close Tab", id: "pageCloseTab") { perform(.closeTab) }
                    divider
                    row("gearshape", "Settings", id: "pageSettings") { perform(.settings) }
                }
            }
            .padding(.horizontal, 18)
            .padding(.top, 22)
            .padding(.bottom, 14)
        }
        .scrollBounceBehavior(.basedOnSize)
        // (a window with the system's side column, the iPhone Duo's: the sheet covers the column too, so its content runs the whole width, not to the column's edge)
        .ignoresSafeArea(.container, edges: .horizontal)
        .background(Prism.void2.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .accessibilityIdentifier("pageActions")
    }

    /// One line under the tiles saying why the Snapshot tile cannot be used, gone after a few seconds.
    private func say(_ reason: String) {
        withAnimation(.easeInOut(duration: 0.2)) { snapshotNote = reason }
        UIAccessibility.post(notification: .announcement, argument: reason)
        Task { @MainActor in
            try? await Task.sleep(for: .seconds(6))
            if snapshotNote == reason { withAnimation(.easeInOut(duration: 0.2)) { snapshotNote = nil } }
        }
    }

    // MARK: The address row

    private var addressRow: some View {
        HStack(spacing: 0) {
            smallButton("chevron.left", "Back", id: "pageBack", enabled: page.canGoBack) { perform(.back) }
            smallButton("chevron.right", "Forward", id: "pageForward", enabled: page.canGoForward) { perform(.forward) }
            Button { perform(.editAddress) } label: {
                HStack(spacing: 5) {
                    if page.url?.scheme == "https" { Image(systemName: "lock.fill").font(.caption2).foregroundStyle(Prism.ink2) }
                    if page.siteBlockingOff == true { Image(systemName: "shield.slash").font(.caption2).foregroundStyle(Prism.ink2).accessibilityIdentifier("pageBlockingOffGlyph") }
                    Text(page.url.map { URLResolver.displayHost($0) } ?? "Search or enter address")
                        .font(.system(size: 17, weight: .medium))
                        .foregroundStyle(Prism.ink0)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }
                .frame(maxWidth: .infinity, minHeight: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Address, \(page.url.map { URLResolver.displayHost($0) } ?? "none")\(page.siteBlockingOff == true ? ", blocking off" : "")")
            .accessibilityHint("Type an address or a search")
            .accessibilityIdentifier("pageAddress")
            smallButton("link", "Copy Link", id: "pageCopyLink", enabled: page.url != nil) { perform(.copyLink) }
            smallButton(page.isLoading ? "xmark" : "arrow.clockwise", page.isLoading ? "Stop" : "Reload", id: "pageReload",
                        enabled: page.url != nil) { perform(.reloadOrStop) }
        }
        .padding(.horizontal, 6)
        .frame(height: 56)
        .background(.white.opacity(0.1), in: Capsule())
        .overlay(Capsule().strokeBorder(.white.opacity(0.08), lineWidth: 1))
    }

    private func smallButton(_ symbol: String, _ label: String, id: String, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: 17, weight: .semibold))
                .frame(width: 42, height: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(Prism.ink0)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.3)
        .accessibilityLabel(label)
        .accessibilityIdentifier(id)
    }

    // MARK: Tiles and rows

    /// A tile of the row. `title` is what it says; `label` is what VoiceOver says when that is longer (five tiles are narrow). A tile with a
    /// `note` is dimmed but can be tapped: the tap says why it cannot be used.
    private func tile(_ symbol: String, _ title: String, label: String? = nil, id: String, enabled: Bool, ring: Bool = false, note: String? = nil,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 8) {
                RoundedRectangle(cornerRadius: Prism.Radius.xl, style: .continuous)
                    .fill(.white.opacity(0.1))
                    .aspectRatio(1, contentMode: .fit)
                    .frame(maxHeight: 80)
                    .overlay(Image(systemName: symbol).font(.system(size: 24, weight: .regular)))
                    .overlay(RoundedRectangle(cornerRadius: Prism.Radius.xl, style: .continuous)
                        .strokeBorder(Prism.accent, lineWidth: 2).opacity(ring ? 1 : 0))
                Text(title)
                    .font(.caption)
                    .foregroundStyle(Prism.ink1)
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
            }
            .frame(maxWidth: .infinity)
            .contentShape(Rectangle())
        }
        .frame(maxWidth: .infinity)
        .buttonStyle(.plain)
        .foregroundStyle(Prism.ink0)
        .disabled(!enabled && note == nil)
        .opacity(enabled ? 1 : 0.35)
        .accessibilityLabel(label ?? title)
        .accessibilityValue(note.map { "Not available: \($0)" } ?? "")
        .accessibilityIdentifier(id)
    }

    private func group<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        VStack(spacing: 0, content: content)
            .background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: Prism.Radius.lg, style: .continuous))
    }

    private func rowLabel<Trailing: View>(_ symbol: String, _ title: String, @ViewBuilder trailing: () -> Trailing = { EmptyView() }) -> some View {
        HStack(spacing: 14) {
            Image(systemName: symbol).frame(width: 26).foregroundStyle(Prism.ink1)
            Text(title).foregroundStyle(Prism.ink0)
            Spacer(minLength: 8)
            trailing()
        }
        .padding(.horizontal, 16)
        .frame(minHeight: 52)
        .contentShape(Rectangle())
    }

    private func row(_ symbol: String, _ title: String, id: String, enabled: Bool = true, action: @escaping () -> Void) -> some View {
        Button(action: action) { rowLabel(symbol, title) }
            .buttonStyle(.plain)
            .disabled(!enabled)
            .opacity(enabled ? 1 : 0.35)
            .accessibilityIdentifier(id)
    }

    /// Page Zoom: − and + through Safari's steps; the sheet stays open and shows the zoom.
    private var zoomRow: some View {
        let current = zoom ?? page.zoom
        return rowLabel("textformat.size.larger", "Page Zoom") {
            HStack(spacing: 0) {
                Button { step(-1) } label: { Image(systemName: "minus").frame(width: 46, height: 36) }
                    .disabled(current <= Self.zoomSteps.first! + 0.001)
                    .accessibilityLabel("Zoom Out")
                    .accessibilityIdentifier("pageZoomOut")
                Text("\(Int((current * 100).rounded()))%")
                    .font(.footnote.monospacedDigit())
                    .foregroundStyle(Prism.ink1)
                    .frame(minWidth: 44)
                    .accessibilityIdentifier("pageZoomValue")
                Button { step(1) } label: { Image(systemName: "plus").frame(width: 46, height: 36) }
                    .disabled(current >= Self.zoomSteps.last! - 0.001)
                    .accessibilityLabel("Zoom In")
                    .accessibilityIdentifier("pageZoomIn")
            }
            .buttonStyle(.plain)
            .foregroundStyle(Prism.ink0)
            .background(.white.opacity(0.08), in: RoundedRectangle(cornerRadius: Prism.Radius.md, style: .continuous))
            .disabled(page.url == nil)
        }
    }

    private func step(_ direction: Int) {
        let current = zoom ?? page.zoom
        let next = Self.zoomStep(from: current, direction: direction)
        zoom = next
        perform(.zoom(next))
    }

    /// The next zoom step up or down from any zoom (one set elsewhere may sit between steps).
    static func zoomStep(from current: Double, direction: Int) -> Double {
        if direction > 0 { return zoomSteps.first { $0 > current + 0.001 } ?? zoomSteps.last! }
        return zoomSteps.last { $0 < current - 0.001 } ?? zoomSteps.first!
    }

    private var divider: some View { Rectangle().fill(.white.opacity(0.08)).frame(height: 1).padding(.leading, 56) }
}

/// A row that opens a UIKit menu (the extension manager builds its actions as `UIMenu` elements).
private struct MenuRow: UIViewRepresentable {
    let menu: UIMenu

    func makeUIView(context: Context) -> UIButton {
        var configuration = UIButton.Configuration.plain()
        configuration.image = UIImage(systemName: "puzzlepiece.extension")
        configuration.imagePadding = 14
        configuration.title = "Extensions"
        configuration.baseForegroundColor = UIColor(Prism.ink0)
        configuration.contentInsets = NSDirectionalEdgeInsets(top: 0, leading: 16, bottom: 0, trailing: 16)
        let button = UIButton(configuration: configuration)
        button.contentHorizontalAlignment = .leading
        button.tintColor = UIColor(Prism.ink1)
        button.showsMenuAsPrimaryAction = true
        button.menu = menu
        return button
    }

    func updateUIView(_ button: UIButton, context: Context) { button.menu = menu }
}
