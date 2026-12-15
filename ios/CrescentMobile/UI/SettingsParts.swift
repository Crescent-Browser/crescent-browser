import QuickLook
import SwiftUI
import UIKit

// MARK: - The look of Arc's mobile Settings

/// Measured from the owner's screenshots of Arc's Settings (2026-11-25): a grey sheet, lighter rounded groups, 52-point rows with a
/// 28-point coloured tile, hairlines from the title to near the edge, grey values and chevrons.
enum SettingsStyle {
    static let background = Color(hex: 0x373738)
    static let group = Color(hex: 0x545455)
    static let sheet = Color(hex: 0x3D3C3D)
    static let separator = Color.white.opacity(0.18)
    static let secondary = Color(hex: 0xA9A9AE)
    static let groupRadius: CGFloat = 26
    static let rowHeight: CGFloat = 52
    static let tile: CGFloat = 28
    static let groupSpacing: CGFloat = 32
    /// Where a row's title starts inside its group, and so where its hairline starts.
    static let titleInset: CGFloat = 14 + tile + 13
}

/// A rounded group of rows.
struct SettingsGroup<Content: View>: View {
    @ViewBuilder let content: Content
    var body: some View {
        VStack(spacing: 0) { content }
            .background(SettingsStyle.group, in: RoundedRectangle(cornerRadius: SettingsStyle.groupRadius, style: .continuous))
            .clipShape(RoundedRectangle(cornerRadius: SettingsStyle.groupRadius, style: .continuous))
    }
}

struct SettingsDivider: View {
    @Environment(\.displayScale) private var scale
    var body: some View {
        Rectangle().fill(SettingsStyle.separator).frame(height: 1 / scale)
            .padding(.leading, SettingsStyle.titleInset).padding(.trailing, 18)
    }
}

struct SettingsChevron: View {
    var body: some View {
        Image(systemName: "chevron.right").font(.system(size: 15, weight: .semibold)).foregroundStyle(SettingsStyle.secondary)
    }
}

/// A coloured tile with a white symbol. No colour means the Spaces' gradient (Sync with Desktop).
struct SettingsTile: View {
    let symbol: String
    let colour: Color?
    var body: some View {
        Image(systemName: symbol)
            .font(.system(size: 14, weight: .semibold))
            .foregroundStyle(.white)
            .frame(width: SettingsStyle.tile, height: SettingsStyle.tile)
            .background(colour.map { AnyShapeStyle($0) } ?? AnyShapeStyle(SpaceTheme.theme("ultraviolet").gradient),
                        in: RoundedRectangle(cornerRadius: 7, style: .continuous))
    }
}

/// A row's tile, title and, on the right, a grey value and a chevron when it opens a page.
struct SettingsRowLabel: View {
    let title: String
    let symbol: String
    let colour: Color?
    var value: String?
    var chevron = false

    init(_ title: String, _ symbol: String, _ colour: Color?, value: String? = nil, chevron: Bool = false) {
        self.title = title
        self.symbol = symbol
        self.colour = colour
        self.value = value
        self.chevron = chevron
    }

    var body: some View {
        HStack(spacing: 13) {
            SettingsTile(symbol: symbol, colour: colour)
            Text(title).font(.body).foregroundStyle(.white).lineLimit(1).minimumScaleFactor(0.8)
            Spacer(minLength: 8)
            if let value { Text(value).font(.body).foregroundStyle(SettingsStyle.secondary).lineLimit(1) }
            if chevron { SettingsChevron() }
        }
        .padding(.leading, 14)
        .padding(.trailing, 16)
        .frame(minHeight: SettingsStyle.rowHeight)
        .contentShape(Rectangle())
    }
}

/// A row that opens a page of its own.
struct SettingsNavigationRow<Destination: View>: View {
    let title: String
    let symbol: String
    let colour: Color?
    var value: String?
    let id: String
    @ViewBuilder let destination: () -> Destination

    init(_ title: String, _ symbol: String, _ colour: Color?, value: String? = nil, id: String, @ViewBuilder destination: @escaping () -> Destination) {
        self.title = title
        self.symbol = symbol
        self.colour = colour
        self.value = value
        self.id = id
        self.destination = destination
    }

