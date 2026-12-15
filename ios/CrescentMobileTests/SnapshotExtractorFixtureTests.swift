import CrescentCore
import JavaScriptCore
import UIKit
import WebKit
import XCTest
@testable import Crescent

/// The shared extractor (`native/core/snapshot/extract.js`, bundled as it is) on the pages in `tests/snapshot-pages`, served from a local server at the
/// desktop's window size. It must give the same refusals, blocks, pictures and notes as the desktop's `tools/snapshot-extract-check.mjs` does in Chromium.
///
/// That is not asserted by a copy of its cases: this test reads the desktop tool's own `CASES` (and its `textOf`, `nodesOf` and `strict` helpers) out of
/// the tool and runs them, unchanged, in JavaScriptCore on what the phone's web view gave, so the two can never drift apart. Then the phone's own path: the
/// extractor, the screenshots and the writer, on an article and on a page with video.
@MainActor
final class SnapshotExtractorFixtureTests: XCTestCase {
    private var server: LocalServer!
    private var root: URL!

    override func setUp() async throws {
        root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let pages = root.appendingPathComponent("tests/snapshot-pages")
        try XCTSkipUnless(FileManager.default.fileExists(atPath: pages.path), "tests/snapshot-pages is the extractor's")
        try XCTSkipUnless(SnapshotExtractor.source?.isEmpty == false, "extract.js is not bundled")
        server = try LocalServer()
        server.neverAnswers = ["/hang.png"]
        server.route = { target in
            let path = target.split(separator: "?").first.map(String.init) ?? target
            // as the desktop tool's server answers: a name may carry more after the size ("640x360-100%done.png"), and a side may be 8000 (the picture-page limit is
            // 50 megapixels, so the check for it needs 7100 x 7100)
            if let match = path.firstMatch(of: /^\/img\/(\d+)x(\d+)(?:-[^\/]*)?\.png$/), let w = Int(match.1), let h = Int(match.2) {
                return ("image/png", Self.picture(min(w, 8000), min(h, 8000)))
            }
            let file = pages.appendingPathComponent((path as NSString).lastPathComponent)
            guard path.hasSuffix(".html"), let data = try? Data(contentsOf: file) else { return nil }
            return ("text/html; charset=utf-8", data)
        }
        try await server.start()
    }

    override func tearDown() async throws { server?.stop() }

    nonisolated(unsafe) private static var pictures: [String: Data] = [:]
    nonisolated private static let picturesLock = NSLock()

    /// The picture of a size, made once (a big one takes seconds to encode, and the extractor asks for a page's picture more than once).
    nonisolated private static func picture(_ w: Int, _ h: Int) -> Data {
        picturesLock.lock()
        defer { picturesLock.unlock() }
        if let kept = pictures["\(w)x\(h)"] { return kept }
        let made = png(w, h)
        pictures["\(w)x\(h)"] = made
        return made
    }

    /// A PNG of any size, as the desktop's check draws it (a gradient).
    nonisolated private static func png(_ w: Int, _ h: Int) -> Data {
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        return UIGraphicsImageRenderer(size: CGSize(width: w, height: h), format: format).pngData { context in
            for x in stride(from: 0, to: w, by: max(1, w / 16)) {
                UIColor(red: CGFloat(x) / CGFloat(w), green: 0.4, blue: 0.63, alpha: 1).setFill()
                context.fill(CGRect(x: x, y: 0, width: max(1, w / 16), height: h))
            }
        }
    }

    // MARK: Pages

    private func window() throws -> UIWindow {
        let scene = try XCTUnwrap(UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first)
        return try XCTUnwrap(scene.windows.first { $0.isKeyWindow } ?? scene.windows.first)
    }

    /// Loads a fixture at the desktop's window size (1200 × 800, laid out as a desktop page) or at a phone's, and returns the web view.
    private func open(_ file: String, size: CGSize = CGSize(width: 1200, height: 800)) async throws -> WKWebView {
        let configuration = WKWebViewConfiguration()
        configuration.defaultWebpagePreferences.preferredContentMode = size.width > 800 ? .desktop : .mobile
        let view = WKWebView(frame: CGRect(origin: .zero, size: size), configuration: configuration)
        try window().addSubview(view)
        let waiter = URLWaiter()
        view.navigationDelegate = waiter
        // a page that is still loading (a picture that never arrives) is read anyway: the extractor waits for it
        try? await waiter.load(server.url("/\(file)"), in: view, timeout: 30)
        return view
    }

