// Copyright 2026 Crescent Authors. MIT License.
import UIKit
import XCTest
@testable import Crescent

@MainActor
final class CardPlacementTests: XCTestCase {
    private let saved = URL(string: "https://example.com/saved")!
    private let current = URL(string: "https://example.com/current")!
    private let now = Date(timeIntervalSince1970: 1_800_000_000)

    func testPinChoiceFilesTheHeldTabInAFolderWithOneSnoozedPublication() throws {
        let store = TabStore()
        let home = try XCTUnwrap(store.spaces.first)
        let destination = try XCTUnwrap(store.addSpace(named: "Reading", in: home.profileID))
        let folder = try XCTUnwrap(store.createFolder(named: "Folder", in: destination.id))
        let page = try XCTUnwrap(store.addTab(url: saved, in: home.id))
        let until = now.addingTimeInterval(3600)
        var changes: [ChangeRecord] = []
        store.onChange = { change in
            changes.append(change)
            XCTAssertEqual(store.node(page.id)?.snoozeUntil, until)
        }
        let choice = PinChoice(spaceID: destination.id, folderID: folder.id, until: until)
        XCTAssertEqual(store.organize(CardSource(page), action: .pin(choice), keepSwitcherCard: true, now: now), .applied)
        XCTAssertEqual(changes.map(\.extensionPinnedChanges), [[page.id]])
        let moved = try XCTUnwrap(store.children(of: folder.id).first)
        XCTAssertEqual(moved.id, page.id)
        XCTAssertTrue(moved.keepsPlacedCard == true)
        XCTAssertEqual(store.nodes.filter(\.isPage).count, 1)
        XCTAssertTrue(store.archive.isEmpty)
    }

    func testFavoriteUnpinsToTheExplicitSpaceAndOnlyKeepsTheLiveAddress() throws {
        let store = TabStore()
        let first = try XCTUnwrap(store.spaces.first)
        let chosen = try XCTUnwrap(store.addSpace(named: first.name, in: first.profileID))
        let pin = try XCTUnwrap(store.addPin(url: saved, title: "Saved", in: first.id))
        store.setFavorite(pin.id, true)
        store.recordNavigation(pin.id, url: current, title: "Current")
        let favorite = try XCTUnwrap(store.node(pin.id))
        var notifications: [[UUID]] = []
        store.onChange = { notifications.append($0.extensionPinnedChanges) }
        XCTAssertEqual(store.organize(CardSource(favorite), action: .unpin(chosen.id), keepSwitcherCard: true), .applied)
        XCTAssertEqual(notifications, [[pin.id]])
        let moved = try XCTUnwrap(store.today(in: chosen.id).first)
        XCTAssertEqual(moved.id, pin.id)
        XCTAssertEqual(moved.url, current)
        XCTAssertNil(moved.savedURL)
        XCTAssertNil(moved.savedTitle)
        XCTAssertTrue(store.today(in: first.id).isEmpty)
    }

    func testRefusalsLeaveTheModelAndArchiveUntouched() throws {
        let store = TabStore()
        let origin = try XCTUnwrap(store.spaces.first)
        let same = try XCTUnwrap(store.addSpace(named: "Reading", in: origin.profileID))
        let blank = try XCTUnwrap(store.addTab(url: nil, in: origin.id))
        let privateTab = try XCTUnwrap(store.addPrivateTab(url: saved, profileID: origin.profileID))
        let page = try XCTUnwrap(store.addTab(url: current, in: origin.id))
        let split = try XCTUnwrap(store.makeSplit([blank.id, page.id]))
        let livePane = try XCTUnwrap(store.node(page.id))
        let independent = try XCTUnwrap(store.addTab(url: nil, in: origin.id))
        let token = CardSource(independent)
        let revision = store.revision
        func apply(_ source: CardSource, _ action: PageOrganization, elsewhere: Set<UUID> = []) -> CardPlacementResult {
            store.organize(source, action: action, keepSwitcherCard: true, shownElsewhere: elsewhere, now: now)
        }
        let pin = PageOrganization.pin(PinChoice(spaceID: same.id, folderID: nil, until: nil))
        XCTAssertEqual(apply(CardSource(privateTab), pin), .refused(.privatePage))
        XCTAssertEqual(apply(CardSource(livePane), pin), .refused(.split))
        XCTAssertEqual(apply(token, pin), .refused(.missingAddress))
        XCTAssertEqual(apply(token, .move(UUID())), .refused(.missingSpace))
        XCTAssertEqual(apply(token, .move(same.id), elsewhere: [token.id]), .refused(.anotherWindow))
        XCTAssertEqual(apply(token, .move(origin.id)), .unchanged)
        XCTAssertEqual(apply(token, .pin(.init(spaceID: same.id, folderID: nil, until: now))), .refused(.invalidDate))
        XCTAssertEqual(store.revision, revision)
        XCTAssertNotNil(store.node(split.id))
        XCTAssertEqual(apply(token, .move(same.id)), .applied)
        XCTAssertEqual(apply(token, .move(origin.id)), .refused(.changed))
        XCTAssertEqual(store.node(token.id)?.spaceID, same.id)
        XCTAssertTrue(store.archive.isEmpty)
    }

