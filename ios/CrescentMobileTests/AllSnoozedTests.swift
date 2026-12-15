import XCTest
@testable import Crescent

/// The list of everything snoozed, across every Space and Profile (docs/plans/all-snoozed-list.md): what is in it, in what order, and that a pin leaves it the moment
/// it wakes, comes due or is unpinned.
@MainActor
final class AllSnoozedTests: XCTestCase {
    private let now = Date(timeIntervalSince1970: 1_800_000_000)
    private func url(_ n: String) -> URL { URL(string: "https://\(n).example/")! }

    private func twoProfiles() -> (store: TabStore, home: Space, work: Space) {
        let store = TabStore()
        let home = store.spaces[0]
        let profile = store.addProfile(named: "Work")
        return (store, home, store.spaces(in: profile.id)[0])
    }

    func testItHoldsTheSleepingPinsOfEveryProfileSoonestFirst() throws {
        let (store, home, work) = twoProfiles()
        let late = try XCTUnwrap(store.addPin(url: url("late"), title: "Late", in: home.id))
        let soon = try XCTUnwrap(store.addPin(url: url("soon"), title: "Soon", in: work.id))
        let middle = try XCTUnwrap(store.addPin(url: url("middle"), title: "Middle", in: home.id))
        store.setSnooze(late.id, until: now.addingTimeInterval(3 * 86_400))
        store.setSnooze(soon.id, until: now.addingTimeInterval(3600))
        store.setSnooze(middle.id, until: now.addingTimeInterval(86_400))
        XCTAssertEqual(store.allSnoozed(now: now).map(\.title), ["Soon", "Middle", "Late"], "one list, two Profiles, the soonest first")
        XCTAssertEqual(store.snoozed(in: home.id, now: now).map(\.title), ["Middle", "Late"], "a Space's own list is unchanged")
    }

    func testPinsInFoldersAreInItAndTiesGoByTitleThenId() throws {
        let (store, home, _) = twoProfiles()
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let inside = try XCTUnwrap(store.addPin(url: url("in"), title: "Banana", in: home.id, parentID: folder.id))
        let outside = try XCTUnwrap(store.addPin(url: url("out"), title: "apple", in: home.id))
        let same = now.addingTimeInterval(7200)
        store.setSnooze(inside.id, until: same)
        store.setSnooze(outside.id, until: same)
        XCTAssertEqual(store.allSnoozed(now: now).map(\.title), ["apple", "Banana"], "the same minute: by title without case")
    }

    func testPinsAlikeInTimeAndTitleComeOutInIdOrder() throws {
        let (store, home, _) = twoProfiles()
        let at = now.addingTimeInterval(5400)
        var ids: [UUID] = []
        for n in 0..<6 {          // six, so an order that was only the order they were made in would almost never be the id order
            let pin = try XCTUnwrap(store.addPin(url: url("same\(n)"), title: "Same", in: home.id))
            store.setSnooze(pin.id, until: at)
            ids.append(pin.id)
        }
        XCTAssertEqual(store.allSnoozed(now: now).map(\.id), ids.sorted { $0.uuidString < $1.uuidString }, "the same time and title: by id, so the order never changes between redraws")
    }

    func testADuePinAnAwakePinAndATabAreNotInIt() throws {
        let (store, home, _) = twoProfiles()
        let due = try XCTUnwrap(store.addPin(url: url("due"), title: "Due", in: home.id))
        let awake = try XCTUnwrap(store.addPin(url: url("awake"), title: "Awake", in: home.id))
        let asleep = try XCTUnwrap(store.addPin(url: url("asleep"), title: "Asleep", in: home.id))
        let tab = try XCTUnwrap(store.addTab(url: url("tab"), in: home.id))
        store.setSnooze(due.id, until: now.addingTimeInterval(-60))
        store.setSnooze(asleep.id, until: now.addingTimeInterval(60))
        store.setSnooze(tab.id, until: now.addingTimeInterval(60))          // a tab has nowhere to come back to: no snooze
        _ = awake
        XCTAssertEqual(store.allSnoozed(now: now).map(\.title), ["Asleep"])
        XCTAssertEqual(store.allSnoozed(now: now.addingTimeInterval(120)).map(\.title), [], "when it wakes it leaves the list")
    }

    func testWakingOrUnpinningTakesAPinOutOfIt() throws {
        let (store, home, work) = twoProfiles()
        let a = try XCTUnwrap(store.addPin(url: url("a"), title: "A", in: home.id))
        let b = try XCTUnwrap(store.addPin(url: url("b"), title: "B", in: work.id))
        store.setSnooze(a.id, until: now.addingTimeInterval(600))
        store.setSnooze(b.id, until: now.addingTimeInterval(900))
        store.setSnooze(a.id, until: nil)
        XCTAssertEqual(store.allSnoozed(now: now).map(\.title), ["B"], "woken")
        store.unpin(b.id)
        XCTAssertEqual(store.allSnoozed(now: now).map(\.title), [], "unpinned")
    }

    func testItIsTheSpacesListsTogether() throws {
        let (store, home, work) = twoProfiles()
        let extra = try XCTUnwrap(store.addSpace(named: "Weekend", in: home.profileID))
        let spaces: [Space] = [home, work, extra]
        for (n, space) in spaces.enumerated() {
            for k in 0..<3 {
                let pin = try XCTUnwrap(store.addPin(url: url("p\(n)\(k)"), title: "Pin \(n)\(k)", in: space.id))
                let hours: Double = Double((k * 7 + n * 3) % 11 + 1)
                store.setSnooze(pin.id, until: now.addingTimeInterval(hours * 3600))
            }
        }
        var together: [Node] = []
        for space in spaces { together += store.snoozed(in: space.id, now: now) }
        let all = store.allSnoozed(now: now)
        XCTAssertEqual(Set(all.map(\.id)), Set(together.map(\.id)))
        XCTAssertEqual(all.count, 9)
        let times: [Date] = all.compactMap(\.snoozeUntil)
        XCTAssertEqual(times, times.sorted(), "in order")
    }
}
