import XCTest
import WebKit
@testable import Crescent

/// Private tabs (owner, 2026-11-27): in memory only. Nothing of them is saved, synced to the computer, archived, heard by extensions or written to disk, their
/// website data is apart from every Profile's own and goes when the last one closes, and a page in one is never pinned or saved as a Snapshot.
@MainActor
final class PrivateTabsTests: XCTestCase {
    private func settle() async throws {
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }
    }

    func testAPrivateTabIsNeverSavedSyncedArchivedOrAnnounced() throws {
        let env = makeEnvironment()
        let store = env.store
        let space = store.spaces[0]
        var announced: [ChangeRecord] = []
        store.onChange = { announced.append($0) }
        let tab = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://secret.example/")!, profileID: space.profileID))
        store.recordNavigation(tab.id, url: URL(string: "https://secret.example/next"), title: "Secret")
        store.touch(tab.id)
        XCTAssertTrue(store.isPrivate(tab.id))
        XCTAssertEqual(store.node(tab.id)?.url?.absoluteString, "https://secret.example/next", "it is a page like any other to the window")
        XCTAssertTrue(announced.isEmpty, "no change of it is committed: nothing saves, syncs or tells the extensions")
        XCTAssertFalse(store.snapshot.nodes.contains { $0.id == tab.id }, "never in the saved model")
        let saved = try JSONEncoder().encode(store.snapshot)
        XCTAssertFalse(String(decoding: saved, as: UTF8.self).contains("secret.example"))
        var map = SyncIDMap()
        let projection = store.syncedProjection(map: &map)
        XCTAssertFalse(String(describing: projection.tree).contains("secret.example"), "never in what is synced to the computer")
        XCTAssertFalse(store.phoneTabs().contains { $0.id == tab.id }, "not one of the phone's tabs")
        XCTAssertFalse(store.captureIDs.contains(tab.id))
        XCTAssertTrue(store.close(tab.id))
        XCTAssertNil(store.node(tab.id))
        XCTAssertFalse(store.archive.contains { $0.id == tab.id }, "closing it does not put it in the Archive")
        XCTAssertTrue(announced.isEmpty)
    }

    func testAProfileThatGoesTakesItsPrivateTabs() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let tab = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://work.example/")!, profileID: work.id))
        let home = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://home.example/")!, profileID: store.profiles[0].id))
        XCTAssertTrue(store.deleteProfile(work.id))
        XCTAssertNil(store.node(tab.id))
        XCTAssertNotNil(store.node(home.id))
    }

    func testAPrivatePageUsesItsProfilesPrivateDataAndNoExtensionAndKeepsNothing() async throws {
        let env = makeEnvironment()
        let store = env.store
        let profile = store.spaces[0].profileID
        var hooked = 0
        env.engine.configurationHook = { _, _ in hooked += 1 }
        let tab = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: profile))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        XCTAssertTrue(session.isPrivate)
        let data = session.webView.configuration.websiteDataStore
        XCTAssertFalse(data.isPersistent, "in memory only")
        XCTAssertFalse(data === env.engine.profileStores.store(for: profile), "apart from the Profile's own cookies")
        XCTAssertEqual(hooked, 0, "no extension runs in a private tab")
        let other = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: profile))
        XCTAssertTrue(env.engine.session(for: other.id)?.webView.configuration.websiteDataStore === data, "a Profile's private tabs share their cookies")
        let normal = try XCTUnwrap(store.addTab(url: nil, in: store.spaces[0].id))
        _ = env.engine.session(for: normal.id)
        XCTAssertEqual(hooked, 1)
        // the last one closed: the private data store goes (a new private tab starts from nothing)
        store.close(tab.id); env.engine.discard(tab.id, keepState: false); env.engine.privateTabsChanged()
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 1, "one is still open")
        store.close(other.id); env.engine.privateTabsChanged()
        XCTAssertNil(env.engine.existingSession(for: other.id))
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 0)
        let again = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: profile))
        XCTAssertFalse(env.engine.session(for: again.id)?.webView.configuration.websiteDataStore === data)
    }

    func testANewTabInPrivateBrowsingIsPrivateAndClosingTheLastOneEndsIt() async throws {
        let env = makeEnvironment()
        let store = env.store
        let space = store.spaces[0]
        for tab in store.phoneTabs() { store.close(tab.id) }
        let normal = try XCTUnwrap(store.addTab(url: URL(string: "https://normal.example/"), in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: normal.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        state.isPrivate = true                       // the switcher's Private side
        let first = try XCTUnwrap(window.newTab(url: URL(string: "https://private.example/one")))
        let second = try XCTUnwrap(window.newTab(url: URL(string: "https://private.example/two")))
        try await settle()
        XCTAssertTrue(store.isPrivate(first) && store.isPrivate(second))
        XCTAssertEqual(store.phoneTabs().map(\.id), [normal.id], "the phone's tabs are as they were")
        XCTAssertEqual(state.activeNodeID, second)
        window.closeTab(second)
        try await settle()
        XCTAssertEqual(state.activeNodeID, first, "the next private tab")
        XCTAssertTrue(state.isPrivate)
        window.closeTab(first)
        try await settle()
        XCTAssertEqual(state.activeNodeID, normal.id, "the last one closed: back to the tab used last")
        XCTAssertFalse(state.isPrivate)
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 0, "and its website data is gone")
        XCTAssertFalse(state.activity().userInfo?.description.contains(first.uuidString) ?? true)
    }

    func testAPrivateTabIsNeverWrittenDownAsThePageToComeBackTo() throws {
        let env = makeEnvironment()
        let tab = try XCTUnwrap(env.store.addPrivateTab(url: nil, profileID: env.store.spaces[0].profileID))
        let state = WindowState(spaceID: env.store.spaces[0].id, activeNodeID: tab.id)
        state.isPrivate = true
        XCTAssertEqual(state.activity().userInfo?["node"] as? String, "")
    }

    /// The tabs button shows the two tabs used last behind the one on screen, most recent first, of the same kind.
    func testTheTabsBehindTheOneOnScreen() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        for tab in env.store.phoneTabs() { env.store.close(tab.id) }
        let a = try XCTUnwrap(env.store.addTab(url: nil, in: space.id)), b = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        let c = try XCTUnwrap(env.store.addTab(url: nil, in: space.id)), d = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        for (n, tab) in [a, b, c, d].enumerated() { env.store.touch(tab.id, at: Date(timeIntervalSinceNow: Double(n) * 10)) }
        let tabs = env.store.phoneTabs()
        XCTAssertEqual(BrowserViewController.tabsBehind(d.id, among: tabs).map(\.id), [c.id, b.id])
        XCTAssertEqual(BrowserViewController.tabsBehind(b.id, among: tabs).map(\.id), [d.id, c.id])
        XCTAssertEqual(BrowserViewController.tabsBehind(a.id, among: [a]).map(\.id), [])
    }

    func testTheSwitchersLayoutIsKept() {
        let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
        XCTAssertEqual(AppSettings(defaults: defaults).tabSwitcherLayout, .automatic, "the deck on a phone and the grid on a large window, unless chosen")
        AppSettings(defaults: defaults).tabSwitcherLayout = .grid
        XCTAssertEqual(AppSettings(defaults: defaults).tabSwitcherLayout, .grid)
    }
}

