// Copyright 2026 Crescent Authors. MIT License.
import XCTest
@testable import Crescent

@MainActor
final class CardSnoozeTests: XCTestCase {
    private let url = URL(string: "https://example.com/article")!
    private let now = Date(timeIntervalSince1970: 1_800_000_000)
    private var tomorrow: Date { Snooze.morning(in: 1, from: now) }

    func testSnoozeModeStartsOnTomorrowAndNeverOffersOff() {
        let mode = PinPopoverView.Mode.snooze
        XCTAssertFalse(mode.showsOff)
        XCTAssertEqual(Snooze.presets(now: now).first { $0.id == mode.initialPreset }?.until, tomorrow)
        XCTAssertTrue(PinPopoverView.Mode.pin.showsOff)
        XCTAssertFalse(Snooze.presets(now: now).contains { $0.id == PinPopoverView.Mode.pin.initialPreset })
    }

    func testSnoozingTodayCreatesTheSamePinWithOnePublication() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let target = try XCTUnwrap(store.addSpace(named: "Later", in: home.profileID))
        let page = try XCTUnwrap(store.addTab(url: url, in: home.id))
        let source = CardSource(page)
        var changes: [ChangeRecord] = []
        store.onChange = { changes.append($0) }
        func pinAction(until: Date) -> PageOrganization { .pin(.init(spaceID: target.id, until: until)) }
        XCTAssertEqual(store.organizationRefusal(source, action: pinAction(until: now.addingTimeInterval(-60)), now: now), .invalidDate)
        XCTAssertNil(store.organizationRefusal(source, action: pinAction(until: tomorrow), now: now))
        XCTAssertEqual(store.organize(source, action: pinAction(until: tomorrow), keepSwitcherCard: true, now: now), .applied)
        XCTAssertEqual(changes.count, 1)
        XCTAssertTrue(store.today(in: home.id).isEmpty)
        let pin = try XCTUnwrap(store.snoozed(in: target.id, now: now).first)
        XCTAssertEqual(pin.id, page.id)
        XCTAssertEqual(pin.savedURL, url)
        XCTAssertEqual(pin.snoozeUntil, tomorrow)
        XCTAssertEqual(pin.keepsPlacedCard, true)
    }

    func testSnoozingPinInItsOwnSpaceKeepsItsFolderAndOrder() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let page = try XCTUnwrap(store.addPin(url: url, in: home.id, parentID: folder.id))
        _ = store.addPin(url: URL(string: "https://example.com/second")!, in: home.id, parentID: folder.id)
        let order = store.children(of: folder.id).map(\.id)
        var changes: [ChangeRecord] = []
        store.onChange = { changes.append($0) }
        let action = PageOrganization.snooze(.init(spaceID: home.id, until: tomorrow))
        XCTAssertEqual(store.organize(CardSource(page), action: action, keepSwitcherCard: true, now: now), .applied)
        XCTAssertEqual(store.children(of: folder.id).map(\.id), order)
        XCTAssertEqual(store.node(page.id)?.snoozeUntil, tomorrow)
        XCTAssertEqual(store.node(page.id)?.keepsPlacedCard, true)
        XCTAssertEqual(changes.map(\.kind), [.snooze])
    }

    func testMovingAndResnoozingPinAcrossProfilesPublishesBothTogether() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let work = store.addProfile(named: "Work")
        let target = try XCTUnwrap(store.spaces(in: work.id).first)
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: target.id))
        let page = try XCTUnwrap(store.addPin(url: url, in: home.id))
        store.setSnooze(page.id, until: tomorrow, now: now)
        let source = CardSource(try XCTUnwrap(store.node(page.id)))
        let newTime = now.addingTimeInterval(3600)
        var published: [Node] = []
        store.onChange = { _ in if let node = store.node(page.id) { published.append(node) } }
        defer { store.onChange = nil }
        let action = PageOrganization.snooze(.init(spaceID: target.id, folderID: folder.id, until: newTime))
        XCTAssertEqual(store.organize(source, action: action, keepSwitcherCard: true, now: now), .applied)
        let moved = try XCTUnwrap(published.first)
        XCTAssertEqual(published.count, 1)
        XCTAssertEqual(moved.spaceID, target.id)
        XCTAssertEqual(moved.profileID, work.id)
        XCTAssertEqual(moved.parentID, folder.id)
        XCTAssertEqual(moved.snoozeUntil, newTime)
        XCTAssertEqual(moved.savedURL, url)
        XCTAssertEqual(moved.keepsPlacedCard, true)
        XCTAssertEqual(store.organize(source, action: action, keepSwitcherCard: true, now: now), .refused(.changed))
    }

    func testSnoozingPinInAnotherSpaceOfTheSameProfileKeepsTheSavedPage() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let target = try XCTUnwrap(store.addSpace(named: "Later", in: home.profileID))
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let page = try XCTUnwrap(store.addPin(url: url, in: home.id, parentID: folder.id))
        let action = PageOrganization.snooze(.init(spaceID: target.id, until: tomorrow))
        XCTAssertEqual(store.organize(CardSource(page), action: action, keepSwitcherCard: true, now: now), .applied)
        XCTAssertTrue(store.children(of: folder.id).isEmpty)
        let pin = try XCTUnwrap(store.snoozed(in: target.id, now: now).first)
        XCTAssertEqual(pin.id, page.id)
        XCTAssertEqual(pin.profileID, home.profileID)
        XCTAssertEqual(pin.savedURL, url)
        XCTAssertNil(pin.parentID)
    }

    func testSnoozeRefusalsDoNotMoveThePin() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let target = try XCTUnwrap(store.addSpace(named: "Later", in: home.profileID))
        let pin = try XCTUnwrap(store.addPin(url: url, in: home.id))
        let source = CardSource(pin)
        func apply(_ source: CardSource, until: Date?, elsewhere: Set<UUID> = []) -> CardPlacementResult {
            store.organize(source, action: .snooze(.init(spaceID: target.id, until: until)),
                           keepSwitcherCard: true, shownElsewhere: elsewhere, now: now)
        }
        let revision = store.revision
        for date in [nil, now.addingTimeInterval(-60), now.addingTimeInterval(Snooze.maxAhead + 0.25)] {
            XCTAssertEqual(apply(source, until: date), .refused(.invalidDate))
        }
        XCTAssertEqual(apply(source, until: tomorrow, elsewhere: [source.id]), .refused(.anotherWindow))
        XCTAssertEqual(store.revision, revision)
        let credential = URL(string: "https://reader:sample@example.com/")!
        store.recordNavigation(pin.id, url: credential, title: nil)
        let navigated = try XCTUnwrap(store.node(pin.id))
        XCTAssertEqual(apply(source, until: tomorrow), .refused(.changed))
        XCTAssertEqual(apply(CardSource(navigated), until: tomorrow), .refused(.credentialAddress))
        let legacy = try XCTUnwrap(store.addPin(url: credential, in: home.id, origin: .share))
        XCTAssertEqual(apply(CardSource(legacy), until: tomorrow), .refused(.credentialAddress))
        XCTAssertEqual(store.node(pin.id)?.spaceID, home.id)
        XCTAssertNil(store.node(pin.id)?.snoozeUntil)
    }

    func testBothMenusOfferSnoozeOnTodayPinsAndSleepingPins() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        _ = store.addSpace(named: "Later", in: home.profileID)
        let today = try XCTUnwrap(store.addTab(url: url, in: home.id))
        let pin = try XCTUnwrap(store.addPin(url: url, in: home.id))
        let privateTab = try XCTUnwrap(store.addPrivateTab(url: url, profileID: home.profileID))
        var launches = 0
        func menu(_ node: Node, card: Bool) -> PageOrganizationMenu {
            PageOrganizationMenu(node: node, store: store, shownElsewhere: [], displayedSpace: home.id,
                                 choosePin: card ? {} : nil, chooseSnooze: { launches += 1 }) { _ in }
        }
        for card in [true, false] {
            XCTAssertEqual(menu(today, card: card).items.map(\.id), ["pin", "snooze", "moveToSpace"])
            XCTAssertEqual(menu(pin, card: card).items.map(\.id), ["pin", "remind", "snooze", "moveToSpace"])
            XCTAssertTrue(menu(privateTab, card: card).items.isEmpty)
            let snooze = try XCTUnwrap(menu(today, card: card).items.first { $0.id == "snooze" })
            guard case .run(let choose) = snooze.kind else { return XCTFail("Snooze must open the destination card") }
            choose()
        }
        XCTAssertEqual(launches, 2)
        store.setSnooze(pin.id, until: Date().addingTimeInterval(3600))
        let sleeping = try XCTUnwrap(store.node(pin.id))
        XCTAssertEqual(menu(sleeping, card: true).items.map(\.id), ["pin", "remind", "wake", "snooze", "moveToSpace"])
        store.setFavorite(pin.id, true)
        let favorite = try XCTUnwrap(store.node(pin.id))
        XCTAssertEqual(menu(favorite, card: true).items.map(\.id), ["unfavorite", "moveToSpace"])
        XCTAssertEqual(menu(favorite, card: false).items.map(\.id), ["moveToSpace"])
    }
}
