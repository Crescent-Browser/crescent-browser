import SwiftUI

/// "Move to Folder": a page or a folder of a Space goes into one of the Space's folders, however deep it is, in a tap or two (the desktop's right-click panel). A first choice
/// pins it at the top level of the Space; below it the last folders used, then the folders as a tree (the path to the item's own folder open); a box filters them by name
/// as you type. Rules: `MoveToFolder`. A tab from Today is pinned into the folder, as dropping it on a folder does.
struct MoveToFolderView: View {
    let environment: AppEnvironment
    /// The item being moved.
    let nodeID: UUID
    @Environment(\.dismiss) private var dismiss
    @Environment(\.dynamicTypeSize) private var textSize

    @State private var query = ""
    /// Folders opened by the person; the path to the item's own folder is open from the start.
    @State private var open: Set<UUID> = []
    @State private var openedPath = false

    private var store: TabStore { environment.store }
    private var settings: AppSettings { environment.settings }

    var body: some View {
        NavigationStack {
            Group {
                if let node = store.node(nodeID), let spaceID = node.spaceID {
                    list(node, spaceID: spaceID)
                } else {
                    // (the item went while the panel was open)
                    ContentUnavailableView("Nothing to move", systemImage: "folder")
                }
            }
            .navigationTitle("Move to Folder")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .topBarLeading) { Button("Cancel") { dismiss() }.accessibilityIdentifier("moveCancel") } }
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always), prompt: "Find a folder")
        }
        .accessibilityIdentifier("moveToFolderSheet")
    }

    private func list(_ node: Node, spaceID: UUID) -> some View {
        let folders = MoveToFolder.folders(in: spaceID, store: store, moving: node.id)
        let current = node.parentID.flatMap { store.node($0) }?.kind == .folder ? node.parentID : nil
        let atTopLevel = node.section == .pinned && current == nil
        return List {
            if query.trimmingCharacters(in: .whitespaces).isEmpty {
                Section {
                    Button { choose(node, into: nil) } label: {
                        choiceLabel(title: current == nil && node.section != .pinned ? "Pin at top level" : "Top level of this Space", systemImage: "pin", note: atTopLevel ? "current" : nil)
                    }
                    .disabled(atTopLevel)
                    .accessibilityIdentifier("moveTopLevel")
                }
                let recent = MoveToFolder.recent(settings.moveRecentFolders, live: Set(folders.map(\.id)), current: current)
                if !recent.isEmpty {
                    Section("Recent") {
                        ForEach(recent, id: \.self) { id in
                            if let folder = folders.first(where: { $0.id == id }) { folderChoice(folder, node: node, folders: folders, current: current, path: true) }
                        }
                    }
                }
                Section("Folders") {
                    ForEach(MoveToFolder.rows(folders, open: open, current: current), id: \.id) { row in treeRow(row, node: node) }
                }
            } else {
                let matches = MoveToFolder.matches(folders, query: query, current: current)
                if matches.isEmpty {
                    ContentUnavailableView.search(text: query)
                } else {
                    Section {
                        ForEach(matches, id: \.id) { match in
                            Button { choose(node, into: match.id) } label: {
                                choiceLabel(title: match.name, systemImage: "folder", note: match.isCurrent ? "current" : nil, path: match.path)
                            }
                            .disabled(match.isCurrent)
                            .accessibilityIdentifier("moveFolder-\(match.name)")
                        }
                    }
                }
            }
        }
        .onAppear {
            // the path to the item's own folder, open, so that the folder it is in can be seen
            guard !openedPath else { return }
            openedPath = true
            open = MoveToFolder.ancestors(of: current, in: folders)
        }
    }

    private func folderChoice(_ folder: MoveToFolder.Folder, node: Node, folders: [MoveToFolder.Folder], current: UUID?, path: Bool) -> some View {
        var names: [String] = []
        var at = folder.parent
        while let id = at, let parent = folders.first(where: { $0.id == id }), names.count < MoveToFolder.maxDepth { names.insert(parent.name, at: 0); at = parent.parent }
        return Button { choose(node, into: folder.id) } label: {
            choiceLabel(title: folder.name, systemImage: "folder", note: folder.id == current ? "current" : nil, path: path ? MoveToFolder.pathText(names) : "")
        }
        .disabled(folder.id == current)
        .accessibilityIdentifier("moveRecent-\(folder.name)")
    }

    private func treeRow(_ row: MoveToFolder.Row, node: Node) -> some View {
        HStack(spacing: 4) {
            Color.clear.frame(width: CGFloat(row.depth) * 18, height: 1)
            Button {
                if open.contains(row.id) { open.remove(row.id) } else { open.insert(row.id) }
            } label: {
                Image(systemName: row.isOpen ? "chevron.down" : "chevron.right")
                    .font(.footnote.weight(.semibold)).foregroundStyle(.secondary)
                    .frame(width: 28, height: 28)
                    .opacity(row.hasChildren ? 1 : 0)
            }
            .buttonStyle(.plain)
            .disabled(!row.hasChildren)
            .accessibilityLabel(row.isOpen ? "Collapse \(row.name)" : "Expand \(row.name)")
            .accessibilityHidden(!row.hasChildren)
            .accessibilityIdentifier("moveExpand-\(row.name)")
            Button { choose(node, into: row.id) } label: {
                choiceLabel(title: row.name, systemImage: row.isOpen ? "folder.fill" : "folder", note: row.isCurrent ? "current" : nil)
            }
            .disabled(row.isCurrent)
            .accessibilityIdentifier("moveFolder-\(row.name)")
        }
    }

    private func choiceLabel(title: String, systemImage: String, note: String?, path: String = "") -> some View {
        HStack(spacing: 10) {
            Image(systemName: systemImage).foregroundStyle(Color.accentColor).frame(width: 24)
            VStack(alignment: .leading, spacing: 1) {
                Text(title).foregroundStyle(Color.primary).lineLimit(textSize.isAccessibilitySize ? 3 : 1)
                if !path.isEmpty { Text(path).font(.caption).foregroundStyle(.secondary).lineLimit(1) }
            }
            Spacer(minLength: 8)
            if let note { Text(note).font(.caption).foregroundStyle(.secondary) }
        }
        .contentShape(Rectangle())
    }

    /// Moves the item and closes. The folder goes to the front of the ones used last.
    private func choose(_ node: Node, into folder: UUID?) {
        guard let spaceID = node.spaceID else { return }
        let placement = MoveToFolder.placement(into: folder, in: spaceID)
        if SidebarDrop.apply(SidebarDrop.Resolution(action: .place(placement), shown: .onto), dragged: node.id, in: store), let folder {
            var recent = settings.moveRecentFolders
            MoveToFolder.pushRecent(&recent, folder)
            settings.moveRecentFolders = recent
        }
        dismiss()
    }
}