    var body: some View {
        NavigationLink { destination() } label: { SettingsRowLabel(title, symbol, colour, value: value, chevron: true) }
            .buttonStyle(.plain)
            .accessibilityIdentifier(id)
    }
}

/// A row that does something at once, or opens a sheet (no chevron, as on Arc).
struct SettingsButtonRow: View {
    let title: String
    let symbol: String
    let colour: Color?
    let id: String
    let action: () -> Void

    init(_ title: String, _ symbol: String, _ colour: Color?, id: String, action: @escaping () -> Void) {
        self.title = title
        self.symbol = symbol
        self.colour = colour
        self.id = id
        self.action = action
    }

    var body: some View {
        Button(action: action) { SettingsRowLabel(title, symbol, colour) }
            .buttonStyle(SettingsRowButtonStyle())
            .accessibilityIdentifier(id)
    }
}

/// A row that shows its current choice and offers the others in a menu (Archive Inactive Tabs, Open App Links in…).
struct SettingsMenuRow<Choices: View>: View {
    let title: String
    let symbol: String
    let colour: Color?
    let value: String
    let id: String
    @ViewBuilder let choices: () -> Choices

    init(_ title: String, _ symbol: String, _ colour: Color?, value: String, id: String, @ViewBuilder choices: @escaping () -> Choices) {
        self.title = title
        self.symbol = symbol
        self.colour = colour
        self.value = value
        self.id = id
        self.choices = choices
    }

    var body: some View {
        Menu { choices() } label: { SettingsRowLabel(title, symbol, colour, value: value) }
            .buttonStyle(.plain)
            .accessibilityIdentifier(id)
    }
}

struct SettingsToggleRow: View {
    let title: String
    let symbol: String
    let colour: Color?
    @Binding var isOn: Bool
    let id: String

    init(_ title: String, _ symbol: String, _ colour: Color?, isOn: Binding<Bool>, id: String) {
        self.title = title
        self.symbol = symbol
        self.colour = colour
        self._isOn = isOn
        self.id = id
    }

    var body: some View {
        Toggle(isOn: $isOn) {
            HStack(spacing: 13) {
                SettingsTile(symbol: symbol, colour: colour)
                Text(title).font(.body).foregroundStyle(.white)
            }
        }
        .tint(Color(hex: 0x34C759))
        .padding(.leading, 14)
        .padding(.trailing, 16)
        .frame(minHeight: SettingsStyle.rowHeight)
        .accessibilityIdentifier(id)
    }
}

/// A row darkens a little while it is pressed, as a list row does.
struct SettingsRowButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.background(configuration.isPressed ? Color.white.opacity(0.08) : Color.clear)
    }
}

/// Downloads and Archive, the two wide buttons at the top.
struct SettingsCapsule: View {
    let title: String
    let symbol: String
    init(_ title: String, _ symbol: String) {
        self.title = title
        self.symbol = symbol
    }
    var body: some View {
        Label(title, systemImage: symbol)
            .font(.body.weight(.medium))
            .foregroundStyle(.white)
            .frame(maxWidth: .infinity, minHeight: 42)
            .background(SettingsStyle.group, in: Capsule())
            .contentShape(Capsule())
    }
}

/// The banner between the groups: share Crescent Browser with a friend (the share sheet, with a friendly note and the website). It wears
/// Prism's button (design/tokens.json, `button.prism`): the accent violet broken into facets, white type, a violet glow and the spectral
/// hairline; the Prism moon floats on the left and the share symbol sits at the far right.
struct ShareCrescentBanner: View {
    let url: URL

    /// What a friend receives, before the link: written as a person would, not as an advert.
    static let message = "Hey! I've been using Crescent Browser and thought you might like it too. It keeps my tabs tidy in Spaces (one for "
        + "work, one for home, one for whatever I'm planning), lets me pin a page and have it come back when I need it, and stays in step "
        + "with my computer while my logins and cookies stay on my phone. It's free and open source if you'd like to give it a go:"