/// Review of #154: what else could learn of a private tab, or keep it.
@MainActor
final class PrivateTabsReviewTests: XCTestCase {
    private func settle() async throws {
        for _ in 0..<6 { try await Task.sleep(for: .milliseconds(50)) }
    }

    /// A private tab is never pinned, made a Favorite, moved into a Space or a split by the store itself (the UI's guards are not the only ones).
    func testTheStoreRefusesToKeepAPrivateTab() throws {
        let env = makeEnvironment()
        let store = env.store
        let space = store.spaces[0]
        var announced: [ChangeRecord] = []
        store.onChange = { announced.append($0) }
        let tab = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://secret.example/")!, profileID: space.profileID))
        let other = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://secret.example/2")!, profileID: space.profileID))
        store.togglePin(tab.id)
        store.setFavorite(tab.id, true)
        XCTAssertFalse(store.move(tab.id, to: Placement(section: .pinned, spaceID: space.id, parentID: nil, index: 0)))
        XCTAssertNil(store.makeSplit([tab.id, other.id]))
        XCTAssertTrue(announced.isEmpty, "nothing was committed, so nothing was saved, synced or told to the extensions")
        XCTAssertFalse(store.nodes.contains { $0.id == tab.id })
    }

    /// However private tabs go (closed, a tab opened only for a download, with their Profile), their pages go, and their website data once none is left.
    func testPrivateBrowsingEndsHoweverTheLastPrivateTabGoes() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let tab = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: work.id))
        let other = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: store.profiles[0].id))
        _ = env.engine.session(for: tab.id); _ = env.engine.session(for: other.id)
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 2)
        store.remove(other.id)                              // the download case: removed, not closed by a window
        XCTAssertNil(env.engine.existingSession(for: other.id), "its page goes with it")
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 1, "Personal's store went with its last private tab; Work's, with one still open, stays")
        XCTAssertTrue(store.deleteProfile(work.id))         // the last one goes with its Profile (deleted on the computer and synced)
        XCTAssertNil(env.engine.existingSession(for: tab.id))
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 0, "their website data is gone")
    }

    /// The window is in private browsing exactly while a private page is on screen, however another page got there.
    func testPrivateBrowsingDoesNotOutliveThePrivatePageOnScreen() async throws {
        let env = makeEnvironment()
        let store = env.store
        let space = store.spaces[0]
        let normal = try XCTUnwrap(store.addTab(url: URL(string: "https://normal.example/"), in: space.id))
        let state = WindowState(spaceID: space.id, activeNodeID: normal.id)
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        let secret = try XCTUnwrap(window.newTab(url: URL(string: "https://secret.example/"), isPrivate: true))
        try await settle()
        XCTAssertTrue(state.isPrivate)
        let other = try XCTUnwrap(store.addSpace(named: "Other", in: space.profileID))
        state.spaceID = other.id
        window.spaceChanged()                               // the iPad's column: another Space chosen
        try await settle()
        XCTAssertFalse(state.isPrivate, "a + now opens an ordinary tab")
        XCTAssertNotNil(store.node(secret))
    }
}

