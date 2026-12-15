import XCTest
@testable import Crescent

/// Closing a card in the tab switcher (owner, 2026-12-02: a tab of "This Phone" was closed and the switcher jumped to "Test 1"). With several Spaces the switcher shows one
/// Space's tabs; the tab that is on screen after a close is another of that Space's, or none, and the window stays in the Space: it used to be the next of the phone's tabs,
/// in whatever Space, and the switcher followed it there.
@MainActor
final class SwitcherCloseTests: XCTestCase {
    private func settle() async throws {
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }
    }

    private struct Fixture {
        let env: AppEnvironment
        let home: Space, other: Space
        let h1: Node, h2: Node, o1: Node
        let window: BrowserViewController
        let state: WindowState
    }

    private func fixture() throws -> Fixture {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let other = try XCTUnwrap(env.store.addSpace(named: "Test 1", in: env.store.profiles[0].id))
        let h1 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://h1.example/"), in: home.id))
        let h2 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://h2.example/"), in: home.id))
        let o1 = try XCTUnwrap(env.store.addTab(url: URL(string: "https://o1.example/"), in: other.id))      // (the next of the phone's tabs after h2)
        let state = WindowState(spaceID: home.id, activeNodeID: h2.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        return Fixture(env: env, home: home, other: other, h1: h1, h2: h2, o1: o1, window: window, state: state)
    }

    func testClosingTheActiveCardLandsOnAnotherTabOfTheSameSpaceAndThenOnNone() async throws {
        let f = try fixture()
        f.window.switcherIsUp = true
        f.window.closeTab(f.h2.id)
        try await settle()
        XCTAssertEqual(f.state.activeNodeID, f.h1.id, "another tab of the Space the switcher shows, not the next of the phone's tabs (a tab of Test 1)")
        XCTAssertEqual(f.state.spaceID, f.home.id)
        f.window.closeTab(f.h1.id)
        try await settle()
        XCTAssertNil(f.state.activeNodeID, "the Space has nothing open: no tab, not another Space's")
        XCTAssertEqual(f.state.spaceID, f.home.id, "and the window is still in it, so the + opens its new tab there and the switcher keeps showing it")
        XCTAssertNotNil(f.env.store.node(f.o1.id), "(the other Space's tab is untouched)")
    }

    func testClosingAPinInTheSwitcherLandsOnATabOfTheSameSpaceToo() async throws {
        let f = try fixture()
        let pin = try XCTUnwrap(f.env.store.addPin(url: URL(string: "https://pin.example/")!, title: "Pin", in: f.home.id))
        f.env.store.touch(f.o1.id, at: Date())                                    // (the other Space's tab was used last)
        f.state.activeNodeID = pin.id
        f.window.select(pin.id)
        f.window.switcherIsUp = true
        f.window.closeTab(pin.id)
        try await settle()
        XCTAssertNotEqual(f.state.activeNodeID, f.o1.id, "not the tab used last of another Space")
        XCTAssertTrue([f.h1.id, f.h2.id].contains(f.state.activeNodeID ?? UUID()), "a tab of the Space the switcher shows")
    }

    func testWithoutTheSwitcherACloseStillLandsOnTheNextTabOfAnySpaceAndTheWindowFollowsIt() async throws {
        let f = try fixture()
        f.window.closeTab(f.h2.id)
        try await settle()
        XCTAssertEqual(f.state.activeNodeID, f.o1.id, "from the page's own menu or a sidebar the next of the phone's tabs is where it lands, as before")
        XCTAssertEqual(f.state.spaceID, f.other.id, "and the window takes that Space on")
    }

    func testWithOneSpaceTheSwitcherChangesNothing() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let a = try XCTUnwrap(env.store.addTab(url: URL(string: "https://a.example/"), in: space.id))
        let b = try XCTUnwrap(env.store.addTab(url: URL(string: "https://b.example/"), in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: b.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.switcherIsUp = true
        window.closeTab(b.id)
        try await settle()
        XCTAssertEqual(state.activeNodeID, a.id)
    }
}
