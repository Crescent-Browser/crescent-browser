import XCTest
@testable import Crescent

/// Snooze ("Remind me") on the phone: the desktop's rules (chromium/crescent/snooze_policy.h), the store, and pinning from the page sheet.
@MainActor
final class SnoozeTests: XCTestCase {
    private var calendar: Calendar = {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "Asia/Singapore")!
        calendar.locale = Locale(identifier: "en_US")
        return calendar
    }()

    private func date(_ y: Int, _ m: Int, _ d: Int, _ h: Int, _ min: Int = 0) -> Date {
        calendar.date(from: DateComponents(year: y, month: m, day: d, hour: h, minute: min))!
    }

    func testTheLabelCountsDownAsTheDesktopsDoes() {
        let now = date(2026, 11, 25, 14)
        XCTAssertEqual(Snooze.chipText(now.addingTimeInterval(30), now: now), "1m", "never 0m")
        XCTAssertEqual(Snooze.chipText(now.addingTimeInterval(45 * 60), now: now), "45m")
        XCTAssertEqual(Snooze.chipText(now.addingTimeInterval(61 * 60), now: now), "1h")
        XCTAssertEqual(Snooze.chipText(now.addingTimeInterval(5 * 3600), now: now), "5h")
        XCTAssertEqual(Snooze.chipText(now.addingTimeInterval(2 * 86_400), now: now), "2d")
        XCTAssertEqual(Snooze.chipText(now, now: now), "Due")
        XCTAssertEqual(Snooze.state(now.addingTimeInterval(-1), now: now), .due)
        XCTAssertEqual(Snooze.state(nil, now: now), .none)
    }

    func testThePresetsAreTheDesktopsFour() {
        let wednesday = date(2026, 11, 25, 14)
        let presets = Snooze.presets(now: wednesday, calendar: calendar)
        XCTAssertEqual(presets.map(\.chip), ["1h", "3h", "Tomorrow", "Next week"])
        XCTAssertEqual(presets[0].until, date(2026, 11, 25, 15))
        XCTAssertEqual(presets[1].until, date(2026, 11, 25, 17))
        XCTAssertEqual(presets[2].until, date(2026, 11, 26, 9), "tomorrow at 9:00")
        XCTAssertEqual(presets[3].until, date(2026, 11, 30, 9), "next Monday at 9:00")
        // On a Sunday "next week" is the Monday after next, not tomorrow.
        let sunday = date(2026, 11, 29, 20)
        XCTAssertEqual(Snooze.presets(now: sunday, calendar: calendar)[3].until, date(2026, 12, 7, 9))
        XCTAssertEqual(Snooze.presets(now: sunday, calendar: calendar)[2].until, date(2026, 11, 30, 9))
        XCTAssertEqual(Snooze.wakeText(date(2026, 11, 25, 17), now: wednesday, calendar: calendar).prefix(6), "today ")
        XCTAssertTrue(Snooze.wakeText(date(2026, 11, 26, 9), now: wednesday, calendar: calendar).hasPrefix("tomorrow "))
        XCTAssertTrue(Snooze.wakeText(date(2026, 11, 30, 9), now: wednesday, calendar: calendar).hasPrefix("Mon "))
    }

    func testOnlyPinsSnoozeAndTheSnoozedListIsSoonestFirst() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/"), in: space.id))
        store.setSnooze(tab.id, until: Date().addingTimeInterval(3600))
        XCTAssertNil(store.node(tab.id)?.snoozeUntil, "a tab has nowhere to come back to")
        let later = try XCTUnwrap(store.addPin(url: URL(string: "https://b.example/")!, title: "B", in: space.id))
        let sooner = try XCTUnwrap(store.addPin(url: URL(string: "https://a.example/")!, title: "A", in: space.id))
        let awake = try XCTUnwrap(store.addPin(url: URL(string: "https://c.example/")!, title: "C", in: space.id))
        store.setSnooze(later.id, until: Date().addingTimeInterval(7200))
        store.setSnooze(sooner.id, until: Date().addingTimeInterval(3600))
        XCTAssertEqual(store.snoozed(in: space.id).map(\.id), [sooner.id, later.id])
        XCTAssertFalse(store.snoozed(in: space.id).contains { $0.id == awake.id })
        XCTAssertTrue(store.isAsleep(try XCTUnwrap(store.node(sooner.id))))
        // A due pin is no longer asleep: it is back among the pins.
        XCTAssertFalse(store.isAsleep(try XCTUnwrap(store.node(sooner.id)), now: Date().addingTimeInterval(4000)))
        // Unpinned, it is a tab and has no snooze; made a Favorite, the same.
        store.unpin(later.id)
        XCTAssertNil(store.node(later.id)?.snoozeUntil)
        store.setFavorite(sooner.id, true)
        XCTAssertNil(store.node(sooner.id)?.snoozeUntil)
        // A time a year and more ahead is not a snooze.
        store.setSnooze(awake.id, until: Date().addingTimeInterval(400 * 86_400))
        XCTAssertNil(store.node(awake.id)?.snoozeUntil)
    }

    func testANodeFromAnOlderFileHasNoSnooze() throws {
        let store = TabStore()
        let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://a.example/")!, in: store.spaces[0].id))
        var json = try JSONSerialization.jsonObject(with: JSONEncoder().encode(pin)) as! [String: Any]
        json["snoozeUntil"] = nil
        let decoded = try JSONDecoder().decode(Node.self, from: JSONSerialization.data(withJSONObject: json))
        XCTAssertNil(decoded.snoozeUntil)
    }

    /// Pinning a tab makes a pin of its page in the chosen Space (snoozed with Remind me); the tab stays open on screen and among the
    /// phone's tabs, as on Arc: a pin and a tab are separate things.
    func testPinAndSnoozeFromThePage() async throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let other = try XCTUnwrap(env.store.addSpace(named: "Weekend", in: home.profileID))
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://later.example/"), title: "Later", in: home.id))
        let state = WindowState(spaceID: home.id, activeNodeID: page.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()

        let until = Date().addingTimeInterval(3 * 3600)
        let pinID = try XCTUnwrap(window.pin(page.id, as: PinChoice(spaceID: other.id, folderID: nil, until: until)))
        XCTAssertNotEqual(pinID, page.id, "a new pin, not the tab moved")
        let pin = try XCTUnwrap(env.store.node(pinID))
        XCTAssertEqual(pin.section, .pinned)
        XCTAssertEqual(pin.spaceID, other.id)
        XCTAssertEqual(pin.savedURL?.absoluteString, "https://later.example/")
        XCTAssertEqual(pin.snoozeUntil?.timeIntervalSince1970 ?? 0, until.timeIntervalSince1970, accuracy: 0.5, "to the second, as the wire carries it")
        XCTAssertEqual(env.store.snoozed(in: other.id).map(\.id), [pinID])
        XCTAssertEqual(env.store.node(page.id)?.section, .today, "the tab is still a tab")
        XCTAssertTrue(env.store.phoneTabs().contains { $0.id == page.id }, "among the phone's tabs")
        XCTAssertEqual(state.activeNodeID, page.id, "and still on screen")
        XCTAssertNil(env.store.node(page.id)?.snoozeUntil, "only the pin sleeps")

        window.select(pinID)
        XCTAssertNil(env.store.node(pinID)?.snoozeUntil, "opening the pin wakes it")

        let folder = try XCTUnwrap(env.store.createFolder(named: "Reading", in: other.id))
        window.select(page.id)
        let second = try XCTUnwrap(window.pin(page.id, as: PinChoice(spaceID: other.id, folderID: folder.id, until: nil)))
        XCTAssertEqual(env.store.node(second)?.parentID, folder.id, "into the folder chosen")
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(state.activeNodeID, page.id, "the tab stays on screen")
    }

    /// Pin to's list: everything when it fits (every Space open); else as much as the room above the tile allows, two and a half Space
    /// rows at least and eight and a half at most.
    func testPinToListFitsTheRoomAboveTheTile() {
        let space = PinPopoverView.spaceRow, folder = PinPopoverView.folderRow, chrome = PinPopoverView.chrome
        func spaces(_ n: Int, folders: Int = 0) -> [PinPopoverView.SpaceTarget] {
            (0..<n).map { i in
                .init(id: UUID(), symbol: "star", name: "S\(i)", themeID: "aurora", profile: nil,
                      folders: (0..<folders).map { .init(id: UUID(), name: "F\($0)", depth: 1) }, isCurrent: i == 0)
            }
        }
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(3), maxHeight: 520), 3 * space, "three Spaces fit")
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(2, folders: 2), maxHeight: 520), 2 * space + 2 * folder, "with one Space's folders open")
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(14), maxHeight: 2000), PinPopoverView.maxList, "no more than eight and a half rows")
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(2, folders: 3), maxHeight: 2000), 2 * space + 3 * folder,
                       "room for the Space with the most folders open (only one is open at a time)")
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(14), maxHeight: chrome + 200), 200, "a smaller room shows less")
        XCTAssertEqual(PinPopoverView.listHeight(for: spaces(14), maxHeight: 100), 2.5 * space, "and never under two and a half rows")
    }

    /// Pin to lists every Space with its folders, depth first (a subfolder right under its folder, one step deeper); the page's Space
    /// opens its folders at first.
    func testPinToListsEachSpacesFoldersAndSubfolders() throws {
        let store = TabStore()
        let home = store.spaces[0]
        let reading = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        store.createFolder(named: "Birds", in: home.id, parentID: reading.id)
        store.createFolder(named: "Recipes", in: home.id)
        let other = try XCTUnwrap(store.addSpace(named: "Weekend", in: home.profileID))
        let targets = PinPopoverView.targets(in: store, current: home.id)
        XCTAssertEqual(targets.map(\.name), [home.name, "Weekend"])
        XCTAssertEqual(targets[0].folders.map(\.name), ["Reading", "Birds", "Recipes"])
        XCTAssertEqual(targets[0].folders.map(\.depth), [1, 2, 1])
        XCTAssertTrue(targets[0].isCurrent)
        XCTAssertEqual(targets[1].id, other.id)
        XCTAssertTrue(targets[1].folders.isEmpty)
        XCTAssertNil(targets[0].profile, "one Profile: no Profile headings")
    }

    /// A sleeping pin is never landed on: not as a neighbour, not as the Space's last used page, not when a window is restored.
    func testASleepingPinIsNotAPageToLandOn() throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let a = try XCTUnwrap(env.store.addTab(url: URL(string: "https://a.example/"), in: home.id))
        let b = try XCTUnwrap(env.store.addTab(url: URL(string: "https://b.example/"), in: home.id))
        for node in [a, b] { XCTAssertTrue(env.store.move(node.id, to: Placement(section: .pinned, spaceID: home.id, parentID: nil, index: nil))) }
        env.store.setSnooze(b.id, until: Date().addingTimeInterval(3600))
        env.store.touch(b.id)                                    // the newest, but asleep
        XCTAssertFalse(env.store.orderedPages(in: home.id).contains { $0.id == b.id })
        XCTAssertNotEqual(WindowState.lastActive(env.store, home.id), b.id)
        let activity = NSUserActivity(activityType: "test")
        activity.userInfo = ["space": home.id.uuidString, "node": b.id.uuidString]
        XCTAssertNotEqual(WindowState.restored(from: activity, store: env.store).activeNodeID, b.id, "a window is not restored onto it")
        env.store.setSnooze(b.id, until: Date().addingTimeInterval(-1))       // due: back among the pins
        XCTAssertTrue(env.store.orderedPages(in: home.id).contains { $0.id == b.id })
    }

    /// Remind me from the sidebar (or a snooze from the desktop) on the pin on screen: it sleeps, and the window moves on.
    func testSnoozingThePinOnScreenMovesTheWindowOn() async throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let keep = try XCTUnwrap(env.store.addTab(url: URL(string: "https://keep.example/"), in: home.id))
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://later.example/"), in: home.id))
        XCTAssertTrue(env.store.move(page.id, to: Placement(section: .pinned, spaceID: home.id, parentID: nil, index: nil)))
        let state = WindowState(spaceID: home.id, activeNodeID: page.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        env.store.setSnooze(page.id, until: Date().addingTimeInterval(3600))
        for _ in 0..<10 where state.activeNodeID == page.id { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(state.activeNodeID, keep.id)
    }

    /// Empty tabs from earlier versions (no address) are dropped: there is no new-tab page any more. Pins and real tabs stay.
    func testEmptyTabsFromEarlierVersionsAreDropped() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let blank = try XCTUnwrap(store.addTab(url: nil, in: space.id))
        let page = try XCTUnwrap(store.addTab(url: URL(string: "https://keep.example/"), in: space.id))
        store.removeBlankTabs()
        XCTAssertNil(store.node(blank.id))
        XCTAssertNotNil(store.node(page.id))
    }

    /// The same page pinned to the same place twice is one pin (Remind me then snoozes that one); another folder gets its own.
    func testPinningThePageAgainDoesNotDuplicateIt() async throws {
        let env = makeEnvironment()
        let home = env.store.spaces[0]
        let page = try XCTUnwrap(env.store.addTab(url: URL(string: "https://once.example/"), title: "Once", in: home.id))
        let window = BrowserViewController(environment: env, state: WindowState(spaceID: home.id, activeNodeID: page.id))
        window.loadViewIfNeeded()
        let first = try XCTUnwrap(window.pin(page.id, as: PinChoice(spaceID: home.id, folderID: nil, until: nil)))
        let again = try XCTUnwrap(window.pin(page.id, as: PinChoice(spaceID: home.id, folderID: nil, until: Date().addingTimeInterval(3600))))
        XCTAssertEqual(again, first, "the pin already there")
        XCTAssertNotNil(env.store.node(first)?.snoozeUntil, "snoozed by the second Pin to")
        XCTAssertEqual(env.store.nodes.filter { $0.section == .pinned && $0.savedURL?.host == "once.example" }.count, 1)
        let folder = try XCTUnwrap(env.store.createFolder(named: "Later", in: home.id))
        let inFolder = try XCTUnwrap(window.pin(page.id, as: PinChoice(spaceID: home.id, folderID: folder.id, until: nil)))
        XCTAssertNotEqual(inFolder, first, "a pin in another place is its own")
    }
}
