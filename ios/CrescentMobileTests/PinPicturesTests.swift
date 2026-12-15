import XCTest
@testable import Crescent

/// A pin that is open is a card in the tab switcher, and a card has the picture of its page (owner, 2026-12-02: the pin's card showed only the site's tile). The picture is kept
/// while the pin is open and goes when it is closed (it stays pinned; what it showed was the page it was left at).
@MainActor
final class PinPicturesTests: XCTestCase {
    private let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!

    private func file(_ env: AppEnvironment, _ id: UUID) throws -> URL {
        try XCTUnwrap(env.snapshots.directoryForTests).appendingPathComponent("\(id.uuidString).jpg")
    }

    func testTheCardsOfOpenPagesAreTheTabsAndThePinsThatAreOpen() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let open = try XCTUnwrap(env.store.addPin(url: URL(string: "https://open.example/")!, title: "Open", in: space.id))
        let shut = try XCTUnwrap(env.store.addPin(url: URL(string: "https://shut.example/")!, title: "Shut", in: space.id))
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://fav.example/"), in: space.id))
        env.store.setFavorite(page.id, true)
        _ = try XCTUnwrap(env.engine.session(for: open.id))
        _ = try XCTUnwrap(env.engine.session(for: page.id))
        XCTAssertEqual(env.pagesWithCards(), [tab.id, open.id, page.id], "a tab, an open pin and an open Favorite; not a pin that is not loaded")
        XCTAssertFalse(env.pagesWithCards().contains(shut.id))
    }

    func testAnOpenPinKeepsItsPictureWhenPicturesArePrunedAndAPinThatIsNotOpenDoesNot() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let open = try XCTUnwrap(env.store.addPin(url: URL(string: "https://open.example/")!, title: "Open", in: space.id))
        let shut = try XCTUnwrap(env.store.addPin(url: URL(string: "https://shut.example/")!, title: "Shut", in: space.id))
        let other = try XCTUnwrap(env.store.addTab(url: URL(string: "https://other.example/"), in: space.id))
        _ = try XCTUnwrap(env.engine.session(for: open.id))
        for node in [open, shut] { try picture.write(to: try file(env, node.id)) }

        env.store.close(other.id)                 // a change that prunes pictures, as the sidebar's Close does
        XCTAssertTrue(FileManager.default.fileExists(atPath: try file(env, open.id).path), "the open pin has a card: its picture stays")
        XCTAssertFalse(FileManager.default.fileExists(atPath: try file(env, shut.id).path), "a pin that is not open has none")
    }

    func testClosingAPinDeletesItsPictureAndItStaysPinned() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let pin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://pin.example/")!, title: "Pin", in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: tab.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(pin.id)
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }
        try picture.write(to: try file(env, pin.id))
        XCTAssertNotNil(env.snapshots.image(for: pin.id), "(its picture is there to begin with)")

        window.closeTab(pin.id)
        XCTAssertNil(env.snapshots.image(for: pin.id), "closed: the picture of the page it was left at goes")
        XCTAssertEqual(env.store.node(pin.id)?.section, .pinned, "and it stays pinned")
        let path = try file(env, pin.id).path
        for _ in 0..<40 where FileManager.default.fileExists(atPath: path) { try await Task.sleep(for: .milliseconds(50)) }      // (the file goes on a background queue)
        XCTAssertFalse(FileManager.default.fileExists(atPath: path))
    }
}