    func testPinChoiceRechecksNavigationFolderAndWebAddressAtSelection() throws {
        let store = TabStore()
        let space = try XCTUnwrap(store.spaces.first)
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let page = try XCTUnwrap(store.addTab(url: current, in: space.id))
        let action = PageOrganization.pin(.init(spaceID: space.id, folderID: folder.id, until: nil))
        store.recordNavigation(page.id, url: saved, title: nil)
        XCTAssertEqual(store.organize(CardSource(page), action: action, keepSwitcherCard: true), .refused(.changed))
        store.remove(folder.id)
        let changed = try XCTUnwrap(store.node(page.id))
        XCTAssertEqual(store.organize(CardSource(changed), action: action, keepSwitcherCard: true), .refused(.missingSpace))
        let file = URL(fileURLWithPath: "/example.html")
        store.recordNavigation(page.id, url: file, title: nil)
        let local = try XCTUnwrap(store.node(page.id))
        let pin = PageOrganization.pin(.init(spaceID: space.id, folderID: nil, until: nil))
        XCTAssertEqual(store.organize(CardSource(local), action: pin, keepSwitcherCard: true), .refused(.missingAddress))
        let legacy = try XCTUnwrap(store.addPin(url: file, in: space.id, origin: .share))
        XCTAssertEqual(store.organize(CardSource(legacy), action: .remind(Date().addingTimeInterval(3600)),
                                      keepSwitcherCard: true), .refused(.missingAddress))
    }

    func testCredentialAddressesCannotBePinnedOrPublished() throws {
        let env = makeEnvironment()
        let store = env.store
        let space = try XCTUnwrap(store.spaces.first)
        let privateURL = URL(string: "https://reader:sample@example.org/report")!
        let page = try XCTUnwrap(store.addTab(url: privateURL, in: space.id))
        let before = store.revision
        XCTAssertEqual(store.organize(CardSource(page), action: .pin(.init(spaceID: space.id, folderID: nil, until: nil)), keepSwitcherCard: true), .refused(.credentialAddress))
        XCTAssertEqual(store.organize(CardSource(page), action: .pin(.init(spaceID: space.id, folderID: nil, until: now.addingTimeInterval(3600))), keepSwitcherCard: true, now: now),
                       .refused(.credentialAddress))
        store.togglePin(page.id)
        let state = WindowState(spaceID: space.id)
        state.startsFresh = true
        let controller = BrowserViewController(environment: env, state: state)
        controller.loadViewIfNeeded()
        XCTAssertNil(controller.pin(page.id, as: PinChoice(spaceID: space.id, folderID: nil, until: nil)))
        XCTAssertEqual(store.node(page.id)?.section, .today)
        XCTAssertEqual(store.revision, before)

        let legacyPin = try XCTUnwrap(store.addPin(url: privateURL, in: space.id, origin: .share))
        store.recordNavigation(legacyPin.id, url: current, title: "Live page")
        let legacy = try XCTUnwrap(store.node(legacyPin.id))
        XCTAssertEqual(store.organizationRefusal(CardSource(legacy), action: .remind(now.addingTimeInterval(3600)), now: now),
                       .credentialAddress)
        var map = SyncIDMap()
        let projection = store.syncedProjection(map: &map)
        let id = map.sync(for: legacyPin.id)
        XCTAssertNil(projection.tree.entities[id])
        XCTAssertTrue(projection.retained.contains(id))
    }

