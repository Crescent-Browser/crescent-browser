import XCTest
import WebKit
@testable import Crescent

/// F-BLOCK: the three switches stop requests. `EngineTests` shows the lists compile and attach; this proves, in a real web view, against a server that records
/// every request, that an ad, a tracker and a cookie banner are stopped with the switch on, come back with it off, and that a list that does not compile is
/// skipped without taking the others (or the page) down.
///
/// The rules are test lists put where an updated list goes (the App Group's `ContentBlocking` folder), naming the test server's own `localhost` as the third
/// party, so the whole path is the real one: settings, `ContentBlocker`, `WebEngine.makeConfiguration`, `WKUserContentController`, `WKWebView`.
@MainActor
final class ContentBlockingTests: XCTestCase {
    private var server: LocalServer!
    private var directory: URL!

    private static let adsRules = #"[{"trigger":{"url-filter":"^http://localhost:[0-9]+/ads/","load-type":["third-party"]},"action":{"type":"block"}}]"#
    private static let trackerRules = #"[{"trigger":{"url-filter":"^http://localhost:[0-9]+/trackers/","load-type":["third-party"]},"action":{"type":"block"}}]"#
    private static let bannerRules = ##"[{"trigger":{"url-filter":".*"},"action":{"type":"css-display-none","selector":"#test-consent-banner"}}]"##