    /// What the desktop tool collects for one page: the precheck's answer, the run's raw JSON, and what `hideFixed` does to the page.
    private struct Reading {
        var pre: String
        var raw: String
        var page: String
        var leak: String
    }

    private func read(_ file: String, _ mode: String, size: CGSize = CGSize(width: 1200, height: 800)) async throws -> Reading {
        let view = try await open(file, size: size)
        defer { view.removeFromSuperview() }
        let loaded = await SnapshotExtractor.ensureLoaded(in: view)
        XCTAssertTrue(loaded, "\(file): the extractor loads")
        let call = { (body: String, arguments: [String: Any]) async throws -> String in
            try await view.callAsyncJavaScript(body, arguments: arguments, in: nil, contentWorld: SnapshotExtractor.world) as? String ?? ""
        }
        let pre = try await call("return globalThis.__crescentSnapshot.precheck()", [:])
        // as the tool: a run that does not finish in 30 seconds fails its case (empty), it does not stall the others
        let raw = await SnapshotExtractor.within(30) { try? await call("return await globalThis.__crescentSnapshot.run({ mode: mode })", ["mode": mode]) } ?? ""
        // the page's own world never sees the extractor
        let leak = try await view.evaluateJavaScript("typeof globalThis.__crescentSnapshot") as? String ?? ""
        // what hideFixed hides, as the screenshots call it, and that it puts it back (the tool's own script)
        let state = try await call("""
            globalThis.__crescentSnapshot.hideFixed(true);
            const v = (id) => { const el = document.getElementById(id); return el ? getComputedStyle(el).visibility : ''; };
            const out = { cornerVisible: v('corner'), barVisible: v('bar'), chartVisible: v('chart'), railVisible: v('rail') };
            globalThis.__crescentSnapshot.hideFixed(false);
            out.barAfter = v('bar'); out.chartAfter = v('chart'); out.railAfter = v('rail');
            return JSON.stringify(out);
            """, [:])
        return Reading(pre: pre, raw: raw, page: state, leak: leak)
    }

    // MARK: The desktop tool's cases, run as they are

    /// The helper functions and the case list, cut out of the desktop tool's source.
    private func toolSource(_ from: String, to end: String) throws -> String {
        let tool = try String(contentsOf: root.appendingPathComponent("tools/snapshot-extract-check.mjs"), encoding: .utf8)
        let start = try XCTUnwrap(tool.range(of: from), "the tool has \(from)")
        let stop = try XCTUnwrap(tool.range(of: end, range: start.upperBound..<tool.endIndex), "and \(end) after it")
        return String(tool[start.lowerBound..<stop.lowerBound])
    }

    /// The tool's helpers and cases in a JavaScript context whose `check` records what fails.
    private final class Harness {
        let context: JSContext
        var failures: [String] = []
        var checks = 0
        var current = ""

        init(helpers: String, cases: String) {
            context = JSContext()!
            let check: @convention(block) (JSValue, String) -> Void = { [unowned self] ok, what in
                checks += 1
                if !ok.toBool() { failures.append("\(current): \(what)") }
            }
            context.setObject(check, forKeyedSubscript: "check" as NSString)
            context.exceptionHandler = { [unowned self] _, exception in failures.append("\(current): script error \(exception?.toString() ?? "?")") }
            context.evaluateScript(helpers)
            context.evaluateScript(cases)
        }
    }

    private func harness() throws -> Harness {
        Harness(helpers: try toolSource("// ---- What the writer's strict parser needs ----", to: "// ---- The pages and what each must give ----"),
                cases: try toolSource("const CASES = [", to: "\n];") + "\n];")
    }

