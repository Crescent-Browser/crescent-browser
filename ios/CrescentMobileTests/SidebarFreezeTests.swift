import XCTest
@testable import Crescent

/// The sidebar used to freeze after a large sync: every row asked `MoveToFolder.isOffered` while building its body, and that walk called
/// `TabStore.children(of:)` once per folder. These tests keep the old results, in the old order, and put a budget on one Space of a few thousand nodes.
@MainActor
final class SidebarFreezeTests: XCTestCase {
    func testMoveToFolderChecksForEveryRowStayWithinBudget() throws {
        let library = Self.largeLibrary()
        let rows = library.store.nodes.filter { $0.spaceID == library.measuredSpace && $0.kind != .split }
        XCTAssertEqual(library.store.nodes.count, 3_000)
        XCTAssertEqual(library.store.spaces.count, 3)
        XCTAssertEqual(library.folderCount, 150)
        XCTAssertGreaterThanOrEqual(library.maxFolderDepth, 5)
        XCTAssertGreaterThan(rows.count, 500)

        let elapsed = ContinuousClock().measure {
            for row in rows {
                _ = MoveToFolder.isOffered(for: row, in: library.store)
            }
            for row in rows {
                _ = library.store.children(of: row.id)
            }
        }
        let seconds = Self.seconds(elapsed)
        print(String(format: "SIDEBAR_FREEZE_TIMING %.4fs rows=%d nodes=%d folders=%d", seconds, rows.count, library.store.nodes.count, library.folderCount))
        // About 0.01 s here; the freeze took over 3 minutes. The budget is wide so a slow CI Simulator never fails correct code.
        XCTAssertLessThan(elapsed, .seconds(5), String(format: "took %.4fs for %d rows in %d nodes", seconds, rows.count, library.store.nodes.count))
    }

    /// `children(of:)` and `folders(in:moving:)` follow the node array, including after the edits a sync applies.
    func testChildrenAndFoldersKeepTheirOrderAfterMovesDeletesAndInserts() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let home = store.spaces[0]
        let reading = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let work = try XCTUnwrap(store.createFolder(named: "Work", in: home.id))
        let clients = try XCTUnwrap(store.createFolder(named: "Clients", in: home.id, parentID: work.id))
        let invoices = try XCTUnwrap(store.createFolder(named: "Invoices", in: home.id, parentID: clients.id))
        let loose = try XCTUnwrap(store.addPin(url: Self.url("loose"), title: "Loose", in: home.id))
        let inWork = try XCTUnwrap(store.addPin(url: Self.url("in-work"), title: "In Work", in: home.id, parentID: work.id))
        let inClients = try XCTUnwrap(store.addPin(url: Self.url("in-clients"), title: "In Clients", in: home.id, parentID: clients.id))
        let tab = try XCTUnwrap(store.addTab(url: Self.url("tab"), title: "Tab", in: home.id))
        let other = try XCTUnwrap(store.addSpace(named: "Other", in: home.profileID))
        let otherFolder = try XCTUnwrap(store.createFolder(named: "Other Folder", in: other.id))
        _ = try XCTUnwrap(store.addPin(url: Self.url("other"), title: "Other Pin", in: other.id, parentID: otherFolder.id))

        XCTAssertEqual(store.pinned(in: home.id).map(\.title), ["Reading", "Work", "Loose"])
        XCTAssertEqual(store.children(of: work.id).map(\.title), ["Clients", "In Work"])
        XCTAssertEqual(store.children(of: clients.id).map(\.title), ["Invoices", "In Clients"])
        assertAgrees(store)

        store.reorder(inWork.id, toSiblingIndex: 0)
        XCTAssertEqual(store.children(of: work.id).map(\.title), ["In Work", "Clients"])
        assertAgrees(store)

        XCTAssertTrue(store.move(loose.id, to: Placement(section: .pinned, spaceID: home.id, parentID: invoices.id, index: 0)))
        XCTAssertEqual(store.children(of: invoices.id).map(\.title), ["Loose"])
        XCTAssertEqual(store.pinned(in: home.id).map(\.title), ["Reading", "Work"])
        assertAgrees(store)

        XCTAssertTrue(store.move(reading.id, to: Placement(section: .pinned, spaceID: home.id, parentID: clients.id, index: nil)))
        XCTAssertEqual(store.children(of: clients.id).map(\.title), ["Invoices", "In Clients", "Reading"])
        assertAgrees(store)

        store.rename(reading.id, to: "Long reads")
        store.recordNavigation(inWork.id, url: Self.url("elsewhere"), title: "Elsewhere")
        XCTAssertEqual(store.node(reading.id)?.title, "Long reads")
        XCTAssertEqual(store.node(inWork.id)?.url, Self.url("elsewhere"))
        XCTAssertEqual(store.node(inWork.id)?.title, "Elsewhere")
        assertAgrees(store)