    override func setUp() async throws {
        directory = makeTempDirectory()
        server = try LocalServer()
        try await server.start()
        let port = server.port
        // the page is on 127.0.0.1; what it loads is on localhost, which is another site to WebKit (so "third-party")
        server.route = { target in
            let path = target.split(separator: "?").first.map(String.init) ?? target
            switch path {
            case "/page":
                let html = """
                <html><head><title>blocking page</title></head><body>
                <div id="test-consent-banner" style="height:40px">We use cookies</div>
                <script src="http://localhost:\(port)/ads/ad.js"></script>
                <img src="http://localhost:\(port)/ads/banner.gif" width="4" height="4">
                <img src="http://localhost:\(port)/trackers/pixel.gif" width="1" height="1">
                <img src="http://localhost:\(port)/fine/logo.gif" width="4" height="4">
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/lock-fixed":
                // the other way sites freeze a page: the body fixed in place and pushed up by how far it had been scrolled
                let html = """
                <html><head><title>blocking page</title><style>body { position: fixed; top: -120px; width: 100%; }</style></head><body>
                <div id="cookie-consent-wall" style="display:none">cookies</div>
                <div style="height:3000px">a tall page</div>
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/lock-late", "/lock-open", "/lock-short", "/lock-pc":
                // /lock-late freezes itself 300 ms after loading (a consent script does it late); /lock-open is not frozen until the test freezes it; /lock-short is frozen but
                // is not taller than the screen (an app that scrolls inside); /lock-pc has a hidden preference panel, which is not a banner.
                let tall = path == "/lock-short" ? #"<div style="height:100px">a short page</div>"# : #"<div style="height:3000px">a tall page</div>"#
                let hidden = path == "/lock-pc" ? #"<div id="onetrust-pc-sdk" style="display:none">preferences</div>"# : #"<div id="cookie-banner" style="display:none">cookies</div>"#
                let lock = path == "/lock-short" || path == "/lock-pc" ? "document.body.style.overflow = 'hidden';" : (path == "/lock-late" ? "setTimeout(function () { document.body.style.overflow = 'hidden'; }, 300);" : "")
                let html = """
                <html><head><title>blocking page</title></head><body>\(hidden)\(tall)<script>\(lock)</script></body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/lock", "/lock-plain":
                // a page frozen the way consent banners freeze it: overflow hidden on the body of a tall page. /lock has a consent banner that is already hidden (by the page's
                // own style, so the test does not depend on a list); /lock-plain has none, only an ordinary hidden menu.
                let element = path == "/lock" ? #"<div id="onetrust-banner-sdk" style="display:none">cookies</div>"# : #"<div id="side-menu" style="display:none">menu</div>"#
                let html = """
                <html><head><title>blocking page</title><style>body { overflow: hidden; }</style></head><body>
                \(element)
                <div style="height:3000px">a tall page</div>
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/embed":
                let html = """
                <html><head><title>embedding page</title></head><body>
                <img src="http://127.0.0.1:\(port)/ads/embedded.gif" width="4" height="4">
                <img src="http://localhost:\(port)/fine/logo.gif" width="4" height="4">
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/ads/ad.js", "/trackers/pixel.js": return ("application/javascript", Data("window.adRan = true;".utf8))
            default:
                if path.hasSuffix(".gif") { return ("image/gif", Data(base64Encoded: "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7")!) }
                return nil
            }
        }
    }

    override func tearDown() async throws { server.stop() }

    // MARK: Helpers

    /// The folder the blocker reads updated lists from, and a stand-in for the app's bundle with its own lists (a plain folder is a flat bundle on iOS).
    private var overrides: URL { directory.appendingPathComponent("blocking") }
    private var bundled: URL { directory.appendingPathComponent("bundled") }
    private var ruleStoreURL: URL { directory.appendingPathComponent("rules") }

    private func write(_ lists: [String: String?], to folder: URL) throws {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        for (name, text) in lists {
            if let text { try text.write(to: folder.appendingPathComponent("\(name).json"), atomically: true, encoding: .utf8) }
        }
    }

    private func makeBlocker(bundle: Bundle = .main) throws -> ContentBlocker {
        ContentBlocker(bundle: bundle, store: try XCTUnwrap(WKContentRuleListStore(url: ruleStoreURL)), overrideDirectory: overrides)
    }

    /// An environment whose blocker has been prepared with these updated lists (nil leaves a list out; text that is not a rule list is a list that does not compile).
    private func makeBlockingEnvironment(ads: String? = adsRules, trackers: String? = trackerRules, banners: String? = bannerRules,
                                         bundle: Bundle = .main) async throws -> AppEnvironment {
        try write(["ads": ads, "trackers": trackers, "cookie-banners": banners], to: overrides)
        let env = makeEnvironment(directory: directory, rulesReady: false, blocker: try makeBlocker(bundle: bundle))
        await env.engine.prepare()
        return env
    }

    private var loads = 0

    /// Loads the page and waits until it is this load's page that is showing (each load has a query of its own, so a page from an earlier load, or a cached one,
    /// cannot stand in for it).
    private func load(_ session: TabSession, _ url: URL, timeout: TimeInterval = 30) async throws {
        loads += 1
        let fresh = URL(string: url.absoluteString + "?load=\(loads)")!
        session.load(fresh)
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            try await Task.sleep(for: .milliseconds(50))
            if !session.webView.isLoading, session.webView.url?.absoluteString == fresh.absoluteString, (session.webView.title == "blocking page" || session.webView.title == "embedding page") {
                try await Task.sleep(for: .milliseconds(300))           // a request a blocked page would still be making has been made by now
                return
            }
        }
        XCTFail("Timed out loading \(fresh)")
    }

    private func requests(_ prefix: String) -> Int { server.hits.filter { $0.hasPrefix(prefix) }.count }

    private func bannerDisplay(_ session: TabSession) async throws -> String {
        try await session.webView.evaluateJavaScript("getComputedStyle(document.getElementById('test-consent-banner')).display") as? String ?? "?"
    }

    private func ipv6(_ path: String) -> URL { URL(string: "http://[::1]:\(server.port)\(path)")! }

    private func openTab(_ env: AppEnvironment, isPrivate: Bool = false, in chosen: Space? = nil) throws -> TabSession {
        let space = chosen ?? env.store.spaces[0]
        let node = isPrivate
            ? try XCTUnwrap(env.store.addPrivateTab(url: nil, profileID: space.profileID))
            : try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        return try XCTUnwrap(env.engine.session(for: node.id))
    }

    // MARK: Tests

    func testWithTheSwitchesOnAnAdATrackerAndABannerAreStopped() async throws {
        let env = try await makeBlockingEnvironment()
        XCTAssertEqual(env.engine.blocker.compiledLists, Set(BlockList.allCases))
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/page"), 1, "the page itself is not blocked")
        XCTAssertEqual(requests("/fine/"), 1, "a request nothing names is made")
        XCTAssertEqual(requests("/ads/"), 0, "the ad script and the ad picture never left the phone")
        XCTAssertEqual(requests("/trackers/"), 0, "the tracker pixel never left the phone")
        let banner = try await bannerDisplay(tab)
        XCTAssertEqual(banner, "none", "the cookie banner is hidden")
    }

    func testEachSwitchOffLetsItsOwnKindThrough() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        let page = server.url("/page")

        env.settings.blockAds = false
        env.engine.applySettings()
        try await load(tab, page)
        XCTAssertGreaterThan(requests("/ads/"), 0, "Block Ads off: the ads load")
        XCTAssertEqual(requests("/trackers/"), 0, "…and the trackers are still stopped")
        let bannerStillHidden = try await bannerDisplay(tab)
        XCTAssertEqual(bannerStillHidden, "none")

        env.settings.blockAds = true; env.settings.blockTrackers = false
        env.engine.applySettings()
        let adsBefore = requests("/ads/")
        try await load(tab, page)
        XCTAssertEqual(requests("/ads/"), adsBefore, "Block Ads back on: no more ad requests")
        XCTAssertGreaterThan(requests("/trackers/"), 0, "Block Trackers off: the tracker pixel loads")

        env.settings.blockTrackers = true; env.settings.blockCookieBanners = false
        env.engine.applySettings()
        let trackersBefore = requests("/trackers/")
        try await load(tab, page)
        XCTAssertEqual(requests("/trackers/"), trackersBefore)
        let bannerShown = try await bannerDisplay(tab)
        XCTAssertEqual(bannerShown, "block", "Block Cookie Banners off: the banner shows")

        env.settings.blockCookieBanners = true
        env.engine.applySettings()
        try await load(tab, page)
        let bannerHiddenAgain = try await bannerDisplay(tab)
        XCTAssertEqual(bannerHiddenAgain, "none")
    }

    func testAPrivateTabIsBlockedToo() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env, isPrivate: true)
        XCTAssertFalse(tab.webView.configuration.websiteDataStore.isPersistent, "this is a private tab")
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/fine/"), 1, "localhost answers, so no request here is missing for another reason")
        XCTAssertEqual(requests("/ads/") + requests("/trackers/"), 0)
        let banner = try await bannerDisplay(tab)
        XCTAssertEqual(banner, "none")
    }

    func testAnUpdatedListThatDoesNotCompileFallsBackToTheBundledOne() async throws {
        // the app's own lists stand in as a folder that names the same test hosts; the update is garbage
        try write(["ads": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: bundled)
        let env = try await makeBlockingEnvironment(ads: #"[{"trigger":{"url-filter":"("},"action":{"type":"block"}}]"#, bundle: try XCTUnwrap(Bundle(url: bundled)))
        XCTAssertEqual(env.engine.blocker.compiledLists, Set(BlockList.allCases), "the bad update did not take the ad list away")
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/fine/"), 1, "localhost answers, so no request here is missing for another reason")
        XCTAssertEqual(requests("/ads/"), 0, "the bundled ad list is the one that is blocking")
        XCTAssertEqual(requests("/trackers/"), 0)
        let banner = try await bannerDisplay(tab)
        XCTAssertEqual(banner, "none")
    }

    func testAListWithNothingThatCompilesIsLeftOutAndTheRestStillWork() async throws {
        let broken = #"[{"trigger":{"url-filter":"("},"action":{"type":"block"}}]"#
        try write(["ads": broken, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: bundled)
        let env = try await makeBlockingEnvironment(ads: broken, bundle: try XCTUnwrap(Bundle(url: bundled)))
        XCTAssertEqual(env.engine.blocker.compiledLists, [.trackers, .cookieBanners], "the broken list is left out, the others are in")
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        XCTAssertGreaterThan(requests("/ads/"), 0, "with no ad list the ads load (the page still opens)")
        XCTAssertEqual(requests("/trackers/"), 0)
        let banner = try await bannerDisplay(tab)
        XCTAssertEqual(banner, "none")
    }

    func testALaunchAfterTheFirstLooksTheListsUpInsteadOfCompilingThem() async throws {
        try write(["ads": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: overrides)
        let first = try makeBlocker()
        await first.prepare()
        XCTAssertEqual(first.compileCount, 3, "the first launch compiles all three")
        XCTAssertEqual(first.compiledLists, Set(BlockList.allCases))

        let second = try makeBlocker()                                    // the next launch: same store on disk, same texts
        await second.prepare()
        XCTAssertEqual(second.compileCount, 0, "nothing is compiled again")
        XCTAssertEqual(second.compiledLists, Set(BlockList.allCases), "…and the lists are there")

        try write(["ads": #"[{"trigger":{"url-filter":"^http://localhost:[0-9]+/other/"},"action":{"type":"block"}}]"#], to: overrides)   // an update of one list
        let third = try makeBlocker()
        await third.prepare()
        XCTAssertEqual(third.compileCount, 1, "only the list whose text changed is compiled")
        let held = await third.heldIdentifiers()
        XCTAssertEqual(held.count, 3, "the old ad list is removed, not left to take room: \(held)")
    }

    func testTwoPreparesAtOnceRunOneAfterTheOther() async throws {
        try write(["ads": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: overrides)
        let blocker = try makeBlocker()
        async let first: Void = blocker.prepare()
        async let second: Void = blocker.prepare()
        _ = await (first, second)
        XCTAssertEqual(blocker.compileCount, 3, "the second waited, then found the lists compiled")
        XCTAssertEqual(blocker.compiledLists, Set(BlockList.allCases))
        let held = await blocker.heldIdentifiers()
        XCTAssertEqual(held.count, 3, "nothing was deleted from under the other: \(held)")
    }

    func testAListThatHasGoneIsNotKeptFromAnEarlierRun() async throws {
        try FileManager.default.createDirectory(at: bundled, withIntermediateDirectories: true)       // an app bundle with no lists of its own
        let blocker = try makeBlocker(bundle: try XCTUnwrap(Bundle(url: bundled)))
        try write(["ads": Self.adsRules], to: overrides)
        await blocker.prepare()
        XCTAssertEqual(blocker.compiledLists, [.ads])
        try FileManager.default.removeItem(at: overrides.appendingPathComponent("ads.json"))          // the update is withdrawn
        await blocker.prepare()
        XCTAssertEqual(blocker.compiledLists, [], "the ad list is not kept from the run before")
        let held = await blocker.heldIdentifiers()
        XCTAssertEqual(held, [], "…and WebKit no longer holds it: \(held)")
    }

    func testTheSeedIsTheLastResortWhenNeitherTheUpdateNorTheBundledListCompiles() async throws {
        let broken = #"[{"trigger":{"url-filter":"("},"action":{"type":"block"}}]"#
        try write(["ads": broken, "ads-seed": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: bundled)
        let env = try await makeBlockingEnvironment(ads: broken, bundle: try XCTUnwrap(Bundle(url: bundled)))
        XCTAssertEqual(env.engine.blocker.compiledLists, Set(BlockList.allCases), "blocking is not simply off: the seed stands in for the ad list")
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/fine/"), 1)
        XCTAssertEqual(requests("/ads/"), 0, "the seed is what is blocking")
    }

    /// A gate a test opens when it wants a list to go on: the slow compile that the cap is about, without a sleep that a busy machine could outrun.
    @MainActor private final class Latch {
        private var isOpen = false
        private var waiters: [CheckedContinuation<Void, Never>] = []
        func wait() async { if isOpen { return }; await withCheckedContinuation { waiters.append($0) } }
        func open() { isOpen = true; for waiter in waiters { waiter.resume() }; waiters = [] }
    }

    func testPagesAreReleasedAtTheCapAndEachListIsAttachedAsItIsReady() async throws {
        try write(["ads": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: overrides)
        let blocker = try makeBlocker()
        let adsGate = Latch(), cookieGate = Latch()                         // the big lists are slow: they go on when the test says
        blocker.beforeList = { list in
            if list == .ads { await adsGate.wait() }
            if list == .cookieBanners { await cookieGate.wait() }
        }
        let env = makeEnvironment(directory: directory, rulesReady: false, blocker: blocker)
        let tab = try openTab(env)               // a page that is waiting for the rules
        XCTAssertFalse(env.engine.rulesReady)
        let started = Date()
        let preparing = Task { await env.engine.prepare(maxWait: .milliseconds(500)) }
        while !env.engine.rulesReady, Date().timeIntervalSince(started) < 5 { try await Task.sleep(for: .milliseconds(20)) }
        XCTAssertTrue(env.engine.rulesReady, "released at the cap, not after the slow lists")
        guard env.engine.rulesReady else { adsGate.open(); cookieGate.open(); await preparing.value; return }       // (no cap: let go so the test ends)
        await preparing.value                                              // it returns at the cap, though two lists are still not made
        XCTAssertEqual(blocker.compiledLists, [.trackers], "the trackers were ready first; the ads and the banners are still being made")

        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/trackers/"), 0, "the tracker list is already on the tab")
        XCTAssertGreaterThan(requests("/ads/"), 0, "the ad list is not yet: this page was loaded without it")

        adsGate.open()
        let waiting = Date()
        while !blocker.compiledLists.contains(.ads), Date().timeIntervalSince(waiting) < 20 { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(blocker.compiledLists, [.trackers, .ads], "the ads are ready; the cookie banners are still being made")
        let adsBefore = requests("/ads/")
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/ads/"), adsBefore, "the moment it is ready a list is on the open tab, before the others are done: the next load is covered")
        let bannerEarly = try await bannerDisplay(tab)
        XCTAssertEqual(bannerEarly, "block", "the cookie list is not ready yet")

        cookieGate.open()
        await env.engine.compilation?.value
        XCTAssertEqual(blocker.compiledLists, Set(BlockList.allCases))
        try await load(tab, server.url("/page"))
        let banner = try await bannerDisplay(tab)
        XCTAssertEqual(banner, "none")
    }

    // MARK: The per-site switch

    func testBlockingOffForOneSiteLetsThatSiteThroughAndNoOtherSite() async throws {
        let env = try await makeBlockingEnvironment()
        let here = try openTab(env)
        try await load(here, server.url("/page"))                            // 127.0.0.1
        XCTAssertEqual(requests("/ads/"), 0, "blocked, as ever")
        env.engine.setBlocking(off: true, for: here)
        try await load(here, server.url("/page"))
        XCTAssertGreaterThan(requests("/ads/"), 0, "blocking off for this site: its ads load (the lists are taken off the tab before the page starts)")
        let banner = try await bannerDisplay(here)
        XCTAssertEqual(banner, "block", "and its banner shows")

        let adsSoFar = requests("/ads/")
        let there = try openTab(env)
        try await load(there, ipv6("/page"))                                   // [::1]: another site
        XCTAssertEqual(requests("/ads/"), adsSoFar, "another site is still blocked")
        env.engine.setBlocking(off: false, for: here)
        try await load(here, server.url("/page"))
        XCTAssertEqual(requests("/ads/"), adsSoFar, "turned back on: blocked again")
    }

    func testNavigatingToAnotherSiteDecidesTheListsAgainForThatSite() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        env.engine.setBlocking(off: true, for: tab)                          // off for 127.0.0.1
        try await load(tab, server.url("/page"))
        let whileOff = requests("/ads/")
        XCTAssertGreaterThan(whileOff, 0)
        try await load(tab, ipv6("/page"))                                   // the same tab goes to another site: its lists are put back before it loads
        XCTAssertEqual(requests("/ads/"), whileOff, "the other site is blocked, in the same tab")
        try await load(tab, server.url("/page"))
        XCTAssertGreaterThan(requests("/ads/"), whileOff, "and back on the first site, blocking is off again")
    }

    func testALinkOpenedInANewTabCannotTakeTheListsOffThePageThatOpenedIt() async throws {
        let env = try await makeBlockingEnvironment()
        let opener = try openTab(env)
        try await load(opener, server.url("/page"))                          // 127.0.0.1: blocking on
        let profile = opener.profileID
        env.siteBlocking.setOff(true, host: "::1", profile: profile, isPrivate: false)       // …but off for [::1]
        // what WebKit does for window.open: a web view made from a copy of the opener's configuration, which shares its list controller
        let node = try XCTUnwrap(env.store.addTab(url: nil, in: env.store.spaces[0].id))
        let childView = WKWebView(frame: .init(x: 0, y: 0, width: 320, height: 480), configuration: opener.webView.configuration)
        let child = try XCTUnwrap(env.engine.adopt(webView: childView, as: node))
        XCTAssertTrue(child.webView.configuration.userContentController === opener.webView.configuration.userContentController, "setup: one controller")
        try await load(child, ipv6("/page"))
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: opener.webView.configuration.userContentController), "the opener is on a site that is blocked: the shared lists stay on")
        XCTAssertEqual(requests("/ads/"), 0, "so the child is blocked too, while any tab on the controller is on a blocked site")
        env.engine.discard(opener.nodeID, keepState: false)                    // the opener goes: only the child is left, on a site blocking is off for
        try await load(child, ipv6("/page"))
        XCTAssertGreaterThan(requests("/ads/"), 0, "alone on it, the child gets its site's setting")
    }

    func testANavigationThatDoesNotHappenLeavesTheTabsListsAlone() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        env.siteBlocking.setOff(true, host: "off.example", profile: tab.profileID, isPrivate: false)
        tab.load(URL(string: "itms-apps://off.example/app")!)                   // not a web address: it does not happen
        try await Task.sleep(for: .milliseconds(800))
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: tab.webView.configuration.userContentController), "the tab stays where it was, with its lists")

        env.siteBlocking.setOff(true, host: "::1", profile: tab.profileID, isPrivate: false)        // a site that cannot be reached, and blocking is off for it: the load fails
        tab.load(URL(string: "http://[::1]:1/again")!)
        let waiting = Date()
        while tab.failure == nil, Date().timeIntervalSince(waiting) < 15 { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertNotNil(tab.failure, "setup: it failed")
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: tab.webView.configuration.userContentController), "a failed load puts the lists of the page that is still showing back")
    }

    // MARK: The scroll-lock fix

    private func bodyOverflow(_ session: TabSession) async throws -> String {
        try await session.webView.evaluateJavaScript("getComputedStyle(document.body).overflow") as? String ?? "?"
    }

    /// Waits for the page's own script run (the fix looks once the page has loaded and asks the phone first).
    private func settleOverflow(_ session: TabSession, expecting value: String, seconds: Double = 4) async throws -> String {
        let started = Date()
        var current = try await bodyOverflow(session)
        while current != value, Date().timeIntervalSince(started) < seconds { try await Task.sleep(for: .milliseconds(100)); current = try await bodyOverflow(session) }
        return current
    }

    func testAScrollLockLeftByAHiddenBannerIsUndoneWhenBlockingCookieBannersIsOn() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock"))
        let overflow = try await settleOverflow(tab, expecting: "auto")
        XCTAssertEqual(overflow, "auto", "a hidden consent banner and a frozen page: the page scrolls again")
    }

    func testTheScrollLockStaysWhenTheSwitchIsOffOrBlockingIsOffForTheSite() async throws {
        let env = try await makeBlockingEnvironment()
        env.settings.blockCookieBanners = false
        env.engine.applySettings()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock"))
        let off = try await settleOverflow(tab, expecting: "auto", seconds: 2)
        XCTAssertEqual(off, "hidden", "Block Cookie Banners is off: the page is left as it is")

        env.settings.blockCookieBanners = true
        env.engine.applySettings()
        env.engine.setBlocking(off: true, for: tab)
        try await load(tab, server.url("/lock"))
        let siteOff = try await settleOverflow(tab, expecting: "auto", seconds: 2)
        XCTAssertEqual(siteOff, "hidden", "blocking is off for this site: the page is left as it is")

        env.engine.setBlocking(off: false, for: tab)
        try await load(tab, server.url("/lock"))
        let on = try await settleOverflow(tab, expecting: "auto")
        XCTAssertEqual(on, "auto", "and back on, the same page is unfrozen (the answer is asked at each load)")
    }

    private func sized(_ session: TabSession) { session.webView.frame = CGRect(x: 0, y: 0, width: 320, height: 480) }     // (a session's web view has no size until a window shows it)

    func testALockAppliedAfterTheLoadIsUndoneToo() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock-late"))
        let overflow = try await settleOverflow(tab, expecting: "auto")
        XCTAssertEqual(overflow, "auto", "a consent script that freezes the page late is caught as the page changes")
    }

    func testAPageThePersonHasTouchedIsNotUnfrozenAfterwards() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock-open"))
        _ = try await tab.webView.evaluateJavaScript("document.dispatchEvent(new Event('pointerdown', {bubbles: true})); document.body.style.overflow = 'hidden'; 1")
        let overflow = try await settleOverflow(tab, expecting: "auto", seconds: 2)
        XCTAssertEqual(overflow, "hidden", "after a touch, a lock is the page's own (a menu, a modal): it is left alone")
    }

    func testAPageThatIsNotTallerThanTheScreenAndAPreferencePanelAreNotBanners() async throws {
        let env = try await makeBlockingEnvironment()
        let short = try openTab(env)
        sized(short)
        try await load(short, server.url("/lock-short"))
        let shortOverflow = try await settleOverflow(short, expecting: "auto", seconds: 2)
        XCTAssertEqual(shortOverflow, "hidden", "overflow hidden on a page that fits the screen is not a freeze")
        let panel = try openTab(env)
        sized(panel)
        try await load(panel, server.url("/lock-pc"))
        let panelOverflow = try await settleOverflow(panel, expecting: "auto", seconds: 2)
        XCTAssertEqual(panelOverflow, "hidden", "a hidden preference panel is not a hidden banner")
    }

    func testAFixedBodyPushedUpByItsScrollIsPutBack() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock-fixed"))
        let started = Date()
        var position = try await tab.webView.evaluateJavaScript("getComputedStyle(document.body).position") as? String ?? "?"
        while position != "static", Date().timeIntervalSince(started) < 4 { try await Task.sleep(for: .milliseconds(100)); position = try await tab.webView.evaluateJavaScript("getComputedStyle(document.body).position") as? String ?? "?" }
        XCTAssertEqual(position, "static", "the body is let go")
        try await Task.sleep(for: .milliseconds(300))
        let scrolled = try await tab.webView.evaluateJavaScript("window.scrollY") as? Double ?? -1
        XCTAssertEqual(scrolled, 120, accuracy: 1, "and the page is where it was scrolled to")
    }

    func testAFrozenPageWithNoConsentBannerIsLeftAlone() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        sized(tab)
        try await load(tab, server.url("/lock-plain"))
        let overflow = try await settleOverflow(tab, expecting: "auto", seconds: 2)
        XCTAssertEqual(overflow, "hidden", "nothing of ours was hidden, so a page that is frozen for its own reasons stays so")
    }

    func testASiteEmbeddedInAnotherPageStaysBlocked() async throws {
        let both = #"[{"trigger":{"url-filter":"^http://localhost:[0-9]+/ads/","load-type":["third-party"]},"action":{"type":"block"}},{"trigger":{"url-filter":"^http://127\\.0\\.0\\.1:[0-9]+/ads/","load-type":["third-party"]},"action":{"type":"block"}}]"#
        let env = try await makeBlockingEnvironment(ads: both)
        let site = try openTab(env)
        try await load(site, server.url("/page"))
        env.engine.setBlocking(off: true, for: site)                           // blocking is off for 127.0.0.1
        let logos = requests("/fine/")
        let other = try openTab(env)
        try await load(other, ipv6("/embed"))                                  // a page on [::1] that embeds an image from 127.0.0.1
        XCTAssertEqual(requests("/ads/embedded.gif"), 0, "the switch is for the page you are on: the embedded site is still blocked")
        XCTAssertEqual(requests("/fine/"), logos + 1, "the rest of the page loads")
    }

    func testTheSwitchIsPerProfile() async throws {
        let env = try await makeBlockingEnvironment()
        let work = env.store.addProfile(named: "Work")
        let workSpace = env.store.spaces(in: work.id)[0]
        let home = try openTab(env)
        let office = try openTab(env, in: workSpace)
        try await load(home, server.url("/page"))
        env.engine.setBlocking(off: true, for: home)
        try await load(home, server.url("/page"))
        let homeAds = requests("/ads/")
        XCTAssertGreaterThan(homeAds, 0, "off for the first Profile's tab")
        try await load(office, server.url("/page"))
        XCTAssertEqual(requests("/ads/"), homeAds, "the same site in another Profile is still blocked")
    }

    func testAPrivateTabFollowsTheProfilesListAndItsOwnChangeEndsWithTheProfilesPrivateTabs() async throws {
        let env = try await makeBlockingEnvironment()
        let normal = try openTab(env)
        try await load(normal, server.url("/page"))
        env.engine.setBlocking(off: true, for: normal)
        let secret = try openTab(env, isPrivate: true)
        try await load(secret, server.url("/page"))
        XCTAssertGreaterThan(requests("/ads/"), 0, "a private tab follows the Profile's remembered list")
        let before = requests("/ads/")
        env.engine.setBlocking(off: false, for: secret)                        // turned back on in the private tab only
        try await load(secret, server.url("/page"))
        XCTAssertEqual(requests("/ads/"), before, "blocked in the private tab")
        try await load(normal, server.url("/page"))
        XCTAssertGreaterThan(requests("/ads/"), before, "the normal tab keeps the Profile's list: still off")
        let profile = secret.profileID
        XCTAssertFalse(env.siteBlocking.isOff(host: "127.0.0.1", profile: profile, isPrivate: true))
        for node in env.store.privateTabs { _ = env.store.close(node.id) }     // the Profile's private tabs close
        XCTAssertTrue(env.siteBlocking.isOff(host: "127.0.0.1", profile: profile, isPrivate: true), "what was changed in them is forgotten")
    }

    /// A choice made in a private tab is that tab's own: what is done to the same site in a normal tab afterwards does not take it away.
    func testAPrivateTabsOwnChoiceSurvivesChangesMadeInNormalTabs() {
        let blocking = SiteBlocking(defaults: UserDefaults(suiteName: "private-choice-\(UUID())")!)
        let profile = UUID()
        blocking.setOff(true, host: "example.com", profile: profile, isPrivate: false)          // a normal tab: off for this site
        blocking.setOff(false, host: "example.com", profile: profile, isPrivate: true)          // a private tab turns it back on, for itself
        XCTAssertFalse(blocking.isOff(host: "example.com", profile: profile, isPrivate: true))
        blocking.setOff(false, host: "example.com", profile: profile, isPrivate: false)         // the normal tab turns it on ...
        blocking.setOff(true, host: "example.com", profile: profile, isPrivate: false)          // ... and off again
        XCTAssertFalse(blocking.isOff(host: "example.com", profile: profile, isPrivate: true), "the private tab's choice is still its own")
        XCTAssertTrue(blocking.isOff(host: "example.com", profile: profile, isPrivate: false))
        blocking.endPrivateBrowsing(keeping: [])
        XCTAssertTrue(blocking.isOff(host: "example.com", profile: profile, isPrivate: true), "it ends with the Profile's private tabs: the list rules again")
        blocking.setOff(false, host: "example.com", profile: profile, isPrivate: true)
        blocking.removeAll(profiles: [profile])
        XCTAssertFalse(blocking.isOff(host: "example.com", profile: profile, isPrivate: true), "and Clear Browsing Data takes it, with the list")
    }

    /// An address typed while the lists are still being made (the first seconds of a launch) waits for them and loads once; it is not asked of the site both before and after.
    func testAnAddressTypedBeforeTheRulesAreReadyIsLoadedOnceWithThem() async throws {
        try write(["ads": Self.adsRules, "trackers": Self.trackerRules, "cookie-banners": Self.bannerRules], to: overrides)
        let env = makeEnvironment(directory: directory, rulesReady: false, blocker: try makeBlocker())
        let tab = try openTab(env)                                    // a tab waiting for the rules
        let url = URL(string: server.url("/page").absoluteString + "?typed=1")!
        env.store.recordNavigation(tab.nodeID, url: url, title: nil)  // what the address bar does ...
        env.engine.load(url, in: tab)                                 // ... and then asks the engine
        try await Task.sleep(for: .milliseconds(600))
        XCTAssertEqual(requests("/page"), 0, "nothing is asked of the site before the lists are on")
        await env.engine.prepare()
        let deadline = Date().addingTimeInterval(20)
        while requests("/page") == 0, Date() < deadline { try await Task.sleep(for: .milliseconds(50)) }
        try await Task.sleep(for: .milliseconds(800))
        XCTAssertEqual(requests("/page"), 1, "once, after them")
    }

    /// A child window shares its opener's lists, and they stay on for the opener's sake. When the opener goes, the child's own site decides again.
    func testClosingTheOpenerGivesItsChildItsOwnSitesChoiceBack() async throws {
        let env = try await makeBlockingEnvironment()
        let parent = try openTab(env)
        try await load(parent, server.url("/page"))                  // a site blocking is on for
        let childNode = try XCTUnwrap(env.store.addTab(url: nil, in: env.store.spaces[0].id))
        let childView = WKWebView(frame: .zero, configuration: parent.webView.configuration)      // as WebKit hands a child window its opener's
        let child = try XCTUnwrap(env.engine.adopt(webView: childView, as: childNode))
        let controller = child.webView.configuration.userContentController
        XCTAssertTrue(controller === parent.webView.configuration.userContentController, "(shared)")
        try await load(child, ipv6("/page"))                         // another site
        env.engine.setBlocking(off: true, for: child)                // off for the child's site
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: controller), "the opener's site is protected: the lists stay on the shared controller")
        env.engine.discard(parent.nodeID, keepState: false)
        XCTAssertTrue(env.engine.blocker.isSiteOff(for: controller), "the opener is gone: the child's site is off for blocking, and now it is")
    }

    func testTakingASiteOffTheListPutsBlockingBackOnItsOpenTabs() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        env.engine.setBlocking(off: true, for: tab)
        try await load(tab, server.url("/page"))
        let off = requests("/ads/")
        XCTAssertGreaterThan(off, 0)
        env.siteBlocking.remove(host: "127.0.0.1", profile: tab.profileID)        // Settings › Sites With Blocking Off
        env.engine.reapplySiteBlocking(host: "127.0.0.1", profileID: tab.profileID)
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: tab.webView.configuration.userContentController), "the lists are back on the open tab at once, without a reload")
        try await load(tab, server.url("/page"))
        XCTAssertEqual(requests("/ads/"), off, "and the next load is blocked")
    }

    func testAProfileThatGoesLosesItsSitesButOneTheModelMerelyDoesNotHaveKeepsThem() async throws {
        let env = makeEnvironment()
        let work = env.store.addProfile(named: "Work")
        let stranger = UUID()                                                     // a Profile of a model that was set aside: this model never had it
        env.siteBlocking.setOff(true, host: "x.example", profile: work.id, isPrivate: false)
        env.siteBlocking.setOff(true, host: "x.example", profile: stranger, isPrivate: false)
        env.store.renameProfile(work.id, to: "Office")                            // a Profile change: nothing went
        XCTAssertEqual(env.siteBlocking.count, 2, "nothing went, nothing is forgotten (not even the stranger's)")
        XCTAssertTrue(env.store.deleteProfile(work.id), "setup: the Profile is deleted")
        XCTAssertNil(env.siteBlocking.sites[work.id], "the Profile that went takes its sites")
        XCTAssertEqual(env.siteBlocking.sites[stranger], ["x.example"], "a Profile the model merely does not have keeps them")
    }

    func testClearBrowsingDataForgetsTheSitesOfThoseProfiles() async throws {
        let env = try await makeBlockingEnvironment()
        let tab = try openTab(env)
        try await load(tab, server.url("/page"))
        env.engine.setBlocking(off: true, for: tab)
        XCTAssertEqual(env.siteBlocking.count, 1)
        await env.clearBrowsingData(profileIDs: [tab.profileID])
        XCTAssertEqual(env.siteBlocking.count, 0, "where the person has been is browsing data")
        XCTAssertFalse(env.engine.blocker.isSiteOff(for: tab.webView.configuration.userContentController), "and the open tab has its lists again")
    }
}