/// Private tabs are kept across the app being closed and the phone restarting (owner, 2026-11-27), as addresses only, and nowhere else.
@MainActor
final class PrivateTabsKeptTests: XCTestCase {
    private func file(_ directory: URL) -> PrivateTabsFile { PrivateTabsFile(url: directory.appendingPathComponent("private-tabs.json")) }

    func testPrivateTabsComeBackAfterTheAppIsClosed() throws {
        let directory = makeTempDirectory()
        let first = makeEnvironment(directory: directory)
        let profile = first.store.spaces[0].profileID
        let a = try XCTUnwrap(first.store.addPrivateTab(url: URL(string: "https://one.example/a")!, title: "One", profileID: profile))
        let b = try XCTUnwrap(first.store.addPrivateTab(url: URL(string: "https://two.example/b")!, profileID: profile))
        first.store.recordNavigation(b.id, url: URL(string: "https://two.example/b2"), title: "Two")
        _ = first.store.addPrivateTab(url: nil, profileID: profile)                                  // (no page yet: nothing to keep)
        first.persistNow()

        let second = makeEnvironment(directory: directory)                                            // the app opened again
        let store = second.store
        XCTAssertEqual(store.privateTabs.map(\.id), [a.id, b.id], "the private tabs are back, in order")
        XCTAssertEqual(store.privateTabs.map(\.url?.absoluteString), ["https://one.example/a", "https://two.example/b2"], "at the page they were on")
        XCTAssertEqual(store.privateTabs.map(\.title), ["One", "Two"])
        XCTAssertTrue(store.isPrivate(a.id) && store.isPrivate(b.id))
        XCTAssertFalse(store.nodes.contains { $0.id == a.id || $0.id == b.id }, "not among the saved tabs")
        XCTAssertTrue(store.archive.isEmpty)
        XCTAssertFalse(store.phoneTabs().contains { $0.id == a.id }, "not one of the phone's tabs")
        let session = try XCTUnwrap(second.engine.session(for: a.id))
        XCTAssertTrue(session.isPrivate)
        XCTAssertFalse(session.webView.configuration.websiteDataStore.isPersistent, "their website data is not kept: a site that was signed in asks again")
    }