    var body: some View {
        ShareLink(item: url, subject: Text("Crescent Browser"), message: Text(Self.message)) {
            HStack(spacing: 10) {
                PrismMark(motion: .float, fill: 0.46, glow: false)
                    .frame(width: 34, height: 34)
                Text("Share Crescent Browser with a friend").font(.body.weight(.bold)).lineLimit(1).minimumScaleFactor(0.8)
                Spacer(minLength: 8)
                Image(systemName: "square.and.arrow.up").font(.system(size: 20, weight: .semibold))
            }
            .foregroundStyle(.white)
            .padding(.leading, 12)
            .padding(.trailing, 18)
            .frame(maxWidth: .infinity, minHeight: 54)
            .background(PrismFacetField().clipShape(Capsule()))
            .overlay(Capsule().strokeBorder(PrismFacetField.hairline, lineWidth: 1.5))
            .shadow(color: Prism.accent.opacity(0.42), radius: 14, y: 8)
        }
        .accessibilityLabel("Share Crescent Browser with a friend")
        .accessibilityIdentifier("shareCrescent")
    }
}

/// Prism's facet field: the accent violet in jittered triangles, each a little lighter or darker (tokens: cell 46, jitter 0.35), with
/// the light from the upper left as on the desktop's facet-split buttons.
struct PrismFacetField: View {
    var base: Color = Prism.accent
    var cell: CGFloat = 46
    var jitter: CGFloat = 0.35

    /// The spectral hairline (tokens: modes.spectrum.hairline).
    static let hairline = LinearGradient(stops: [.init(color: Color(hex: 0xFFE2B8), location: 0), .init(color: Color(hex: 0xFF9AB0), location: 0.3),
                                                 .init(color: Color(hex: 0xC08CFF), location: 0.6), .init(color: Color(hex: 0x46D9FF), location: 1)],
                                         startPoint: .leading, endPoint: .trailing)

    var body: some View {
        Canvas { context, size in
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(base))
            let columns = Int(size.width / cell) + 2, rows = Int(size.height / cell) + 2
            func noise(_ i: Int, _ j: Int, _ k: Int) -> CGFloat {
                var h = UInt64(bitPattern: Int64(i &* 73_856_093 ^ j &* 19_349_663 ^ k &* 83_492_791))
                h = (h ^ (h >> 33)) &* 0xff51afd7ed558ccd
                h ^= h >> 33
                return CGFloat(h % 10_000) / 10_000
            }
            func point(_ i: Int, _ j: Int) -> CGPoint {
                CGPoint(x: (CGFloat(i) + (noise(i, j, 1) - 0.5) * jitter * 2) * cell - cell / 2,
                        y: (CGFloat(j) + (noise(i, j, 2) - 0.5) * jitter * 2) * cell - cell / 2)
            }
            for i in 0..<columns {
                for j in 0..<rows {
                    let a = point(i, j), b = point(i + 1, j), c = point(i + 1, j + 1), d = point(i, j + 1)
                    for (k, triangle) in [[a, b, c], [a, c, d]].enumerated() {
                        var path = Path()
                        path.addLines(triangle)
                        path.closeSubpath()
                        // lighter toward the upper left, as if lit from there, and each facet a little different
                        let centre = CGPoint(x: (triangle[0].x + triangle[1].x + triangle[2].x) / 3, y: (triangle[0].y + triangle[1].y + triangle[2].y) / 3)
                        let light = 1 - min(1, (centre.x / max(size.width, 1)) * 0.7 + (centre.y / max(size.height, 1)) * 0.3)
                        let shade = (noise(i, j, 3 + k) - 0.5) * 0.5 + (light - 0.5) * 0.6
                        context.fill(path, with: .color(shade > 0 ? .white.opacity(shade * 0.42) : .black.opacity(-shade * 0.3)))
                    }
                }
            }
        }
        .accessibilityHidden(true)
    }
}

/// The system share sheet. `onFinish` runs when it closes, whether something was shared or not.
struct ActivityView: UIViewControllerRepresentable {
    let items: [Any]
    var onFinish: () -> Void = {}
    func makeUIViewController(context: Context) -> UIActivityViewController {
        let controller = UIActivityViewController(activityItems: items, applicationActivities: nil)
        controller.completionWithItemsHandler = { _, _, _, _ in onFinish() }
        return controller
    }
    func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}