    func testUnloadedPlacementKeepsItsCardAndPictureUntilClosed() throws {
        let env = makeEnvironment()
        let store = env.store
        let space = try XCTUnwrap(store.spaces.first)
        let destination = try XCTUnwrap(store.addSpace(named: "Reading", in: space.profileID))
        let page = try XCTUnwrap(store.addTab(url: current, in: space.id))
        let state = WindowState(spaceID: space.id)
        state.startsFresh = true
        let controller = BrowserViewController(environment: env, state: state)
        let directory = try XCTUnwrap(env.snapshots.directoryForTests)
        let image = UIGraphicsImageRenderer(size: CGSize(width: 24, height: 24)).image {
            UIColor.systemOrange.setFill()
            $0.fill(CGRect(x: 0, y: 0, width: 24, height: 24))
        }
        let thumbnail = try XCTUnwrap(image.jpegData(compressionQuality: 1))
        let file = directory.appendingPathComponent(page.id.uuidString + ".jpg")
        try thumbnail.write(to: file)
        controller.loadViewIfNeeded()
        XCTAssertNil(env.engine.existingSession(for: page.id))
        XCTAssertEqual(store.organize(CardSource(page), action: .pin(.init(spaceID: space.id, folderID: nil, until: nil)), keepSwitcherCard: true), .applied)
        XCTAssertTrue(env.pagesWithCards().contains(page.id))
        XCTAssertTrue(controller.openPins().contains { $0.id == page.id })
        let pin = try XCTUnwrap(store.node(page.id))
        XCTAssertEqual(store.organize(CardSource(pin), action: .move(destination.id), keepSwitcherCard: true), .applied)
        XCTAssertEqual(controller.openPins().first { $0.id == page.id }?.spaceID, destination.id)
        XCTAssertTrue(env.pagesWithCards().contains(page.id))
        XCTAssertTrue(FileManager.default.fileExists(atPath: file.path))
        XCTAssertNotNil(env.snapshots.image(for: page.id))
        controller.closeOpenPin(page.id)
        XCTAssertNil(env.snapshots.image(for: page.id))
        XCTAssertFalse(controller.openPins().contains { $0.id == page.id })
        XCTAssertFalse(env.pagesWithCards().contains(page.id))
        XCTAssertEqual(store.node(page.id)?.section, .pinned)
    }

    func testMovingAPinAcrossProfilesKeepsCardAndDeadlineAndDropsItsOldPictureAndSession() throws {
        let env = makeEnvironment()
        let store = env.store
        let home = try XCTUnwrap(store.spaces.first)
        let work = store.addProfile(named: "Work")
        let destination = try XCTUnwrap(store.spaces(in: work.id).first)
        let pin = try XCTUnwrap(store.addPin(url: saved, in: home.id))
        let session = try XCTUnwrap(env.engine.session(for: pin.id))
        store.recordNavigation(pin.id, url: current, title: "Current")
        let until = Date(timeIntervalSinceNow: 86400)
        store.setSnooze(pin.id, until: until)
        let source = try XCTUnwrap(store.node(pin.id))
        let file = try XCTUnwrap(env.snapshots.directoryForTests).appendingPathComponent(pin.id.uuidString + ".jpg")
        try Data([1]).write(to: file)
        let menu = PageOrganizationMenu(node: source, store: store, shownElsewhere: [], displayedSpace: home.id,
                                       choosePin: {}) { action in
            store.organize(CardSource(source), action: action, keepSwitcherCard: true)
        }
        let move = try XCTUnwrap(menu.move)
        XCTAssertEqual(move.choices?.map(\.title), ["\(destination.name) · Work"])
        let row = try XCTUnwrap(move.choices?.first)
        guard case .run(let run) = row.kind else { return XCTFail("Expected an actionable Space") }
        run()
        let moved = try XCTUnwrap(store.node(pin.id))
        XCTAssertEqual(moved.spaceID, destination.id)
        XCTAssertEqual(moved.profileID, work.id)
        XCTAssertEqual(moved.snoozeUntil, source.snoozeUntil)
        XCTAssertEqual(moved.savedURL, saved)
        XCTAssertEqual(moved.keepsPlacedCard, true)
        XCTAssertFalse(FileManager.default.fileExists(atPath: file.path))
        XCTAssertNil(env.engine.existingSession(for: pin.id))
        XCTAssertFalse(env.engine.session(for: pin.id) === session)
    }
}
