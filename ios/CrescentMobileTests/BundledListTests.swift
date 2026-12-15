import XCTest
import WebKit
@testable import Crescent

/// The real lists that ship (ios/Tools/blocklists, ContentBlocking/manifest.json): they compile in WebKit, stay inside the budgets the plan sets, and, through the
/// real engine and a real web view, stop what they name and leave the page itself alone.
@MainActor
final class BundledListTests: XCTestCase {
    private var server: LocalServer!
    private var directory: URL!
    private let bundle = Bundle(for: AppEnvironment.self)

    override func setUp() async throws {
        directory = makeTempDirectory()
        server = try LocalServer()
        try await server.start()
        let port = server.port
        // Paths the real lists name, on the test server itself (first-party): a script EasyList blocks, a pixel EasyPrivacy blocks, a banner the cookie list hides.
        server.route = { target in
            let path = target.split(separator: "?").first.map(String.init) ?? target
            switch path {
            case "/page":
                let html = """
                <html><head><title>real lists</title></head><body>
                <div id="onetrust-banner-sdk" style="height:40px">We use cookies</div>
                <div class="ad-billboard" id="probe" style="height:20px">a generic hide selector EasyList has</div>
                <script src="/jquery.popunder.js"></script>
                <img src="/1pixel.php" width="1" height="1">
                <img src="/fine/logo.gif" width="4" height="4">
                <script>fetch("http://127.0.0.1:\(port)/fine/data.json", {mode: "no-cors"}).catch(() => {});</script>
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/frozen":
                // frozen the way a consent banner freezes a page, with a banner the real Cookie List hides (no hiding of the page's own here)
                let html = """
                <html><head><title>real lists</title><style>body { overflow: hidden; }</style></head><body>
                <div id="onetrust-banner-sdk" style="height:40px">We use cookies</div>
                <div style="height:3000px">a tall page</div>
                </body></html>
                """
                return ("text/html; charset=utf-8", Data(html.utf8))
            case "/jquery.popunder.js": return ("text/plain", Data("popunder".utf8))
            case "/fine/data.json": return ("application/json", Data("{}".utf8))
            case "/1pixel.php", "/fine/logo.gif": return ("image/gif", Data(base64Encoded: "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7")!)
            default: return nil
            }
        }
    }

    override func tearDown() async throws { server.stop() }

    private struct Manifest: Decodable {
        struct Entry: Decodable { let name: String; let rules: Int; let bytes: Int; let sha256: String }
        let lists: [Entry]
        let totalRules: Int
        let totalBytes: Int
    }

    private func manifest() throws -> Manifest {
        let url = try XCTUnwrap(bundle.url(forResource: "manifest", withExtension: "json"))
        return try JSONDecoder().decode(Manifest.self, from: Data(contentsOf: url))
    }

    func testTheBundledListsAreWhatTheManifestSaysAndInsideTheBudgets() throws {
        let manifest = try manifest()
        XCTAssertEqual(Set(manifest.lists.map(\.name)), Set(BlockList.allCases.map(\.rawValue)))
        var bytes = 0, rules = 0
        for entry in manifest.lists {
            let data = try Data(contentsOf: try XCTUnwrap(bundle.url(forResource: entry.name, withExtension: "json")))
            let parsed = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [[String: Any]])
            XCTAssertEqual(data.count, entry.bytes, "\(entry.name): the file is the one the manifest describes")
            XCTAssertEqual(parsed.count, entry.rules, "\(entry.name): its rule count")
            XCTAssertLessThanOrEqual(parsed.count, 75_000, "\(entry.name): under the cap that keeps one compile short (WebKit's own limit is 150,000)")
            bytes += data.count
            rules += parsed.count
        }
        XCTAssertEqual(rules, manifest.totalRules)
        XCTAssertLessThanOrEqual(rules, 140_000, "all three together")
        XCTAssertLessThanOrEqual(bytes, 20 * 1024 * 1024, "the app-size budget for the lists")
        XCTAssertGreaterThan(rules, 50_000, "these are the real lists, not the seed")
    }

    func testEveryBundledListCompilesInWebKitAndTheSeedsToo() async throws {
        let store = try XCTUnwrap(WKContentRuleListStore(url: directory.appendingPathComponent("rules")))
        for name in ["trackers", "ads", "cookie-banners", "trackers-seed", "ads-seed", "cookie-banners-seed"] {
            let text = try String(contentsOf: try XCTUnwrap(bundle.url(forResource: name, withExtension: "json")), encoding: .utf8)
            let started = Date()
            let list = try await store.compileContentRuleList(forIdentifier: "bundled-\(name)", encodedContentRuleList: text)
            XCTAssertNotNil(list, name)
            print(String(format: "BUNDLED-LIST %@ compiled in %.2fs", name, Date().timeIntervalSince(started)))
        }
    }

    private func environment() async throws -> AppEnvironment {
        let store = try XCTUnwrap(WKContentRuleListStore(url: directory.appendingPathComponent("rules")))
        let blocker = ContentBlocker(bundle: bundle, store: store, overrideDirectory: directory.appendingPathComponent("none"))
        let env = makeEnvironment(directory: directory, rulesReady: false, blocker: blocker)
        await env.engine.prepare(maxWait: .seconds(120))
        XCTAssertEqual(blocker.compiledLists, Set(BlockList.allCases))
        return env
    }

    private func load(_ session: TabSession, _ url: URL, title: String) async throws {
        session.load(url)
        let deadline = Date().addingTimeInterval(20)
        while Date() < deadline {
            try await Task.sleep(for: .milliseconds(50))
            if !session.webView.isLoading, session.webView.url?.absoluteString == url.absoluteString, session.webView.title == title {
                try await Task.sleep(for: .milliseconds(300))
                return
            }
        }
        XCTFail("Timed out loading \(url)")
    }

    /// EasyList turns generic element hiding off at local addresses itself (`@@://127.0.0.1$generichide`, `://localhost:`, `://192.168.`: a developer's own pages), so
    /// the banner and the generic hide are checked at the IPv6 loopback, which no list names. (The blocks apply on every address.)
    private func ipv6(_ path: String) -> URL { URL(string: "http://[::1]:\(server.port)\(path)")! }

    func testTheRealListsStopWhatTheyNameAndLeaveThePageItself() async throws {
        let env = try await environment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        try await load(session, ipv6("/page?1"), title: "real lists")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/fine/logo") }.count, 1, "a request no list names is made (and [::1] reaches the server)")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/fine/data.json") }.count, 1, "a third-party fetch no list names is made: the lists do not block every fetch (the live check once found `$third-party,ping` doing that)")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/jquery.popunder.js") }.count, 0, "EasyList: the ad script never left the phone")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/1pixel.php") }.count, 0, "EasyPrivacy: the tracking pixel never left the phone")
        let banner = try await session.webView.evaluateJavaScript("getComputedStyle(document.getElementById('onetrust-banner-sdk')).display") as? String
        XCTAssertEqual(banner, "none", "the Cookie List hides the banner")

        // The page itself is never blocked, even at an address a rule names: a top-level load of the ad script's address opens.
        let address = ipv6("/jquery.popunder.js")
        session.load(address)
        let deadline = Date().addingTimeInterval(15)
        while Date() < deadline, !(session.webView.url == address && !session.webView.isLoading) { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(session.webView.url, address, "a page at a blocked-looking address still opens (the top frame is not blocked)")
        XCTAssertGreaterThan(server.hits.filter { $0.hasPrefix("/jquery.popunder.js") }.count, 0)
    }

    /// EasyList has `@@://127.0.0.1$generichide` (and `://localhost:`, `://192.168.`: a developer's own pages): generic element hiding is off there. That must be all: a
    /// review found this once written as a page-wide `ignore-previous-rules`, which would have switched the whole ad list off on YouTube and a hundred more sites.
    func testAGenerichideExceptionTurnsOffGenericHidingOnThatPageAndNeverTheBlocks() async throws {
        let env = try await environment()
        let space = env.store.spaces[0]
        let there = try XCTUnwrap(env.engine.session(for: try XCTUnwrap(env.store.addTab(url: nil, in: space.id)).id))
        try await load(there, server.url("/page?generichide"), title: "real lists")        // 127.0.0.1
        let probeThere = try await there.webView.evaluateJavaScript("getComputedStyle(document.getElementById('probe')).display") as? String
        XCTAssertEqual(probeThere, "block", "generic hiding is off on a page the list's `$generichide` exception names")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/jquery.popunder.js") }.count, 0, "…but the ad blocks still apply there")
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/1pixel.php") }.count, 0)

        let elsewhere = try XCTUnwrap(env.engine.session(for: try XCTUnwrap(env.store.addTab(url: nil, in: space.id)).id))
        try await load(elsewhere, ipv6("/page?generichide-elsewhere"), title: "real lists")        // [::1]: no exception
        let probeElsewhere = try await elsewhere.webView.evaluateJavaScript("getComputedStyle(document.getElementById('probe')).display") as? String
        XCTAssertEqual(probeElsewhere, "none", "on any other page the same selector is hidden")
    }

    func testTheNoticeAndTheLicenceShipInTheAppAndTheLicencesScreenShowsThem() throws {
        let notice = try String(contentsOf: try XCTUnwrap(bundle.url(forResource: "NOTICE", withExtension: "txt")), encoding: .utf8)
        for phrase in ["The EasyList authors (https://easylist.to/)", "Creative Commons Attribution-ShareAlike 4.0 International", "Changes: converted", "not covered by Crescent's MIT License"] {
            XCTAssertTrue(notice.contains(phrase), "the notice says: \(phrase)")
        }
        let licence = try String(contentsOf: try XCTUnwrap(bundle.url(forResource: "LICENSE", withExtension: "txt")), encoding: .utf8)
        XCTAssertTrue(licence.contains("Attribution-ShareAlike 4.0 International"))
        XCTAssertEqual(LicensesView.filterListNotice, notice, "the screen shows the file, not its stand-in")
    }

    /// The whole chain with the real lists: the Cookie List hides the banner, and the page it had frozen scrolls again.
    func testTheRealCookieListHidesABannerAndTheFrozenPageScrollsAgain() async throws {
        let env = try await environment()
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: env.store.spaces[0].id))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        session.webView.frame = CGRect(x: 0, y: 0, width: 320, height: 480)
        try await load(session, ipv6("/frozen"), title: "real lists")
        let started = Date()
        var overflow = try await session.webView.evaluateJavaScript("getComputedStyle(document.body).overflow") as? String ?? "?"
        while overflow != "auto", Date().timeIntervalSince(started) < 5 { try await Task.sleep(for: .milliseconds(100)); overflow = try await session.webView.evaluateJavaScript("getComputedStyle(document.body).overflow") as? String ?? "?" }
        let display = try await session.webView.evaluateJavaScript("getComputedStyle(document.getElementById('onetrust-banner-sdk')).display") as? String
        XCTAssertEqual(display, "none", "the real list hid the banner")
        XCTAssertEqual(overflow, "auto", "and the page it had frozen scrolls again")
    }

    func testWithTheSwitchesOffTheSameRealListsLetEverythingThrough() async throws {
        let env = try await environment()
        env.settings.blockAds = false; env.settings.blockTrackers = false; env.settings.blockCookieBanners = false
        env.engine.applySettings()
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: env.store.spaces[0].id))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        try await load(session, ipv6("/page?2"), title: "real lists")
        XCTAssertGreaterThan(server.hits.filter { $0.hasPrefix("/jquery.popunder.js") }.count, 0)
        XCTAssertGreaterThan(server.hits.filter { $0.hasPrefix("/1pixel.php") }.count, 0)
        let banner = try await session.webView.evaluateJavaScript("getComputedStyle(document.getElementById('onetrust-banner-sdk')).display") as? String
        XCTAssertEqual(banner, "block")
    }
}