// MARK: - App icon

/// Change App Icon: a sheet with the icons standing on a shelf, scrolled sideways; the one in use has a dot below it, and its name and
/// what it stands for are written under the shelf. Choosing one asks iOS to change it (iOS then says so in an alert of its own).
/// The icons are shared with the desktop browser and the future Android app: branding/app-icons holds the one list and the artwork.
struct AppIconSheet: View {
    struct Icon: Identifiable {
        /// The alternate icon's name (nil: the main icon).
        let name: String?
        let label: String
        /// What the icon stands for, in a line.
        let meaning: String
        let preview: String
        var id: String { label }
    }

    // `icons` (the shelf, in order) is generated into AppIconCatalog.swift from branding/app-icons/icons.json.

    let environment: AppEnvironment
    @Environment(\.dismiss) private var dismiss
    @State private var problem: String?

    static let iconSize: CGFloat = 64
    static let spacing: CGFloat = 22

    var body: some View {
        let current = environment.settings.appIconName
        let chosen = Self.icons.first { $0.name == current } ?? Self.icons[0]
        VStack(spacing: 0) {
            ZStack {
                Text("App Icon").font(.headline).foregroundStyle(.white)
                HStack {
                    Spacer()
                    Button { dismiss() } label: {
                        Image(systemName: "xmark").font(.system(size: 15, weight: .bold)).foregroundStyle(.white.opacity(0.8))
                            .frame(width: 44, height: 44).background(.white.opacity(0.12), in: Circle())
                    }
                    .accessibilityLabel("Close")
                    .accessibilityIdentifier("appIconClose")
                }
            }
            .padding(.horizontal, 20)
            .padding(.top, 22)
            Spacer(minLength: 10)
            GeometryReader { geometry in
                ScrollViewReader { reader in
                    ScrollView(.horizontal, showsIndicators: false) {
                        VStack(spacing: 0) {
                            HStack(alignment: .bottom, spacing: Self.spacing) {
                                ForEach(Self.icons) { icon in iconButton(icon, current: current).id(icon.id) }
                            }
                            .padding(.horizontal, 32)
                            .zIndex(1)
                            Shelf()
                                .frame(height: 46)
                                .padding(.top, -16)
                                .overlay(alignment: .top) {
                                    HStack(spacing: Self.spacing) {
                                        ForEach(Self.icons) { icon in
                                            Circle().fill(icon.name == current ? Prism.accent : .clear)
                                                .frame(width: 7, height: 7).frame(width: Self.iconSize)
                                        }
                                    }
                                    .padding(.horizontal, 32)
                                    .padding(.top, 6)
                                }
                        }
                        .frame(minWidth: geometry.size.width)
                    }
                    .scrollBounceBehavior(.basedOnSize, axes: .horizontal)
                    .onAppear { reader.scrollTo(chosen.id, anchor: .center) }
                }
            }
            .frame(height: Self.iconSize + 46)
            VStack(spacing: 4) {
                Text(chosen.label).font(.subheadline.weight(.semibold)).foregroundStyle(.white)
                Text(chosen.meaning).font(.footnote).foregroundStyle(SettingsStyle.secondary).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 32)
            .padding(.top, 18)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("appIconMeaning")
            if let problem { Text(problem).font(.footnote).foregroundStyle(.orange).padding(.top, 8) }
            Spacer(minLength: 20)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("appIconSheet")
    }

    private func iconButton(_ icon: Icon, current: String?) -> some View {
        Button {
            guard icon.name != current else { return }
            UIApplication.shared.setAlternateIconName(icon.name) { error in
                if let error { problem = error.localizedDescription } else { environment.settings.appIconName = icon.name; problem = nil }
            }
        } label: {
            Image(icon.preview)
                .resizable()
                .frame(width: Self.iconSize, height: Self.iconSize)
                .clipShape(RoundedRectangle(cornerRadius: Self.iconSize * 0.225, style: .continuous))
                .shadow(color: .black.opacity(0.35), radius: 6, y: 5)
        }
        .buttonStyle(.plain)
        .disabled(!UIApplication.shared.supportsAlternateIcons)
        .accessibilityLabel(icon.label)
        .accessibilityHint(icon.meaning)
        .accessibilityAddTraits(icon.name == current ? .isSelected : [])
        .accessibilityIdentifier(icon.label)
    }

    /// A white shelf seen from a little above: a lighter top face that narrows away from the viewer, and a front edge.
    private struct Shelf: View {
        var body: some View {
            GeometryReader { geometry in
                let w = geometry.size.width, h = geometry.size.height
                let top = h * 0.62
                ZStack(alignment: .top) {
                    Path { path in
                        path.move(to: CGPoint(x: 26, y: 0))
                        path.addLine(to: CGPoint(x: w - 26, y: 0))
                        path.addLine(to: CGPoint(x: w - 8, y: top))
                        path.addLine(to: CGPoint(x: 8, y: top))
                        path.closeSubpath()
                    }
                    .fill(LinearGradient(colors: [Color(hex: 0xE6E6E8), Color(hex: 0xF7F7F8)], startPoint: .top, endPoint: .bottom))
                    Rectangle()
                        .fill(Color(hex: 0xF2F2F2))
                        .frame(width: w - 16, height: h - top)
                        .offset(y: top)
                        .shadow(color: .black.opacity(0.25), radius: 3, y: 3)
                }
            }
            .accessibilityHidden(true)
        }
    }
}

// MARK: - Downloads

/// Settings › Downloads: what was downloaded, newest first. Tap a file to preview it; swipe to delete; share it or show it in the Files app.
struct DownloadsView: View {
    let environment: AppEnvironment
    @State private var preview: URL?
    @State private var confirmingClear = false

