import XCTest
@testable import Crescent

/// Closing a page opened from one of the computer's Spaces (a pin). On the iPhone it opened the next pin of that Space, which looked as if Close did nothing, and
/// the tab switcher, which lists only the phone's own tabs, said "No open tabs" while the page was on screen (owner, 2026-11-27).
@MainActor
final class ClosingAPinTests: XCTestCase {
    private func settle() async throws {
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }     // the window's model observation runs on the next turns
    }

    func testClosingThePinOnScreenGoesBackToThePhoneTabUsedLastNotToTheNextPin() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let older = try XCTUnwrap(env.store.addTab(url: URL(string: "https://older.example/"), in: space.id))
        let recent = try XCTUnwrap(env.store.addTab(url: URL(string: "https://recent.example/"), in: space.id))
        env.store.touch(older.id, at: Date(timeIntervalSinceNow: -600))
        env.store.touch(recent.id, at: Date(timeIntervalSinceNow: -60))
        let pin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/a")!, title: "A", in: space.id))
        let nextPin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/b")!, title: "B", in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: recent.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(pin.id)
        env.store.recordNavigation(pin.id, url: URL(string: "https://computer.example/a/elsewhere"), title: "Elsewhere")
        try await settle()
        XCTAssertEqual(window.openPins().map(\.id), [pin.id], "the pin on screen is listed in the switcher")

        window.closeTab(pin.id, announce: true)
        try await settle()
        XCTAssertEqual(state.activeNodeID, recent.id, "back to the phone tab used last")
        XCTAssertNotEqual(state.activeNodeID, nextPin.id, "never the next pin of the Space")
        let kept = try XCTUnwrap(env.store.node(pin.id), "it stays pinned")
        XCTAssertEqual(kept.section, .pinned)
        XCTAssertEqual(kept.url, URL(string: "https://computer.example/a"), "at the page it was pinned at")
        XCTAssertTrue(window.openPins().isEmpty, "and it is not open any more")
    }

    func testClosingThePinOnScreenWithNoPhoneTabsLeavesNoOpenTabs() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let pin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/a")!, title: "A", in: space.id))
        _ = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/b")!, title: "B", in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: nil)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(pin.id)
        try await settle()
        XCTAssertEqual(state.activeNodeID, pin.id)
        window.closeTab(pin.id)
        try await settle()
        XCTAssertNil(state.activeNodeID, "\"No open tabs\": the page is closed, and no other pin opens in its place")
        XCTAssertNotNil(env.store.node(pin.id))
    }

    /// Review of #153: on an iPad with two windows, closing a pin in one must not take the tab the other is showing; an iPad's column shows one Space, so
    /// only a tab of that Space is gone back to there.
    func testTheTabToGoBackToIsNeverAnotherWindowsAndOnAnIPadIsOfThisSpace() throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let other = try XCTUnwrap(env.store.addSpace(named: "Other", in: home.profileID))
        let mine = try XCTUnwrap(env.store.addTab(url: URL(string: "https://mine.example/"), in: home.id))
        let theirs = try XCTUnwrap(env.store.addTab(url: URL(string: "https://theirs.example/"), in: home.id))
        let elsewhere = try XCTUnwrap(env.store.addTab(url: URL(string: "https://elsewhere.example/"), in: other.id))
        env.store.touch(mine.id, at: Date(timeIntervalSinceNow: -300))
        env.store.touch(theirs.id, at: Date(timeIntervalSinceNow: -10))
        env.store.touch(elsewhere.id, at: Date(timeIntervalSinceNow: -5))
        let pin = UUID()
        XCTAssertEqual(BrowserViewController.tabToReturnTo(afterClosing: pin, in: env.store), elsewhere.id, "a phone: the tab used last, in any Space")
        XCTAssertEqual(BrowserViewController.tabToReturnTo(afterClosing: pin, in: env.store, excluding: [elsewhere.id, theirs.id]), mine.id,
                       "never one another window has on screen")
        XCTAssertEqual(BrowserViewController.tabToReturnTo(afterClosing: pin, in: env.store, inSpace: home.id), theirs.id, "an iPad: this Space's")
        XCTAssertNil(BrowserViewController.tabToReturnTo(afterClosing: pin, in: env.store, excluding: [mine.id, theirs.id], inSpace: home.id))
    }

    /// Review of #153: deleting a pinned Snapshot went to the next pin of the Space too.
    func testDeletingAPinnedPageGoesBackToWhereYouWereToo() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let pin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/a")!, title: "A", in: space.id))
        let nextPin = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/b")!, title: "B", in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: tab.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(pin.id)
        try await settle()
        window.closeTab(pin.id, deleting: true)
        try await settle()
        XCTAssertNil(env.store.node(pin.id))
        XCTAssertEqual(state.activeNodeID, tab.id)
        XCTAssertNotEqual(state.activeNodeID, nextPin.id)
    }

    /// Review of #153: a pinned split is one page in the switcher (it had a chip per pane, and × on the pane not in front left half the split empty), and
    /// its × closes the whole split.
    func testAPinnedSplitIsOneOpenPinAndClosesWhole() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let left = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/left")!, title: "Left", in: space.id))
        let right = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/right")!, title: "Right", in: space.id))
        _ = try XCTUnwrap(env.store.makeSplit([left.id, right.id]))
        let state = WindowState(spaceID: space.id, activeNodeID: tab.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(left.id)
        try await settle()
        _ = env.engine.session(for: right.id)          // both panes live, as on an iPad
        XCTAssertNotNil(env.engine.existingSession(for: left.id)); XCTAssertNotNil(env.engine.existingSession(for: right.id))
        XCTAssertEqual(window.openPins().count, 1, "one chip for the split")
        window.closeOpenPin(try XCTUnwrap(window.openPins().first).id)
        try await settle()
        XCTAssertNil(env.engine.existingSession(for: left.id)); XCTAssertNil(env.engine.existingSession(for: right.id))
        XCTAssertEqual(state.activeNodeID, tab.id)
        XCTAssertTrue(window.openPins().isEmpty)
    }

    func testClosingAPhoneTabStillLandsOnItsNeighbour() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let first = try XCTUnwrap(env.store.addTab(url: URL(string: "https://one.example/"), in: space.id))
        let second = try XCTUnwrap(env.store.addTab(url: URL(string: "https://two.example/"), in: space.id))
        let third = try XCTUnwrap(env.store.addTab(url: URL(string: "https://three.example/"), in: space.id))
        env.store.touch(third.id, at: Date(timeIntervalSinceNow: -5))
        let state = WindowState(spaceID: space.id, activeNodeID: second.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.closeTab(second.id)
        try await settle()
        XCTAssertEqual(state.activeNodeID, third.id, "a phone tab's close is as it was: the one after it")
        XCTAssertNotNil(env.store.node(first.id))
    }

    /// Owner (2026-11-27): Close All in the switcher's open pins row closes every open pin at once; each stays pinned, and the window lands once.
    func testCloseAllClosesEveryOpenPinAndLandsOnThePhoneTabUsedLast() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let a = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/a")!, title: "A", in: space.id))
        let b = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/b")!, title: "B", in: space.id))
        let c = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/c")!, title: "C", in: space.id))
        let favorite = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/f")!, title: "F", in: space.id))
        env.store.setFavorite(favorite.id, true)
        let state = WindowState(spaceID: space.id, activeNodeID: tab.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        for node in [a, b, c, favorite] { window.select(node.id) }          // each is open now; the last is on screen
        try await settle()
        XCTAssertEqual(Set(window.openPins().map(\.id)), [a.id, b.id, c.id, favorite.id])
        XCTAssertEqual(state.activeNodeID, favorite.id)

        window.closeAllOpenPins()
        try await settle()
        XCTAssertTrue(window.openPins().isEmpty, "none is open any more")
        XCTAssertEqual(state.activeNodeID, tab.id, "the window landed on the phone tab")
        for node in [a, b, c] { XCTAssertEqual(env.store.node(node.id)?.section, .pinned, "it stays pinned") }
        XCTAssertEqual(env.store.node(favorite.id)?.section, .favorite, "a Favorite stays one")
        for node in [a, b, c, favorite] { XCTAssertNil(env.engine.existingSession(for: node.id), "its page is unloaded") }
    }

    /// With a phone tab on screen, Close All unloads the open pins and does not move the window.
    func testCloseAllWithAPhoneTabOnScreenDoesNotMoveTheWindow() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        let a = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/a")!, title: "A", in: space.id))
        let b = try XCTUnwrap(env.store.addPin(url: URL(string: "https://computer.example/b")!, title: "B", in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: tab.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        window.select(a.id); window.select(b.id); window.select(tab.id)          // both pins are open; the phone tab is on screen
        try await settle()
        XCTAssertEqual(Set(window.openPins().map(\.id)), [a.id, b.id])
        window.closeAllOpenPins()
        try await settle()
        XCTAssertTrue(window.openPins().isEmpty)
        XCTAssertEqual(state.activeNodeID, tab.id, "the page on screen did not change")
        XCTAssertNotNil(env.engine.existingSession(for: tab.id))
    }
}