        XCTAssertTrue(store.move(work.id, to: Placement(section: .pinned, spaceID: other.id, parentID: nil, index: 0)))
        XCTAssertEqual(store.pinned(in: other.id).map(\.title), ["Work", "Other Folder"])
        XCTAssertEqual(store.node(inWork.id)?.spaceID, other.id, "a folder takes its pages with it")
        assertAgrees(store)

        store.remove(clients.id)
        XCTAssertNil(store.node(clients.id))
        XCTAssertNil(store.node(invoices.id))
        XCTAssertNil(store.node(loose.id))
        XCTAssertNil(store.node(reading.id))
        XCTAssertEqual(store.children(of: work.id).map(\.id), [inWork.id])
        assertAgrees(store)

        let fresh = try XCTUnwrap(store.createFolder(named: "Fresh", in: home.id))
        let inserted = try XCTUnwrap(store.addPin(url: Self.url("new"), title: "New", in: home.id, parentID: fresh.id))
        XCTAssertEqual(store.children(of: fresh.id).map(\.id), [inserted.id])
        assertAgrees(store)

        XCTAssertTrue(store.move(tab.id, to: Placement(section: .pinned, spaceID: home.id, parentID: fresh.id, index: 0)))
        XCTAssertEqual(store.children(of: fresh.id).map(\.title), ["Tab", "New"])
        assertAgrees(store)

        let left = try XCTUnwrap(store.addTab(url: Self.url("left"), title: "Left", in: home.id))
        let right = try XCTUnwrap(store.addTab(url: Self.url("right"), title: "Right", in: home.id))
        let split = try XCTUnwrap(store.makeSplit([left.id, right.id]))
        XCTAssertEqual(store.children(of: split.id).map(\.id), [left.id, right.id])
        XCTAssertFalse(MoveToFolder.isOffered(for: try XCTUnwrap(store.node(left.id)), in: store), "a pane leaves its split first")
        assertAgrees(store)

        let favorite = try XCTUnwrap(store.addTab(url: Self.url("fav"), title: "Fav", in: home.id))
        store.setFavorite(favorite.id, true)
        XCTAssertFalse(MoveToFolder.isOffered(for: try XCTUnwrap(store.node(favorite.id)), in: store))
        assertAgrees(store)

        let secret = try XCTUnwrap(store.addPrivateTab(url: Self.url("secret"), title: "Secret", profileID: home.profileID))
        XCTAssertTrue(store.isPrivate(secret.id))
        XCTAssertEqual(store.node(secret.id)?.title, "Secret")
        XCTAssertFalse(MoveToFolder.isOffered(for: secret, in: store))
        XCTAssertFalse(store.isPrivate(inserted.id))
        assertAgrees(store)
        XCTAssertTrue(store.close(secret.id))
        XCTAssertFalse(store.isPrivate(secret.id))
        XCTAssertNil(store.node(secret.id))
        assertAgrees(store)