    func testOnlyTheAddressAndTitleAreKeptAndNotInTheModelOrABackup() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        var announced: [ChangeRecord] = []
        env.store.onChange = { announced.append($0) }
        let tab = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://secret.example/page")!, title: "Secret", profileID: env.store.spaces[0].profileID))
        env.store.touch(tab.id)
        env.store.addPrivateTab(url: URL(string: "file:///private/var/secret.html"), profileID: env.store.spaces[0].profileID)          // (not on the web: not kept)
        env.persistNow()
        let kept = try Data(contentsOf: file(directory).url)
        let tabs = try XCTUnwrap(JSONSerialization.jsonObject(with: kept) as? [String: Any])["tabs"] as? [[String: Any]]
        XCTAssertEqual(tabs?.count, 1)
        XCTAssertEqual(Set(tabs?.first?.keys.map { $0 } ?? []), ["id", "profileID", "url", "title", "createdAt", "lastActiveAt"], "an address and a title, and nothing of the page")
        let model = try String(contentsOf: directory.appendingPathComponent("model.json"), encoding: .utf8)
        XCTAssertFalse(model.contains("secret.example"), "never in the model that is saved, synced or archived")
        XCTAssertTrue(announced.isEmpty, "nothing was announced to the sync or the extensions")
        XCTAssertEqual(try file(directory).url.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true, "not in a backup of the phone")
        var map = SyncIDMap()
        XCTAssertFalse(String(describing: env.store.syncedProjection(map: &map).tree).contains("secret.example"))
    }

    func testAClosedPrivateTabIsGoneFromWhatIsKeptAndWithNoneLeftSoIsTheFile() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let profile = env.store.spaces[0].profileID
        let a = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://one.example/")!, profileID: profile))
        let b = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://two.example/")!, profileID: profile))
        env.persistNow()
        XCTAssertEqual(file(directory).load()?.map(\.id), [a.id, b.id])
        env.store.close(a.id)
        env.persistNow()
        XCTAssertEqual(file(directory).load()?.map(\.id), [b.id])
        XCTAssertFalse(String(decoding: try Data(contentsOf: file(directory).url), as: UTF8.self).contains("one.example"), "the address is not left behind")
        env.store.close(b.id)
        env.persistNow()
        XCTAssertFalse(FileManager.default.fileExists(atPath: file(directory).url.path), "no private tab, no file")
        XCTAssertTrue(makeEnvironment(directory: directory).store.privateTabs.isEmpty)
        XCTAssertTrue(env.store.archive.isEmpty, "closing is never an Archive entry")
    }

    func testPrivateTabsOfAProfileThatIsGoneAreNotBroughtBack() throws {
        let store = TabStore()
        let profile = store.profiles[0].id
        let kept = PrivateTabsFile.Entry(id: UUID(), profileID: profile, url: URL(string: "https://one.example/")!, title: "One", createdAt: Date(), lastActiveAt: Date())
        let orphan = PrivateTabsFile.Entry(id: UUID(), profileID: UUID(), url: URL(string: "https://two.example/")!, title: "Two", createdAt: Date(), lastActiveAt: Date())
        var announced: [ChangeRecord] = []
        store.onChange = { announced.append($0) }
        store.restorePrivateTabs([kept, orphan, kept])
        XCTAssertEqual(store.privateTabs.map(\.id), [kept.id], "the Profile is gone, and a tab is only once")
        XCTAssertTrue(announced.isEmpty)
    }

    func testClearBrowsingDataClosesThePrivateTabsOfTheChosenProfiles() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let store = env.store
        let work = store.addProfile(named: "Work")
        let home = store.profiles[0].id
        let a = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://work.example/")!, profileID: work.id))
        let b = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://home.example/")!, profileID: home))
        _ = env.engine.session(for: a.id)
        store.closePrivateTabs(in: [work.id])
        XCTAssertNil(store.node(a.id))
        XCTAssertNotNil(store.node(b.id))
        XCTAssertNil(env.engine.existingSession(for: a.id), "its page goes")
        env.persistNow()
        XCTAssertEqual(file(directory).load()?.map(\.id), [b.id])
    }

    /// After a restart, before the first unlock, the app can be started in the background and cannot read the file: that is not "no private tabs", and
    /// what is kept is not written over.
    func testAFileThatCannotBeReadNowIsLeftAloneAndNotWrittenOver() throws {
        let directory = makeTempDirectory()
        let first = makeEnvironment(directory: directory)
        let a = try XCTUnwrap(first.store.addPrivateTab(url: URL(string: "https://one.example/")!, profileID: first.store.spaces[0].profileID))
        first.persistNow()
        let path = file(directory).url.path
        try FileManager.default.setAttributes([.posixPermissions: 0o000], ofItemAtPath: path)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: path) }
        let second = makeEnvironment(directory: directory)
        XCTAssertTrue(second.store.privateTabs.isEmpty)
        second.store.addPrivateTab(url: URL(string: "https://two.example/")!, profileID: second.store.spaces[0].profileID)
        second.persistNow()
        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: path)
        XCTAssertEqual(file(directory).load()?.map(\.id), [a.id], "what was kept is still there")
        // the pictures of the private tabs that are still to come back are not cleaned up meanwhile (a tab removed makes the app look for pictures to delete)
        let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!
        let pictureFile = try XCTUnwrap(second.snapshots.directoryForTests).appendingPathComponent("\(a.id.uuidString).jpg")
        try picture.write(to: pictureFile)
        let ordinary = try XCTUnwrap(second.store.addTab(url: URL(string: "https://x.example/"), in: second.store.spaces[0].id))
        second.store.remove(ordinary.id)
        XCTAssertTrue(FileManager.default.fileExists(atPath: pictureFile.path), "not deleted while the private tabs are waiting for the unlock")
        // the phone is unlocked: the kept tabs come back, before the one opened meanwhile, and are saved again
        second.keptPrivateTabsAreReadable()
        XCTAssertEqual(second.store.privateTabs.map(\.id).first, a.id)
        XCTAssertEqual(second.store.privateTabs.count, 2)
        second.persistNow()
        XCTAssertEqual(file(directory).load()?.count, 2)
    }

    func testTheFolderAndTheFileStayOutOfBackupsAfterEveryWrite() throws {
        let directory = makeTempDirectory().appendingPathComponent("PrivateTabs", isDirectory: true)
        let kept = PrivateTabsFile(url: directory.appendingPathComponent("private-tabs.json"))
        let entry = PrivateTabsFile.Entry(id: UUID(), profileID: UUID(), url: URL(string: "https://one.example/")!, title: "One", createdAt: Date(), lastActiveAt: Date())
        for _ in 0..<2 {
            XCTAssertTrue(kept.save([entry]))
            XCTAssertEqual(try directory.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
            XCTAssertEqual(try kept.url.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
        }
    }

    func testAProfileThatGoesTakesItsKeptAddressesAndALaunchThatDropsAllLeavesNoFile() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let work = env.store.addProfile(named: "Work")
        let a = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://work.example/")!, profileID: work.id))
        let b = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://home.example/")!, profileID: env.store.profiles[0].id))
        env.persistNow()
        XCTAssertEqual(file(directory).load()?.count, 2)
        XCTAssertTrue(env.store.deleteProfile(work.id))
        env.persistNow()
        XCTAssertEqual(file(directory).load()?.map(\.id), [b.id], "its addresses are not left in the file")
        XCTAssertNil(env.store.node(a.id))
        // a file whose Profiles are all gone: nothing comes back, and the file goes
        let orphan = PrivateTabsFile.Entry(id: UUID(), profileID: UUID(), url: URL(string: "https://gone.example/")!, title: "Gone", createdAt: Date(), lastActiveAt: Date())
        let other = makeTempDirectory()
        XCTAssertTrue(file(other).save([orphan]))
        let started = makeEnvironment(directory: other)
        XCTAssertTrue(started.store.privateTabs.isEmpty)
        started.persistNow()
        XCTAssertFalse(FileManager.default.fileExists(atPath: file(other).url.path), "the file says what is open")
    }

    func testAFileThatIsNotAListOfTabsIsRemovedAndTheAppStartsWithNone() throws {
        let directory = makeTempDirectory()
        try Data("not json".utf8).write(to: file(directory).url)
        let env = makeEnvironment(directory: directory)
        XCTAssertTrue(env.store.privateTabs.isEmpty)
        XCTAssertFalse(FileManager.default.fileExists(atPath: file(directory).url.path))
    }

    /// Owner (2026-11-27): a private tab's card still shows its page after the app is closed and opened again, for as long as the tab is open.
    func testAPrivateTabsPictureIsKeptWhileItIsOpenAndGoesWithIt() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let tab = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://one.example/")!, profileID: env.store.spaces[0].profileID))
        let pictures = try XCTUnwrap(env.snapshots.directoryForTests)
        let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!
        let file = pictures.appendingPathComponent("\(tab.id.uuidString).jpg")
        try picture.write(to: file)
        env.persistNow()
        XCTAssertTrue(FileManager.default.fileExists(atPath: file.path), "kept while the tab is open")

        let again = makeEnvironment(directory: directory)                                     // the app opened again
        XCTAssertNotNil(again.snapshots.image(for: tab.id), "the card has its picture, not the site's tile")
        again.persistNow()
        XCTAssertTrue(FileManager.default.fileExists(atPath: file.path), "and it is still kept")
        again.store.close(tab.id)                                                              // closed (however: here without the window)
        again.persistNow()
        XCTAssertFalse(FileManager.default.fileExists(atPath: file.path), "gone with the tab")
        XCTAssertNil(again.snapshots.image(for: tab.id))
    }

    /// A link held in a private tab opens a private tab in that page's own Profile, not in the window's.
    func testANewPrivateTabFromAHeldLinkIsInTheProfileOfThePageItCameFrom() async throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let home = store.spaces[0]
        let normal = try XCTUnwrap(store.addTab(url: URL(string: "https://normal.example/"), in: home.id))
        let source = try XCTUnwrap(store.addPrivateTab(url: URL(string: "https://work.example/"), profileID: work.id))
        let state = WindowState(spaceID: home.id, activeNodeID: normal.id)       // the window's Space is in the other Profile
        let window = BrowserViewController(environment: env, state: state)
        window.loadViewIfNeeded()
        let made = try XCTUnwrap(window.newTab(url: URL(string: "https://work.example/next"), isPrivate: true, profileID: store.node(source.id)?.profileID))
        XCTAssertEqual(store.node(made)?.profileID, work.id)
        XCTAssertTrue(store.isPrivate(made))
    }

    /// A Profile's private cookies are gone when its own last private tab closes, not only when the last private tab of every Profile does: a new private tab of
    /// that Profile must not find the old one's logins because another Profile still has a private tab open.
    func testAProfilesPrivateStoreEndsWithItsOwnLastPrivateTab() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let workTab = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: work.id))
        let personalTab = try XCTUnwrap(store.addPrivateTab(url: nil, profileID: store.profiles[0].id))
        _ = env.engine.session(for: workTab.id); _ = env.engine.session(for: personalTab.id)
        let workStore = env.engine.profileStores.privateStore(for: work.id)
        let personalStore = env.engine.profileStores.privateStore(for: store.profiles[0].id)
        store.remove(workTab.id)                            // Work's last private tab; Personal's is still open
        XCTAssertEqual(env.engine.profileStores.privateStoreCount, 1)
        XCTAssertTrue(env.engine.profileStores.privateStore(for: store.profiles[0].id) === personalStore, "Personal keeps its own")
        XCTAssertFalse(env.engine.profileStores.privateStore(for: work.id) === workStore, "a new private tab of Work starts from nothing")
    }
}