    /// The harness sees a failing check (so a pass means something).
    func testTheHarnessSeesAFailingCheck() throws {
        let harness = try harness()
        harness.current = "canary"
        harness.context.evaluateScript("check(true, 'fine'); check(1 === 2, 'a check that must fail')")
        XCTAssertEqual(harness.checks, 2)
        XCTAssertEqual(harness.failures, ["canary: a check that must fail"])
        // and a case of the tool fails on a result that is wrong
        let result = harness.context.evaluateScript("(() => { const r = { title: 'wrong', blocks: [], assets: [] }; const c = CASES[0]; c[2](r, {ok: true}, {}); return true; })()")
        XCTAssertEqual(result?.toBool(), true)
        XCTAssertGreaterThan(harness.failures.count, 1, "the tool's first case fails on a wrong answer")
    }

    func testTheDesktopToolsOwnCasesGiveTheSameResultsHere() async throws {
        let harness = try harness()
        let context = harness.context
        let count = Int(context.evaluateScript("CASES.length")?.toInt32() ?? 0)
        XCTAssertGreaterThan(count, 40, "the tool's list was read")
        func check(_ ok: Bool, _ what: String) { _ = context.objectForKeyedSubscript("check")?.call(withArguments: [ok, what]) }

        for index in 0..<count {
            let entry = try XCTUnwrap(context.evaluateScript("CASES[\(index)]"))
            let file = entry.objectAtIndexedSubscript(0).toString() ?? ""
            let mode = entry.objectAtIndexedSubscript(1).toString() ?? "page"
            harness.current = "\(file) (\(mode))"
            let current = harness.current
            let reading = try await read(file, mode)
            // what the tool also checks of every page: it finishes (here: within the time the phone allows), and `hideFixed(false)` shows the layers again
            check(!reading.raw.isEmpty, "finished within the time limit")
            if let state = try? JSONSerialization.jsonObject(with: Data(reading.page.utf8)) as? [String: Any] {
                if let bar = state["barAfter"] as? String, !bar.isEmpty { check(bar == "visible", "hideFixed(false) shows the page's layers again") }
                if let rail = state["railAfter"] as? String, !rail.isEmpty { check(rail == "visible" && state["chartAfter"] as? String == "visible", "and the rail and its chart") }
            }
            XCTAssertEqual(reading.leak, "undefined", "\(current): the page can't see the extractor")
            context.setObject(reading.raw, forKeyedSubscript: "__raw" as NSString)
            context.setObject(reading.pre, forKeyedSubscript: "__pre" as NSString)
            context.setObject(reading.page, forKeyedSubscript: "__page" as NSString)
            let result = try XCTUnwrap(context.evaluateScript("JSON.parse(__raw)"))
            let pre = try XCTUnwrap(context.evaluateScript("JSON.parse(__pre)"))
            let page = try XCTUnwrap(context.evaluateScript("JSON.parse(__page)"))
            // what the tool checks of every page
            let problems = context.evaluateScript("strict(JSON.parse(__raw))")?.toArray() ?? []
            check(problems.isEmpty, "strict JSON: \(problems.prefix(5))")
            let refused = result.objectForKeyedSubscript("refused")
            if let refused, refused.isObject {
                check((refused.objectForKeyedSubscript("message")?.toString() ?? "").isEmpty == false, "a refusal has its message")
            } else {
                check(pre.objectForKeyedSubscript("ok")?.toBool() == true, "precheck agrees: \(reading.pre)")
                // and the shared writer takes it (the tool's own last check), as the phone will hand it over
                do { _ = try SnapshotCore.write(extract: Data(reading.raw.utf8), images: []) }
                catch let error as SnapshotWriteError { check(false, "the writer accepts it: \(error)") }
                // the phone's own reading of the same answer agrees about assets and refusals
                if let output = try? SnapshotExtractor.parse(reading.raw) {
                    let listed = Int(context.evaluateScript("JSON.parse(__raw).assets.length")?.toInt32() ?? -1)
                    XCTAssertEqual(output.assets.count, listed, "\(current): every asset the extractor listed is understood")
                } else {
                    check(false, "the phone could not read an answer the extractor gave")
                }
            }
            if refused?.isObject == true {
                let phone = (try? SnapshotExtractor.parse(reading.raw)).map { _ in "" } ?? "refused"
                XCTAssertEqual(phone, "refused", "\(current): the phone reads a refusal as one")
            }
            if let fn = entry.objectAtIndexedSubscript(2) { _ = fn.call(withArguments: [result, pre, page]) }
        }
        XCTAssertGreaterThan(harness.checks, count, "the checks ran")
        XCTAssertEqual(harness.failures, [], "\(harness.failures.count) of \(harness.checks) of the desktop tool's checks failed here")
    }