    var body: some View {
        let downloads = environment.downloads
        List {
            if downloads.items.isEmpty {
                Text("Files you download appear here, and in the Files app under On My iPhone › Crescent.")
                    .font(.callout).foregroundStyle(SettingsStyle.secondary)
                    .listRowBackground(SettingsStyle.group)
                    .accessibilityIdentifier("downloadsEmpty")
            }
            ForEach(downloads.items) { item in
                row(item, downloads: downloads)
                    .listRowBackground(SettingsStyle.group)
                    .swipeActions {
                        Button(role: .destructive) { downloads.remove(item.id) } label: { Label("Delete", systemImage: "trash") }
                    }
                    .contextMenu {
                        if item.state == .finished {
                            ShareLink(item: downloads.fileURL(item)) { Label("Share", systemImage: "square.and.arrow.up") }
                            Button { showInFiles(downloads.fileURL(item).deletingLastPathComponent()) } label: { Label("Show in Files", systemImage: "folder") }
                        }
                        Button(role: .destructive) { downloads.remove(item.id) } label: { Label("Delete", systemImage: "trash") }
                    }
            }
        }
        .scrollContentBackground(.hidden)
        .background(SettingsStyle.background.ignoresSafeArea())
        .navigationTitle("Downloads")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Menu {
                    Button { showInFiles(downloads.directory) } label: { Label("Show in Files", systemImage: "folder") }
                    if !downloads.items.isEmpty {
                        Button(role: .destructive) { confirmingClear = true } label: { Label("Delete All", systemImage: "trash") }
                    }
                } label: { Image(systemName: "ellipsis.circle") }
                .accessibilityIdentifier("downloadsMenu")
            }
        }
        .confirmationDialog("Delete all downloaded files?", isPresented: $confirmingClear, titleVisibility: .visible) {
            Button("Delete All", role: .destructive) { downloads.removeAll() }
        }
        .quickLookPreview($preview)
        .accessibilityIdentifier("downloadsList")
    }

    private func row(_ item: DownloadCenter.Item, downloads: DownloadCenter) -> some View {
        HStack(spacing: 8) {
            Button {
                if item.state == .finished { preview = downloads.fileURL(item) }
            } label: {
                label(item, downloads: downloads)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("download-\(item.filename)")
            if item.state == .running {
                // beside the row, not inside it, so it takes its own tap (and VoiceOver reaches it)
                Button { downloads.cancel(item.id) } label: {
                    Image(systemName: "xmark.circle.fill").font(.title3).foregroundStyle(SettingsStyle.secondary)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Stop Download")
                .accessibilityIdentifier("stopDownload")
            }
        }
    }

    private func label(_ item: DownloadCenter.Item, downloads: DownloadCenter) -> some View {
            HStack(spacing: 12) {
                Image(systemName: symbol(for: item.filename))
                    .font(.system(size: 20)).foregroundStyle(.white).frame(width: 30)
                VStack(alignment: .leading, spacing: 3) {
                    Text(item.filename).foregroundStyle(.white).lineLimit(1).truncationMode(.middle)
                    switch item.state {
                    case .running:
                        ProgressView(value: downloads.progress[item.id] ?? 0).tint(Prism.accent)
                    case .finished:
                        Text(detail(item)).font(.caption).foregroundStyle(SettingsStyle.secondary).lineLimit(1)
                    case .failed:
                        Text(item.problem ?? "Did not finish").font(.caption).foregroundStyle(.orange).lineLimit(1)
                    }
                }
                Spacer(minLength: 0)
            }
            .contentShape(Rectangle())
    }

    private func detail(_ item: DownloadCenter.Item) -> String {
        let size = ByteCountFormatter.string(fromByteCount: item.bytes, countStyle: .file)
        let host = item.source.map { URLResolver.displayHost($0) } ?? ""
        return [size, host, item.date.formatted(.relative(presentation: .named))].filter { !$0.isEmpty }.joined(separator: " · ")
    }

    private func symbol(for name: String) -> String {
        switch (name as NSString).pathExtension.lowercased() {
        case "pdf": "doc.richtext"
        case "png", "jpg", "jpeg", "gif", "heic", "webp", "svg": "photo"
        case "mp4", "mov", "m4v", "webm": "film"
        case "mp3", "m4a", "wav", "aac", "flac": "waveform"
        case "zip", "gz", "tar", "rar", "7z": "doc.zipper"
        default: "doc"
        }
    }

    /// The Files app at that folder.
    private func showInFiles(_ folder: URL) {
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        guard let url = FilesApp.url(showing: folder) else { return }
        UIApplication.shared.open(url) { opened in if !opened { UIApplication.shared.open(FilesApp.home) } }
    }
}

// MARK: - Archive

/// Settings › Archive: the closed tabs of every Space, newest first. Tapping one opens it again in its Space and closes Settings.
struct SettingsArchiveView: View {
    let environment: AppEnvironment
    let onOpen: (UUID) -> Void

    var body: some View {
        let store = environment.store
        let items = store.archive.sorted { $0.archivedAt > $1.archivedAt }
        List {
            if items.isEmpty {
                Text("Tabs you close, and tabs archived after a while, appear here.")
                    .font(.callout).foregroundStyle(SettingsStyle.secondary)
                    .listRowBackground(SettingsStyle.group)
                    .accessibilityIdentifier("archiveEmpty")
            }
            ForEach(items) { item in
                Button {
                    if let restored = store.restore(item.id) { onOpen(restored.id) }
                } label: {
                    HStack(spacing: 12) {
                        SiteTile(url: item.url, title: item.title, size: 26)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(item.title).foregroundStyle(.white).lineLimit(1)
                            Text([store.space(item.spaceID)?.name, item.archivedAt.formatted(.relative(presentation: .named))]
                                .compactMap { $0 }.joined(separator: " · "))
                                .font(.caption).foregroundStyle(SettingsStyle.secondary).lineLimit(1)
                        }
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .listRowBackground(SettingsStyle.group)
                .accessibilityIdentifier("archived-\(item.title)")
            }
        }
        .scrollContentBackground(.hidden)
        .background(SettingsStyle.background.ignoresSafeArea())
        .navigationTitle("Archive")
        .navigationBarTitleDisplayMode(.inline)
    }
}

// MARK: - Licences

/// Open Source Licenses: Crescent's own licence, and libwebp's, which writes the pictures in Snapshots. WebKit, which shows the pages, is part of iOS.
struct LicensesView: View {
    static let mit = """
    MIT License

    Copyright (c) 2026 Crescent Authors

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \
    "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, \
    distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to \
    the following conditions:

    The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF \
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY \
    CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE \
    SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
    """

    /// libwebp (Google), vendored at the revision Chromium ships: the WebP encoder of the snapshot core. Its notice, as its COPYING file has it.
    static let libwebp = """
    Copyright (c) 2010, Google Inc. All rights reserved.

    Redistribution and use in source and binary forms, with or without
    modification, are permitted provided that the following conditions are
    met:

      * Redistributions of source code must retain the above copyright
        notice, this list of conditions and the following disclaimer.

      * Redistributions in binary form must reproduce the above copyright
        notice, this list of conditions and the following disclaimer in
        the documentation and/or other materials provided with the
        distribution.

      * Neither the name of Google nor the names of its contributors may
        be used to endorse or promote products derived from this software
        without specific prior written permission.

    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
    "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
    LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
    A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
    HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
    SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
    LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
    DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
    THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
    (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
    OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
    """

    /// What the blocking lists are, where they come from and under what licence (ContentBlocking/NOTICE.txt, the file shipped beside them).
    static var filterListNotice: String {
        if let url = Bundle.main.url(forResource: "NOTICE", withExtension: "txt"), let text = try? String(contentsOf: url, encoding: .utf8) { return text }
        return "Crescent's blocking lists are adapted from EasyList, EasyPrivacy and the EasyList Cookie List by The EasyList authors (https://easylist.to/), used under the Creative Commons Attribution-ShareAlike 4.0 International licence (https://creativecommons.org/licenses/by-sa/4.0/)."
    }

    var body: some View {
        List {
            Section {
                NavigationLink {
                    ScrollView {
                        Text(Self.mit).font(.footnote.monospaced()).foregroundStyle(.white).padding(20)
                            .frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled)
                    }
                    .background(SettingsStyle.background.ignoresSafeArea())
                    .navigationTitle("Crescent Browser")
                    .navigationBarTitleDisplayMode(.inline)
                } label: {
                    LabeledContent("Crescent Browser", value: "MIT License").foregroundStyle(.white)
                }
                .listRowBackground(SettingsStyle.group)
                .accessibilityIdentifier("license-crescent")
                NavigationLink {
                    ScrollView {
                        Text(Self.libwebp).font(.footnote.monospaced()).foregroundStyle(.white).padding(20)
                            .frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled)
                    }
                    .background(SettingsStyle.background.ignoresSafeArea())
                    .navigationTitle("libwebp")
                    .navigationBarTitleDisplayMode(.inline)
                } label: {
                    LabeledContent("libwebp", value: "BSD License").foregroundStyle(.white)
                }
                .listRowBackground(SettingsStyle.group)
                .accessibilityIdentifier("license-libwebp")
                NavigationLink {
                    ScrollView {
                        Text(Self.filterListNotice).font(.footnote.monospaced()).foregroundStyle(.white).padding(20)
                            .frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled)
                    }
                    .background(SettingsStyle.background.ignoresSafeArea())
                    .navigationTitle("Blocking Lists")
                    .navigationBarTitleDisplayMode(.inline)
                } label: {
                    LabeledContent("EasyList, EasyPrivacy, EasyList Cookie List", value: "CC BY-SA 4.0").foregroundStyle(.white)
                }
                .listRowBackground(SettingsStyle.group)
                .accessibilityIdentifier("license-filter-lists")
            } footer: {
                Text("Crescent Browser for iOS is open source. It includes libwebp (Google), which writes the pictures in snapshots, and the blocking lists of The EasyList authors. Web pages are shown by WebKit, which is part of iOS.")
                    .foregroundStyle(SettingsStyle.secondary)
            }
        }
        .scrollContentBackground(.hidden)
        .background(SettingsStyle.background.ignoresSafeArea())
        .navigationTitle("Open Source Licenses")
        .navigationBarTitleDisplayMode(.inline)
    }
}
