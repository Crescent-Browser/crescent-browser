import UIKit
import XCTest
@testable import Crescent

/// The model behind the Arc-style chrome: the phone's tabs as one list across Spaces, the desktop's emoji for Spaces and Profiles, and the
/// tab switcher's pictures.
@MainActor
final class ChromeRedesignTests: XCTestCase {
    func testThePhonesTabsAreOneListAcrossSpacesAndProfilesOldestFirst() throws {
        let store = TabStore()
        let home = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let office = try XCTUnwrap(store.spaces(in: work.id).first ?? store.addSpace(named: "Office", in: work.id))
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: home.id))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: office.id))
        let c = try XCTUnwrap(store.addTab(url: URL(string: "https://c.example/"), in: home.id))
        _ = store.addPin(url: URL(string: "https://pinned.example/")!, in: home.id)
        XCTAssertEqual(store.phoneTabs().map(\.id), [a.id, b.id, c.id], "every Space's open tabs, in the order they were opened; pins are not tabs")

        // A split shows as the pane in front.
        let split = try XCTUnwrap(store.makeSplit([a.id, c.id]))
        store.focus(c.id)
        let tabs = store.phoneTabs()
        XCTAssertEqual(tabs.count, 2)
        XCTAssertTrue(tabs.contains { $0.id == b.id })
        XCTAssertTrue(tabs.contains { $0.id == (store.node(split.id)?.focusedChild ?? c.id) })
    }

    func testASpaceIconIsASymbolOrAnEmoji() {
        XCTAssertTrue(SpaceGlyph.isSystemSymbol("house.fill"), "Spaces made on older phone builds have SF Symbol names")
        XCTAssertFalse(SpaceGlyph.isSystemSymbol("🏠"), "the desktop's Spaces have emoji, drawn as text (Image(systemName:) would draw nothing)")
        XCTAssertFalse(SpaceGlyph.isSystemSymbol("👩🏽‍💻"))
        XCTAssertFalse(SpaceGlyph.isSystemSymbol(""))
        XCTAssertFalse(SpaceGlyph.isSystemSymbol("not.a.real.symbol.name"))
    }

    func testTheDesktopsProfileEmojiIsKeptAndFollowsTheDesktop() {
        let store = TabStore()
        var map = SyncIDMap()
        func tree(icon: String?) -> SyncedTree {
            var t = SyncedTree()
            t.add(SyncedEntity(id: "p", kind: .profile, parent: "root", name: "Desk", icon: icon))
            t.add(SyncedEntity(id: "s", kind: .space, parent: "p", name: "Work", icon: "💼", theme: "tidepool"))
            return t
        }
        store.applySyncedTree(tree(icon: "🦊"), map: &map, vault: "v", removed: Set(store.syncedTree(map: &map).entities.keys))
        XCTAssertEqual(store.profiles.first?.icon, "🦊")
        XCTAssertEqual(store.spaces.first?.symbol, "💼", "the desktop's Space emoji is the Space's icon")
        // The phone never edits a Profile's emoji, so it never sends one: what goes out for a Profile is its name only.
        XCTAssertNil(store.syncedTree(map: &map).entities["p"]?.icon)
        store.applySyncedTree(tree(icon: nil), map: &map, vault: "v", removed: [])
        XCTAssertNil(store.profiles.first?.icon, "the desktop took the emoji away")
    }

    func testAProfileFromAnOlderFileHasNoEmoji() throws {
        let data = Data(#"{"id":"6F0C1F38-5F9D-4451-9D64-51E1B0FC1DA7","name":"Personal"}"#.utf8)
        let profile = try JSONDecoder().decode(Profile.self, from: data)
        XCTAssertEqual(profile.name, "Personal")
        XCTAssertNil(profile.icon)
    }

    func testTabPicturesOfTabsThatAreGoneAreDeleted() throws {
        let directory = makeTempDirectory()
        let snapshots = TabSnapshots(directory: directory)
        let kept = UUID(), gone = UUID()
        let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!
        for id in [kept, gone] { try picture.write(to: directory.appendingPathComponent("\(id.uuidString).jpg")) }
        try Data("other".utf8).write(to: directory.appendingPathComponent("notes.txt"))

        snapshots.prune(keeping: [kept])
        XCTAssertNotNil(snapshots.image(for: kept), "a picture on disk is read back after a relaunch")
        XCTAssertNil(snapshots.image(for: gone))
        XCTAssertFalse(FileManager.default.fileExists(atPath: directory.appendingPathComponent("\(gone.uuidString).jpg").path))

        snapshots.remove(kept)
        XCTAssertNil(snapshots.image(for: kept), "closing a tab deletes its picture")
        try picture.write(to: directory.appendingPathComponent("\(kept.uuidString).jpg"))
        snapshots.removeAll()
        XCTAssertNil(snapshots.image(for: kept), "Clear Browsing Data deletes every picture")
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: directory.path), [])
    }

    // MARK: Review fixes

    private func settle() async throws {
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }     // the window's model observation runs on the next turns
    }

    /// Closing a tab lands on the next of the phone's tabs, which may be in another Space: the window takes that Space on and stays there
    /// (it used to keep its old Space and then jump between tabs on every change).
    func testClosingATabIntoAnotherSpaceFollowsItAndStaysPut() async throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let work = env.store.addProfile(named: "Work")
        let office = try XCTUnwrap(env.store.spaces(in: work.id).first ?? env.store.addSpace(named: "Office", in: work.id))
        let h1 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://h1.example/"), in: home.id))
        let w1 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://w1.example/"), in: office.id))
        _ = try XCTUnwrap(env.store.addTab(url: URL(string: "https://w2.example/"), in: office.id))
        let state = WindowState(spaceID: home.id, activeNodeID: h1.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()

        window.closeTab(h1.id)
        try await settle()
        XCTAssertEqual(state.activeNodeID, w1.id)
        XCTAssertEqual(state.spaceID, office.id, "the window follows the tab into its Space (and a new tab opens in its Profile)")
        env.store.recordNavigation(w1.id, url: URL(string: "https://w1.example/next"), title: "Next")
        try await settle()
        XCTAssertEqual(state.activeNodeID, w1.id, "a later change does not send the window to another tab")
    }

    /// Choosing the second pane of a split from the sidebar or the drawer puts the split's focus on it: the switcher lists a split once, by its focused pane, and the
    /// card must be the page that is on screen.
    func testChoosingAPaneOfASplitFromAListFocusesIt() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let a = try XCTUnwrap(env.store.addTab(url: URL(string: "https://a.example/"), in: space.id))
        let b = try XCTUnwrap(env.store.addTab(url: URL(string: "https://b.example/"), in: space.id))
        let split = try XCTUnwrap(env.store.makeSplit([a.id, b.id]))
        XCTAssertEqual(env.store.node(split.id)?.focusedChild, a.id, "a new split is focused on its first pane")
        let state = WindowState(spaceID: space.id, activeNodeID: a.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()

        window.select(b.id)
        try await settle()
        XCTAssertEqual(state.activeNodeID, b.id)
        XCTAssertEqual(env.store.node(split.id)?.focusedChild, b.id, "the split's focus follows the page on screen")
        window.select(a.id)
        try await settle()
        XCTAssertEqual(env.store.node(split.id)?.focusedChild, a.id)
    }

    /// Removing the page on screen from the Favorites moves it into a Space; the window follows it instead of leaving it.
    func testRemovingTheFavoriteOnScreenKeepsItOnScreen() async throws {
        let env = makeEnvironment()
        let profile = env.store.profiles[0]
        let first = env.store.spaces[0]
        let second = try XCTUnwrap(env.store.addSpace(named: "Second", in: profile.id))
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://fav.example/"), in: second.id))
        env.store.setFavorite(page.id, true)
        let state = WindowState(spaceID: second.id, activeNodeID: page.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()

        env.store.setFavorite(page.id, false)
        try await settle()
        XCTAssertEqual(state.activeNodeID, page.id)
        XCTAssertEqual(state.spaceID, env.store.node(page.id)?.spaceID, "the window is in the page's Space")
        _ = first
    }

    /// Choosing another Profile's Favorite (from a search) moves the window into that Profile, so + opens a tab there.
    func testChoosingAnotherProfilesFavoriteMovesTheWindowIntoThatProfile() throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let work = env.store.addProfile(named: "Work")
        let office = try XCTUnwrap(env.store.spaces(in: work.id).first ?? env.store.addSpace(named: "Office", in: work.id))
        let favorite = try XCTUnwrap(env.store.addTab(url: URL(string: "https://work.example/"), in: office.id))
        env.store.setFavorite(favorite.id, true)
        let h1 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://h1.example/"), in: home.id))
        let state = WindowState(spaceID: home.id, activeNodeID: h1.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(favorite.id)
        XCTAssertEqual(env.store.space(state.spaceID)?.profileID, work.id)
    }

    /// A tab that stops being an open tab (closed from the sidebar, archived, pinned, or in a deleted Space) loses its picture at once.
    func testPicturesGoWhenTheirTabsDoWhateverClosedThem() throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let other = try XCTUnwrap(env.store.addSpace(named: "Other", in: env.store.profiles[0].id))
        let closed = try XCTUnwrap(env.store.addTab(url: URL(string: "https://a.example/"), in: home.id))
        let pinned = try XCTUnwrap(env.store.addTab(url: URL(string: "https://b.example/"), in: home.id))
        let inDeletedSpace = try XCTUnwrap(env.store.addTab(url: URL(string: "https://c.example/"), in: other.id))
        let kept = try XCTUnwrap(env.store.addTab(url: URL(string: "https://d.example/"), in: home.id))
        let directory = try XCTUnwrap(env.snapshots.directoryForTests)
        let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!
        func file(_ id: UUID) -> String { directory.appendingPathComponent("\(id.uuidString).jpg").path }
        for node in [closed, pinned, inDeletedSpace, kept] { try picture.write(to: URL(fileURLWithPath: file(node.id))) }

        env.store.close(closed.id)                    // as the sidebar's Close does, without the window
        env.store.pin(pinned.id)
        XCTAssertTrue(env.store.deleteSpace(other.id))
        for node in [closed, pinned, inDeletedSpace] {
            XCTAssertFalse(FileManager.default.fileExists(atPath: file(node.id)), "\(node.url!) is no longer an open tab")
        }
        XCTAssertTrue(FileManager.default.fileExists(atPath: file(kept.id)))
    }

    /// A page on screen moved into another Profile's Space (pinned there, or moved by sync) is shown again, rebuilt with that Profile's site
    /// data, not left blank.
    func testMovingThePageOnScreenIntoAnotherProfileShowsItAgain() async throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let work = env.store.addProfile(named: "Work")
        let office = try XCTUnwrap(env.store.spaces(in: work.id).first ?? env.store.addSpace(named: "Office", in: work.id))
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://move.example/"), in: home.id))
        let state = WindowState(spaceID: home.id, activeNodeID: page.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        XCTAssertEqual(window.mountedNodeIDs, [page.id])
        let before = try XCTUnwrap(env.engine.existingSession(for: page.id))

        XCTAssertTrue(env.store.move(page.id, to: Placement(section: .pinned, spaceID: office.id, parentID: nil, index: nil)))
        try await settle()
        XCTAssertEqual(state.activeNodeID, page.id)
        XCTAssertEqual(state.spaceID, office.id)
        let after = try XCTUnwrap(env.engine.existingSession(for: page.id), "the page has a web view again")
        XCTAssertFalse(after === before, "a new one, for the Work Profile")
        XCTAssertEqual(after.profileID, work.id)
        XCTAssertEqual(window.mountedNodeIDs, [page.id], "and it is the one on screen")
    }
}