    // MARK: The phone's own path

    /// Everything the extractor makes goes through the whole path on the phone: the extractor, the pictures, the writer; and the copy holds what it should.
    func testAnArticleBecomesACopyThatIsUnderTheCapAndSafe() async throws {
        let view = try await open("article.html", size: CGSize(width: 390, height: 780))
        defer { view.removeFromSuperview() }
        let output = try await SnapshotExtractor.run(in: view, mode: .page)
        let images = await SnapshotShots.capture(output.assets, in: view)
        XCTAssertEqual(images.count, output.assets.count, "every picture the extractor listed was taken")
        let written = try SnapshotCore.write(extract: output.json, images: images)
        let html = String(decoding: written.html, as: UTF8.self)
        XCTAssertLessThan(written.bytes, 10_000_000, "under the cap")
        XCTAssertFalse(html.contains("<script"))
        let withoutLinks = html.replacingOccurrences(of: #"href="[^"]*""#, with: "", options: .regularExpression)
            .replacingOccurrences(of: #"content="[^"]*""#, with: "", options: .regularExpression)
        XCTAssertNil(withoutLinks.firstMatch(of: /https?:\/\/(?!www\.w3\.org)[^\s"'<>)]+/), "no web address outside a link")
        XCTAssertEqual(written.images + written.shots + written.leftOut, output.assets.count, "the screenshots count matches")
        XCTAssertTrue(html.contains("The quiet return of RSS"))
        let info = try XCTUnwrap(try SnapshotCore.inspect(written.html))
        XCTAssertTrue(info.canShow)
        XCTAssertEqual(info.site, "Example Daily")
    }

    func testAPageWithAVideoKeepsItsScreenshots() async throws {
        let view = try await open("video.html", size: CGSize(width: 390, height: 780))
        defer { view.removeFromSuperview() }
        let output = try await SnapshotExtractor.run(in: view, mode: .page)
        let shotAssets = output.assets.filter(\.isShot)
        XCTAssertEqual(shotAssets.count, 2)
        let images = await SnapshotShots.capture(output.assets, in: view)
        let written = try SnapshotCore.write(extract: output.json, images: images)
        XCTAssertEqual(written.shots, shotAssets.count, "the screenshots count matches")
        XCTAssertFalse(String(decoding: written.html, as: UTF8.self).contains("<iframe"))
    }

    /// The fixed header bar is hidden for the screenshots and is back after them.
    func testFixedElementsAreHiddenForTheShotsAndComeBack() async throws {
        let view = try await open("pictures.html")
        defer { view.removeFromSuperview() }
        let output = try await SnapshotExtractor.run(in: view, mode: .page)
        let visibility = { (id: String) async throws -> String in
            try await view.evaluateJavaScript("(() => { const el = document.getElementById('\(id)'); return el ? getComputedStyle(el).visibility : ''; })()") as? String ?? ""
        }
        let before = try await visibility("bar")
        _ = await SnapshotShots.capture(output.assets.filter(\.isShot), in: view)
        let after = try await visibility("bar")
        XCTAssertEqual(before, after, "the page's fixed bar is as it was after the capture")
        XCTAssertNotEqual(after, "hidden")
    }
}

/// Loads an address into a web view and waits for it to finish.
@MainActor
final class URLWaiter: NSObject, WKNavigationDelegate {
    private var continuation: CheckedContinuation<Void, Error>?

    func load(_ url: URL, in view: WKWebView, timeout: Double = 60) async throws {
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            continuation = cont
            view.load(URLRequest(url: url))
            DispatchQueue.main.asyncAfter(deadline: .now() + timeout) { [weak self] in
                self?.continuation?.resume(throwing: URLError(.timedOut))       // a page that never finishes loading is read anyway
                self?.continuation = nil
            }
        }
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) { continuation?.resume(); continuation = nil }
    func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) { continuation?.resume(throwing: error); continuation = nil }
    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) { continuation?.resume(throwing: error); continuation = nil }
}
