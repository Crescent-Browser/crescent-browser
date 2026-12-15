import XCTest
import WebKit
@testable import Crescent

@MainActor
final class EngineTests: XCTestCase {
    private var server: LocalServer!

    override func setUp() async throws {
        server = try LocalServer()
        try await server.start()
    }
    override func tearDown() async throws { server.stop() }

    /// Waits until a session's page has finished loading and returns its title.
    private func load(_ session: TabSession, _ url: URL, timeout: TimeInterval = 15) async throws -> String {
        session.load(url)
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            try await Task.sleep(for: .milliseconds(50))
            if !session.webView.isLoading, session.webView.url?.absoluteString == url.absoluteString, !(session.webView.title ?? "").isEmpty {
                return session.webView.title ?? ""
            }
        }
        XCTFail("Timed out loading \(url)")
        return ""
    }

    func testOneStoreObjectPerProfileAndStoresDiffer() {
        let stores = ProfileStores()
        let a = UUID(), b = UUID()
        XCTAssertTrue(stores.store(for: a) === stores.store(for: a), "Two objects for one identifier would get separate web processes")
        XCTAssertFalse(stores.store(for: a) === stores.store(for: b))
        XCTAssertEqual(stores.store(for: a).identifier, a)
        XCTAssertEqual(stores.store(for: b).identifier, b)
        XCTAssertEqual(stores.cachedCount, 2)
        XCTAssertTrue(stores.store(for: a).isPersistent)
        XCTAssertFalse(stores.privateStore(for: UUID()).isPersistent)
    }

    /// Done-when (#63): two Profiles keep separate logins.
    func testTwoProfilesKeepSeparateCookies() async throws {
        let env = makeEnvironment()
        let store = env.store
        let personal = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let workSpace = store.spaces(in: work.id)[0]
        let a = store.addTab(url: nil, in: personal.id)!
        let b = store.addTab(url: nil, in: workSpace.id)!
        let sessionA = try XCTUnwrap(env.engine.session(for: a.id))
        let sessionB = try XCTUnwrap(env.engine.session(for: b.id))

        _ = try await load(sessionA, server.url("/set?login=alice"))
        let seenByA = try await load(sessionA, server.url("/echo"))
        XCTAssertEqual(seenByA, "cookies:login=alice")

        let seenByB = try await load(sessionB, server.url("/echo"))
        XCTAssertEqual(seenByB, "cookies:", "A second Profile must not see the first Profile's cookie")

        // And the other way round.
        _ = try await load(sessionB, server.url("/set?login=bob"))
        let again = try await load(sessionA, server.url("/echo?again"))
        XCTAssertEqual(again, "cookies:login=alice", "The first Profile still has its own cookie")
        await env.engine.profileStores.clearData(profileIDs: [personal.profileID, work.id])
        await wipe(env, profile: work.id)
    }

    /// Two Spaces of one Profile share logins.
    func testTwoSpacesOfOneProfileShareCookies() async throws {
        let env = makeEnvironment()
        let store = env.store
        let first = store.spaces[0]
        let second = store.addSpace(named: "Second", in: first.profileID)!
        let a = store.addTab(url: nil, in: first.id)!
        let b = store.addTab(url: nil, in: second.id)!
        let sessionA = try XCTUnwrap(env.engine.session(for: a.id))
        let sessionB = try XCTUnwrap(env.engine.session(for: b.id))
        _ = try await load(sessionA, server.url("/set?shared=yes"))
        let seenBySecondSpace = try await load(sessionB, server.url("/echo"))
        XCTAssertEqual(seenBySecondSpace, "cookies:shared=yes")
        await env.engine.profileStores.clearData(profileIDs: [first.profileID])
    }

    /// Done-when (#63): 20+ tabs survive reorder and Space switches without reloading.
    func testSessionsSurviveReorderAndSpaceSwitchWithoutReloading() throws {
        let env = makeEnvironment()
        let store = env.store
        let home = store.spaces[0]
        let other = store.addSpace(named: "Other", in: home.profileID)!
        let tabs = (0..<24).map { store.addTab(url: server.url("/tab\($0)"), in: home.id)! }
        let sessions = tabs.map { env.engine.session(for: $0.id)! }
        let before = sessions.map { ObjectIdentifier($0.webView) }

        for step in 0..<30 { store.reorder(tabs[step % tabs.count].id, toSiblingIndex: (step * 5) % tabs.count) }
        _ = store.orderedPages(in: other.id)      // "switch Space"
        _ = store.orderedPages(in: home.id)
        store.pin(tabs[3].id)                     // pin and unpin keep the page
        store.unpin(tabs[3].id)

        let after = tabs.map { env.engine.session(for: $0.id).map { ObjectIdentifier($0.webView) } }
        XCTAssertEqual(before, after, "The same WKWebView must serve each tab: no reload, no rebuild")
        XCTAssertEqual(env.engine.sessions.count, 24)
    }

    func testClosingATabReleasesItsWebView() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = env.store.addTab(url: server.url("/x"), in: space.id)!
        _ = env.engine.session(for: tab.id)
        env.engine.discard(tab.id, keepState: false)
        env.store.close(tab.id)
        XCTAssertNil(env.engine.existingSession(for: tab.id))
    }

    /// A page moved to another Profile must reload in that Profile's data store.
    func testMovingToAnotherProfileRebuildsTheSession() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let tab = store.addTab(url: server.url("/m"), in: store.spaces[0].id)!
        let first = try XCTUnwrap(env.engine.session(for: tab.id))
        store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces(in: work.id)[0].id, parentID: nil, index: 0))
        let second = try XCTUnwrap(env.engine.session(for: tab.id))
        XCTAssertFalse(first === second)
        XCTAssertEqual(second.profileID, work.id)
        XCTAssertEqual(second.webView.configuration.websiteDataStore.identifier, work.id)
    }

    /// Done-when (#63): tabs survive app relaunch (back/forward list restored from saved state).
    func testRelaunchRestoresPagesFromSavedState() async throws {
        let dir = makeTempDirectory()
        var tabID: UUID!
        var url: URL!
        do {
            let env = makeEnvironment(directory: dir)
            let space = env.store.spaces[0]
            tabID = env.store.addTab(url: nil, in: space.id)!.id
            url = server.url("/restore-me")
            let session = try XCTUnwrap(env.engine.session(for: tabID))
            _ = try await load(session, url)
            _ = try await load(session, server.url("/second"))
            XCTAssertTrue(session.canGoBack)
            env.persistNow()
            let saved = env.engine.states.load(tabID, profile: env.store.node(tabID)!.profileID, matching: env.store.node(tabID)?.url)
            XCTAssertNotNil(saved, "Interaction state was captured for the tab")
        }
        // "Relaunch": a brand-new environment over the same files.
        let env = makeEnvironment(directory: dir)
        XCTAssertNotNil(env.store.node(tabID), "The tab list persisted")
        let session = try XCTUnwrap(env.engine.session(for: tabID))
        let deadline = Date().addingTimeInterval(10)
        while Date() < deadline, session.webView.isLoading || !session.webView.canGoBack { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(session.webView.url?.path, "/second", "The page the person was on")
        XCTAssertTrue(session.webView.canGoBack, "Back history came back with the tab")
        XCTAssertEqual(session.webView.backForwardList.backList.first?.url.path, "/restore-me")
    }

    func testBlockListsCompileAndAttachPerSetting() async throws {
        let dir = makeTempDirectory()
        let store = WKContentRuleListStore(url: dir)!
        let blocker = ContentBlocker(bundle: Bundle(for: AppEnvironment.self), store: store,
                                     overrideDirectory: dir.appendingPathComponent("none"))
        await blocker.prepare()
        XCTAssertEqual(blocker.compiledLists, Set(BlockList.allCases), "ads, trackers and cookie banners all compile")
        let defaults = UserDefaults(suiteName: "crescent-block-\(UUID())")!
        let settings = AppSettings(defaults: defaults)
        settings.blockAds = true; settings.blockTrackers = false; settings.blockCookieBanners = false
        XCTAssertEqual(blocker.enabledLists(settings), [.ads])
    }

    func testBlockedRequestsNeverReachTheServer() async throws {
        // A rule that blocks a path on our own server proves WKContentRuleList is wired end to end.
        let dir = makeTempDirectory()
        let store = WKContentRuleListStore(url: dir)!
        let rules = #"[{"trigger":{"url-filter":"/blocked-by-rule"},"action":{"type":"block"}}]"#
        let list = try await store.compileContentRuleList(forIdentifier: "t", encodedContentRuleList: rules)
        let config = WKWebViewConfiguration()
        config.userContentController.add(try XCTUnwrap(list))
        config.websiteDataStore = .nonPersistent()
        let view = WKWebView(frame: .init(x: 0, y: 0, width: 320, height: 480), configuration: config)
        view.load(URLRequest(url: server.url("/blocked-by-rule")))
        try await Task.sleep(for: .seconds(2))
        XCTAssertNil(view.url, "A blocked main-frame load never commits")
    }

    func testSettingsDefaultsMatchTheArcList() {
        let settings = AppSettings(defaults: UserDefaults(suiteName: "crescent-s-\(UUID())")!)
        XCTAssertTrue(settings.blockAds && settings.blockTrackers && settings.blockCookieBanners)
        XCTAssertTrue(settings.collapseBottomBar && settings.swipeToNavigate && settings.autoOpenKeyboard)
        XCTAssertEqual(settings.searchEngine.id, "google")
        XCTAssertEqual(settings.appLinks, .crescent)
    }

    func testExportListsTabURLsOnly() {
        let store = TabStore()
        let space = store.spaces[0]
        let folder = store.createFolder(named: "Reading", in: space.id)!
        _ = store.addPin(url: URL(string: "https://p.example/")!, title: "P", in: space.id, parentID: folder.id)
        _ = store.addTab(url: URL(string: "https://t.example/")!, title: "T", in: space.id)
        let entries = TabExport.entries(from: store)
        XCTAssertEqual(entries.count, 2)
        XCTAssertEqual(entries.first { $0.section == "pinned" }?.folder, "Reading")
        XCTAssertFalse(String(decoding: TabExport.json(from: store), as: UTF8.self).contains("cookie"))
    }
}
