import XCTest
@testable import Crescent

/// Settings › Clear Browsing Data (owner, 2026-11-27): each Space shows what it holds, and a Space's closed tabs can be cleared on their own.
@MainActor
final class ClearDataTests: XCTestCase {
    func testASpaceKnowsWhatItHolds() throws {
        let env = makeEnvironment()
        let store = env.store
        let home = store.spaces[0]
        let other = try XCTUnwrap(store.addSpace(named: "Other", in: store.profiles[0].id))
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: home.id))
        _ = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: home.id))
        let pin = try XCTUnwrap(store.addTab(url: URL(string: "https://c.example/"), in: home.id))
        store.pin(pin.id)
        _ = try XCTUnwrap(store.addTab(url: URL(string: "https://d.example/"), in: other.id))
        store.close(a.id)                                                                      // into the Archive
        let secret = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://secret.example/"), profileID: home.profileID))
        XCTAssertNotNil(store.node(secret.id))

        XCTAssertEqual(store.openTabCount(in: home.id), 1, "one is left of the two (and the pin is not a Today tab)")
        XCTAssertEqual(store.pinCount(in: home.id), 1)
        XCTAssertEqual(store.closedTabCount(in: home.id), 1)
        XCTAssertEqual(store.openTabCount(in: other.id), 1)
        XCTAssertEqual(store.closedTabCount(in: other.id), 0)
        XCTAssertEqual(store.privateTabCount(in: home.profileID), 1)
    }

    func testClearingOneSpacesClosedTabsLeavesTheRest() throws {
        let env = makeEnvironment()
        let store = env.store
        let home = store.spaces[0]
        let other = try XCTUnwrap(store.addSpace(named: "Other", in: store.profiles[0].id))
        for (space, host) in [(home, "a"), (other, "b"), (other, "c")] {
            let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://\(host).example/"), in: space.id))
            store.close(tab.id)
        }
        XCTAssertEqual(store.archive.count, 3)
        var announced = 0
        store.onChange = { _ in announced += 1 }
        store.clearArchive(spaceIDs: [other.id])
        XCTAssertEqual(store.closedTabCount(in: other.id), 0)
        XCTAssertEqual(store.closedTabCount(in: home.id), 1, "another Space keeps its closed tabs")
        XCTAssertEqual(announced, 1)
        store.clearArchive(profileIDs: [home.profileID])
        XCTAssertTrue(store.archive.isEmpty, "a Profile's clears every one of its Spaces")
    }

    func testTheSitesWithDataOfAFreshProfileAreNone() async throws {
        let env = makeEnvironment()
        let count = await env.engine.profileStores.siteCount(profileID: env.store.profiles[0].id)
        XCTAssertEqual(count, 0)
    }

    // MARK: Review fixes

    private func picture(in env: AppEnvironment, for id: UUID) throws -> URL {
        let directory = try XCTUnwrap(env.snapshots.directoryForTests)
        let file = directory.appendingPathComponent("\(id.uuidString).jpg")
        try UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!.write(to: file)
        return file
    }

    /// Clearing a Profile closes its private tabs and lets go of its private cookies, even while another Profile still has private tabs open.
    func testClearingAProfileEndsItsPrivateCookiesWhileAnotherProfilesPrivateTabsStayOpen() async throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let home = store.profiles[0].id
        let workTab = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://work.example/")!, profileID: work.id))
        let homeTab = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://home.example/")!, profileID: home))
        _ = env.engine.session(for: workTab.id); _ = env.engine.session(for: homeTab.id)
        let before = env.engine.profileStores.privateStore(for: work.id)
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 2)

        await env.clearBrowsingData(profileIDs: [work.id])
        XCTAssertNil(store.node(workTab.id), "its private tab is closed")
        XCTAssertNotNil(store.node(homeTab.id), "the other Profile's stays")
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 1)
        XCTAssertFalse(env.engine.profileStores.privateStore(for: work.id) === before, "the next private tab in Work starts from nothing")
    }

    /// A picture file is deleted on a background queue: waits for it to go.
    private func goes(_ file: URL, timeout: TimeInterval = 3) async throws -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while FileManager.default.fileExists(atPath: file.path), Date() < deadline { try await Task.sleep(for: .milliseconds(50)) }
        return !FileManager.default.fileExists(atPath: file.path)
    }

    /// Clearing one Profile leaves another's pictures and the zoom levels; clearing every Profile clears the zoom too.
    func testClearingOneProfileLeavesTheOthersPicturesAndTheZoom() async throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let workSpace = try XCTUnwrap(store.addSpace(named: "Office", in: work.id))
        let workTab = try XCTUnwrap(store.addTab(url: URL(string: "https://work.example/"), in: workSpace.id))
        let homeTab = try XCTUnwrap(store.addTab(url: URL(string: "https://home.example/"), in: store.spaces[0].id))
        let workPicture = try picture(in: env, for: workTab.id), homePicture = try picture(in: env, for: homeTab.id)
        SiteZoom.shared.set(1.5, for: "zoomed.example")
        defer { SiteZoom.shared.removeAll() }

        await env.clearBrowsingData(profileIDs: [work.id])
        let workGone = try await goes(workPicture)
        XCTAssertTrue(workGone, "the cleared Profile's picture goes")
        XCTAssertTrue(FileManager.default.fileExists(atPath: homePicture.path), "another Profile's stays")
        XCTAssertEqual(SiteZoom.shared.zoom(for: "zoomed.example"), 1.5, "zoom levels are not kept per Profile: kept unless every Profile is cleared")
        XCTAssertNotNil(store.node(workTab.id), "open tabs stay open")

        await env.clearBrowsingData(profileIDs: store.profiles.map(\.id))
        let homeGone = try await goes(homePicture)
        XCTAssertTrue(homeGone)
        XCTAssertEqual(SiteZoom.shared.zoom(for: "zoomed.example"), 1, "every Profile cleared: the zoom levels go too")
    }

    func testAProfileThatIsGoneIsNotMadeAgain() async throws {
        let env = makeEnvironment()
        let before = env.engine.profileStores.cachedCount
        await env.clearBrowsingData(profileIDs: [UUID()])
        XCTAssertEqual(env.engine.profileStores.cachedCount, before, "no website data store was made for it")
    }

    func testTheWordsSayWhatWillBeClearedEvenForAProfileWithNoSpaces() throws {
        let store = makeEnvironment().store
        let empty = store.addProfile(named: "Empty")
        for space in store.spaces(in: empty.id) { _ = store.deleteSpace(space.id) }
        let message = ClearDataView.message(for: .profiles([empty.id]), store: store)
        XCTAssertTrue(message.contains("Empty"), message)
        XCTAssertFalse(message.contains("for ,"), message)
        XCTAssertEqual(ClearDataView.title(for: .profiles([empty.id]), store: store), "Clear all browsing data for Empty?")
        let everyone = ClearDataView.message(for: .profiles(store.profiles.map(\.id)), store: store)
        XCTAssertTrue(everyone.contains("zoom levels"), "clearing every Profile says it clears the zoom too")
        XCTAssertFalse(message.contains("zoom"), "one Profile does not")
        let a = UUID(), b = UUID()
        XCTAssertNotEqual(ClearDataView.Pending.closedTabs(space: a).id, ClearDataView.Pending.closedTabs(space: b).id)
        XCTAssertNotEqual(ClearDataView.Pending.profiles([a, b]).id, ClearDataView.Pending.profiles([b]).id)
    }

    /// Clear Browsing Data is reachable while private browsing is locked: its words do not say how many private tabs a Profile has.
    func testTheConfirmationDoesNotCountPrivateTabsWhileTheyAreLocked() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        _ = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: work.id))
        let open = ClearDataView.message(for: .profiles([work.id]), store: store)
        XCTAssertTrue(open.contains("1 private tab"), open)
        let locked = ClearDataView.message(for: .profiles([work.id]), store: store, privateLocked: true)
        XCTAssertFalse(locked.contains("1 private tab"), locked)
        XCTAssertTrue(locked.contains("their private tabs"), "it still says they are closed")
    }
}