        let replaced = TabStore()
        XCTAssertTrue(replaced.replaceModel(with: store.snapshot))
        assertAgrees(replaced)
        XCTAssertEqual(replaced.children(of: fresh.id).map(\.title), ["Tab", "New"])
    }

    /// The panel stops listing folders past its depth cap. The offer has to stop in the same place, including for a folder the walk never reaches.
    func testAChainDeeperThanTheCapAgreesWithTheLinearWalk() throws {
        let store = TabStore()
        let space = store.spaces[0]
        var parent: UUID?
        var ids: [UUID] = []
        for index in 0..<40 {
            let folder = try XCTUnwrap(store.createFolder(named: "D\(index)", in: space.id, parentID: parent))
            ids.append(folder.id)
            parent = folder.id
        }
        let page = try XCTUnwrap(store.addPin(url: Self.url("deep"), title: "Deep", in: space.id, parentID: ids[10]))
        XCTAssertEqual(store.children(of: ids[10]).map(\.title), ["D11", "Deep"])
        XCTAssertFalse(MoveToFolder.isOffered(for: try XCTUnwrap(store.node(ids[0])), in: store), "the root of the only chain has nowhere to go")
        XCTAssertTrue(MoveToFolder.isOffered(for: try XCTUnwrap(store.node(ids[32])), in: store), "a folder at the cap can still move up")
        XCTAssertTrue(MoveToFolder.isOffered(for: try XCTUnwrap(store.node(ids[39])), in: store), "a folder past the cap is not in the list, so it does not remove the ones that are")
        XCTAssertTrue(MoveToFolder.isOffered(for: page, in: store))
        assertAgrees(store)
    }

    /// Same answers on the library the timing test builds: every folder's children, and every row's offer against the list the panel would show.
    func testLargeLibraryAgreesWithTheLinearWalk() throws {
        let library = Self.largeLibrary()
        let store = library.store
        var parents = Set(store.nodes.compactMap(\.parentID))
        for node in store.nodes where node.kind == .folder { parents.insert(node.id) }
        for parent in parents {
            XCTAssertEqual(store.children(of: parent).map(\.id), Self.referenceChildren(store, parent))
        }
        for space in store.spaces {
            XCTAssertEqual(store.pinned(in: space.id).map(\.id), Self.linearPinned(store, space.id))
            XCTAssertEqual(store.today(in: space.id).map(\.id), Self.linearToday(store, space.id))
            XCTAssertEqual(MoveToFolder.folders(in: space.id, store: store), Self.referenceFolders(store, space: space.id, moving: nil))
        }
        for profile in store.profiles {
            XCTAssertEqual(store.favorites(in: profile.id).map(\.id), Self.linearFavorites(store, profile.id))
        }
        // One folder at each depth, plus a top-level pin, a nested pin and a Today tab: the linear walk is too slow to repeat for every row.
        var sample: [Node] = []
        var seenDepth: Set<Int> = []
        for folder in store.nodes where folder.spaceID == library.measuredSpace && folder.kind == .folder {
            if seenDepth.insert(store.ancestors(of: folder.id).count).inserted { sample.append(folder) }
        }
        let pages = store.nodes.filter { $0.spaceID == library.measuredSpace && $0.isPage }
        if let top = pages.first(where: { $0.parentID == nil && $0.section == .pinned }) { sample.append(top) }
        if let nested = pages.first(where: { $0.parentID != nil }) { sample.append(nested) }
        if let today = pages.first(where: { $0.section == .today }) { sample.append(today) }
        for node in sample {
            XCTAssertEqual(MoveToFolder.folders(in: library.measuredSpace, store: store, moving: node.id),
                           Self.referenceFolders(store, space: library.measuredSpace, moving: node.id), node.title)
        }
        for row in store.nodes where row.spaceID == library.measuredSpace {
            let listed = MoveToFolder.folders(in: library.measuredSpace, store: store, moving: row.id)
            let blocked = row.kind == .split || row.section == .favorite || row.parentID.flatMap { store.node($0)?.kind == .split } == true
            if blocked {
                XCTAssertFalse(MoveToFolder.isOffered(for: row, in: store), row.title)
            } else {
                XCTAssertEqual(MoveToFolder.isOffered(for: row, in: store), !listed.isEmpty, row.title)
            }
        }
    }

    // MARK: Agreement with the walk the panel used to do on every row

    private func assertAgrees(_ store: TabStore, file: StaticString = #filePath, line: UInt = #line) {
        for space in store.spaces {
            XCTAssertEqual(store.pinned(in: space.id).map(\.id), Self.linearPinned(store, space.id), file: file, line: line)
            XCTAssertEqual(store.today(in: space.id).map(\.id), Self.linearToday(store, space.id), file: file, line: line)
            XCTAssertEqual(MoveToFolder.folders(in: space.id, store: store), Self.referenceFolders(store, space: space.id, moving: nil), file: file, line: line)
        }
        for profile in store.profiles {
            XCTAssertEqual(store.favorites(in: profile.id).map(\.id), Self.linearFavorites(store, profile.id), file: file, line: line)
        }
        var parents = Set(store.nodes.compactMap(\.parentID))
        for node in store.nodes {
            parents.insert(node.id)
            guard let space = node.spaceID else {
                XCTAssertFalse(MoveToFolder.isOffered(for: node, in: store), node.title, file: file, line: line)
                continue
            }
            let listed = MoveToFolder.folders(in: space, store: store, moving: node.id)
            XCTAssertEqual(listed, Self.referenceFolders(store, space: space, moving: node.id), node.title, file: file, line: line)
            let blocked = node.kind == .split || node.section == .favorite || store.isPrivate(node.id)
                || node.parentID.flatMap { store.node($0)?.kind == .split } == true
            if blocked {
                XCTAssertFalse(MoveToFolder.isOffered(for: node, in: store), node.title, file: file, line: line)
            } else {
                XCTAssertEqual(MoveToFolder.isOffered(for: node, in: store), !listed.isEmpty, node.title, file: file, line: line)
            }
        }
        for parent in parents {
            XCTAssertEqual(store.children(of: parent).map(\.id), Self.referenceChildren(store, parent), file: file, line: line)
        }
        XCTAssertTrue(store.children(of: UUID()).isEmpty, file: file, line: line)
    }

    private static func linearPinned(_ store: TabStore, _ space: UUID) -> [UUID] {
        store.nodes.filter { $0.section == .pinned && $0.spaceID == space && $0.parentID == nil }.map(\.id)
    }

    private static func linearToday(_ store: TabStore, _ space: UUID) -> [UUID] {
        store.nodes.filter { $0.section == .today && $0.spaceID == space && $0.parentID == nil }.map(\.id)
    }

    private static func linearFavorites(_ store: TabStore, _ profile: UUID) -> [UUID] {
        store.nodes.filter { $0.section == .favorite && $0.profileID == profile && $0.parentID == nil }.map(\.id)
    }

    /// What `children(of:)` did before the index: the matching nodes, in `nodes` order.
    private static func referenceChildren(_ store: TabStore, _ parent: UUID) -> [UUID] {
        store.nodes.filter { $0.parentID == parent }.map(\.id)
    }

    /// What `folders(in:moving:)` did before the index, so a faster lookup still has to list the same folders.
    private static func referenceFolders(_ store: TabStore, space: UUID, moving: UUID?) -> [MoveToFolder.Folder] {
        var result: [MoveToFolder.Folder] = []
        var seen: Set<UUID> = []
        func visit(_ parent: UUID?, depth: Int) {
            guard depth <= MoveToFolder.maxDepth else { return }
            let children: [Node]
            if let parent {
                children = store.nodes.filter { $0.parentID == parent }
            } else {
                children = store.nodes.filter { $0.section == .pinned && $0.spaceID == space && $0.parentID == nil }
            }
            for node in children where node.kind == .folder && node.id != moving && seen.insert(node.id).inserted {
                result.append(.init(id: node.id, parent: parent, name: node.displayTitle))
                visit(node.id, depth: depth + 1)
            }
        }
        visit(nil, depth: 0)
        return result
    }

    private struct Library {
        var store: TabStore
        var measuredSpace: UUID
        var folderCount: Int
        var maxFolderDepth: Int
    }

    /// Three Spaces, 150 folders in the first (a spine down to depth 5, then siblings), and 3,000 nodes in all. Pages use example.com.
    private static func largeLibrary() -> Library {
        let personal = Profile(id: UUID(), name: "Personal")
        let work = Profile(id: UUID(), name: "Work")
        let home = Space(id: UUID(), profileID: personal.id, name: "Home", themeID: "aurora", symbol: "house.fill")
        let studio = Space(id: UUID(), profileID: personal.id, name: "Studio", themeID: "harbor", symbol: "paintpalette.fill")
        let clients = Space(id: UUID(), profileID: work.id, name: "Clients", themeID: "dusk", symbol: "briefcase.fill")
        let now = Date(timeIntervalSince1970: 1_700_000_000)
        var nodes: [Node] = []
        var folderIDs: [UUID] = []
        var folderDepth: [Int] = []
        for index in 0..<150 {
            let parentSlot: Int?
            if index < 6 {
                parentSlot = nil
            } else {
                parentSlot = (0..<index).last { folderDepth[$0] < 5 }
            }
            let depth = (parentSlot.map { folderDepth[$0] } ?? 0) + 1
            let id = UUID()
            nodes.append(Node(id: id, profileID: home.profileID, spaceID: home.id, section: .pinned, kind: .folder,
                              parentID: parentSlot.map { folderIDs[$0] }, title: "Folder \(index)", url: nil, savedURL: nil,
                              createdAt: now, lastActiveAt: now))
            folderIDs.append(id)
            folderDepth.append(depth)
        }
        for index in 0..<550 {
            let parent = index.isMultiple(of: 5) ? nil : folderIDs[index % folderIDs.count]
            nodes.append(page(index, space: home, parent: parent, section: .pinned, now: now))
        }
        for index in 0..<50 {
            nodes.append(page(1_000 + index, space: home, parent: nil, section: .today, now: now))
        }
        for index in 0..<1_125 {
            nodes.append(page(2_000 + index, space: studio, parent: nil, section: .pinned, now: now))
        }
        for index in 0..<1_125 {
            nodes.append(page(4_000 + index, space: clients, parent: nil, section: .pinned, now: now))
        }
        let snapshot = ModelSnapshot(profiles: [personal, work], spaces: [home, studio, clients], nodes: nodes, archive: [], lastSpaceID: home.id)
        let store = TabStore(snapshot: snapshot)
        return Library(store: store, measuredSpace: home.id, folderCount: folderIDs.count, maxFolderDepth: folderDepth.max() ?? 0)
    }

    private static func page(_ index: Int, space: Space, parent: UUID?, section: NodeSection, now: Date) -> Node {
        let address = url("p\(index)")
        return Node(id: UUID(), profileID: space.profileID, spaceID: space.id, section: section, kind: .page, parentID: parent,
                    title: "Page \(index)", url: address, savedURL: section == .pinned ? address : nil, createdAt: now, lastActiveAt: now)
    }

    private static func url(_ name: String) -> URL { URL(string: "https://example.com/\(name)")! }

    private static func seconds(_ duration: Duration) -> Double {
        Double(duration.components.seconds) + Double(duration.components.attoseconds) / 1e18
    }
}
