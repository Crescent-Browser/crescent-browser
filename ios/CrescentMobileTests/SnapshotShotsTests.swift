import CrescentCore
import UIKit
import WebKit
import XCTest
@testable import Crescent

/// Screenshots of parts of a page, scrolled and put together (the extractor's assets), and the reading of the extractor's answer.
@MainActor
final class SnapshotShotsTests: XCTestCase {
    /// A page of twelve bands, 100 CSS pixels tall each, every band its own colour (and, when asked, a red bar fixed to the top of the screen).
    private func bandsPage(fixedBar: Bool = false) -> String {
        let bands = (0..<12).map { n in "<div style=\"height:100px;background:rgb(\(n * 20),\(255 - n * 20),128)\"></div>" }.joined()
        return """
        <!doctype html><html><head><meta name="viewport" content="width=device-width, initial-scale=1">
        <style>body{margin:0}.bar{position:fixed;top:0;left:0;right:0;height:60px;background:#f00}</style></head>
        <body>\(fixedBar ? "<div class=\"bar\" id=\"bar\"></div>" : "")\(bands)</body></html>
        """
    }

    private func window() throws -> UIWindow {
        let scene = try XCTUnwrap(UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first)
        return try XCTUnwrap(scene.windows.first { $0.isKeyWindow } ?? scene.windows.first)
    }

    private func loaded(_ html: String, size: CGSize = CGSize(width: 390, height: 700), ignoringSafeArea: Bool = true) async throws -> WKWebView {
        let configuration = WKWebViewConfiguration()
        let view = WKWebView(frame: CGRect(origin: .zero, size: size), configuration: configuration)
        // the browser's own web views ignore the safe area; a bare one keeps an inset at the top, which the capture must allow for too
        if ignoringSafeArea { view.scrollView.contentInsetAdjustmentBehavior = .never }
        try window().addSubview(view)
        let waiter = LoadWaiter()
        view.navigationDelegate = waiter
        try await waiter.load(html, in: view)
        try await Task.sleep(for: .milliseconds(300))
        return view
    }

    /// The colour at CSS pixel `y` of an asset picture that starts at `top` and is `height` CSS pixels tall.
    private func colour(_ image: SnapshotImage, atCSS y: Double, top: Double, height: Double) -> (Int, Int, Int) {
        let row = min(image.height - 1, Int((y - top) / height * Double(image.height)))
        let i = (row * image.width + image.width / 2) * 4
        return (Int(image.rgba[i]), Int(image.rgba[i + 1]), Int(image.rgba[i + 2]))
    }

    func testAPartTallerThanTheScreenIsPutTogetherFromSeveralScreens() async throws {
        let view = try await loaded(bandsPage())
        defer { view.removeFromSuperview() }
        // from 150 to 1050: nine bands, more than a screen of 700 points
        let asset = SnapshotExtractor.Asset(id: "s1", isShot: true, kind: .graphic, rect: CGRect(x: 0, y: 150, width: 390, height: 900))
        let images = await SnapshotShots.capture([asset], in: view)
        let image = try XCTUnwrap(images.first)
        XCTAssertEqual(image.id, "s1")
        XCTAssertEqual(image.kind, .graphic)
        XCTAssertLessThanOrEqual(image.width, 1000)
        XCTAssertEqual(Double(image.height) / Double(image.width), 900.0 / 390.0, accuracy: 0.02, "the shape of the rectangle")
        // just inside both edges of every band the rectangle covers: a picture put together a few CSS pixels out would show the neighbour band
        for band in 1...10 {
            for y in [Double(band) * 100 + 6, Double(band) * 100 + 94] {
                guard y > 150, y < 1050 else { continue }
                let (r, g, b) = colour(image, atCSS: y, top: 150, height: 900)
                XCTAssertEqual(r, band * 20, accuracy: 4, "band \(band) red, at CSS \(y)")
                XCTAssertEqual(g, 255 - band * 20, accuracy: 4, "band \(band) green, at CSS \(y)")
                XCTAssertEqual(b, 128, accuracy: 4)
            }
        }
    }

    /// A web view that keeps the safe-area inset at its top (as a bare one does): the capture takes the page from below it.
    func testAWebViewThatKeepsItsSafeAreaInsetIsStitchedRightToo() async throws {
        let view = try await loaded(bandsPage(), ignoringSafeArea: false)
        defer { view.removeFromSuperview() }
        let asset = SnapshotExtractor.Asset(id: "s1", isShot: true, kind: .graphic, rect: CGRect(x: 0, y: 150, width: 390, height: 900))
        let images = await SnapshotShots.capture([asset], in: view)
        let image = try XCTUnwrap(images.first)
        for band in 1...10 {
            for y in [Double(band) * 100 + 6, Double(band) * 100 + 94] {
                guard y > 150, y < 1050 else { continue }
                let (r, g, _) = colour(image, atCSS: y, top: 150, height: 900)
                XCTAssertEqual(r, band * 20, accuracy: 4, "band \(band) red, at CSS \(y) (inset \(view.scrollView.adjustedContentInset.top))")
                XCTAssertEqual(g, 255 - band * 20, accuracy: 4)
            }
        }
    }

    func testThePageIsWhereItWasAndTouchWorksAgain() async throws {
        let view = try await loaded(bandsPage())
        defer { view.removeFromSuperview() }
        let before = view.scrollView.contentOffset
        let asset = SnapshotExtractor.Asset(id: "s1", isShot: true, kind: .photo, rect: CGRect(x: 0, y: 0, width: 390, height: 120))
        let images = await SnapshotShots.capture([asset], in: view)
        XCTAssertEqual(images.count, 1)
        XCTAssertEqual(view.scrollView.contentOffset.y, before.y, accuracy: 1, "the page is back where it was")
        XCTAssertTrue(view.isUserInteractionEnabled, "and the finger is back on it")
    }

    func testSeveralAssetsOnTheSameScreensEachGetTheirOwnPicture() async throws {
        let view = try await loaded(bandsPage())
        defer { view.removeFromSuperview() }
        let a = SnapshotExtractor.Asset(id: "i1", isShot: false, kind: .photo, rect: CGRect(x: 0, y: 200, width: 390, height: 100))
        let b = SnapshotExtractor.Asset(id: "i2", isShot: false, kind: .graphic, rect: CGRect(x: 0, y: 800, width: 390, height: 100))
        let images = await SnapshotShots.capture([a, b], in: view)
        XCTAssertEqual(images.map(\.id), ["i1", "i2"])
        let first = try XCTUnwrap(images.first), second = try XCTUnwrap(images.last)
        XCTAssertEqual(colour(first, atCSS: 250, top: 200, height: 100).0, 40, accuracy: 4, "band 2")
        XCTAssertEqual(colour(second, atCSS: 850, top: 800, height: 100).0, 160, accuracy: 4, "band 8")
        XCTAssertEqual(first.kind, .photo)
        XCTAssertEqual(second.kind, .graphic)
    }

    // MARK: The extractor's answer

    func testTheExtractorsRefusalAndAssetsAreRead() throws {
        XCTAssertThrowsError(try SnapshotExtractor.parse(#"{"v":1,"refused":{"code":"feed","message":"This is a feed. Open one post to save it."}}"#)) {
            XCTAssertEqual($0 as? SnapshotExtractor.Refused, .init(code: "feed"))
        }
        XCTAssertThrowsError(try SnapshotExtractor.parse("not json")) { XCTAssertEqual($0 as? SnapshotExtractor.Refused, .init(code: "error")) }
        let output = try SnapshotExtractor.parse("""
        {"v":1,"mode":"page","url":"https://example.com/","title":"T","capturedAt":1,"blocks":[],"readerAvailable":true,
         "assets":[{"id":"i1","type":"image","kind":"photo","url":"https://example.com/a.jpg","rect":[0,120,390,260],"natural":[1200,800]},
                   {"id":"s1","type":"shot","kind":"graphic","rect":[10,900,300,200]},
                   {"id":"bad","type":"shot","kind":"graphic","rect":[10,900,0,200]}]}
        """)
        XCTAssertTrue(output.readerAvailable)
        XCTAssertEqual(output.assets.map(\.id), ["i1", "s1"], "an empty rectangle is no asset")
        XCTAssertEqual(output.assets[0].rect, CGRect(x: 0, y: 120, width: 390, height: 260))
        XCTAssertFalse(output.assets[0].isShot)
        XCTAssertEqual(output.assets[0].kind, .photo)
        XCTAssertTrue(output.assets[1].isShot)
        XCTAssertEqual(output.assets[1].kind, .graphic, "graphic is the core's lossless-first kind")
        XCTAssertEqual(String(decoding: output.json, as: UTF8.self).contains("\"assets\""), true, "the JSON is passed on as the extractor made it")
    }

    func testEveryRefusalCodeHasItsOwnWords() {
        for code in ["game", "map", "app", "feed", "changing", "video", "empty", "no-article", "scheme", "error", "something-new"] {
            let text = SnapshotMessages.message(forExtractorCode: code)
            XCTAssertFalse(text.isEmpty)
            XCTAssertFalse(text.contains("-"), "a sentence, not a code: \(text)")
        }
        XCTAssertEqual(SnapshotMessages.message(forExtractorCode: "no-article"), "No article found on this page.")
        XCTAssertEqual(SnapshotMessages.message(forExtractorCode: "something-new"), SnapshotMessages.message(forExtractorCode: "error"))
    }
}

/// Where the bytes of a PDF or a picture come from.
@MainActor
final class SnapshotResourceTests: XCTestCase {
    private func pdfBytes() -> Data {
        UIGraphicsPDFRenderer(bounds: CGRect(x: 0, y: 0, width: 612, height: 792)).pdfData { context in
            context.beginPage()
            "Chapter 1".draw(at: CGPoint(x: 54, y: 54), withAttributes: [.font: UIFont.boldSystemFont(ofSize: 28)])
        }
    }

    func testThePdfBytesComeFromTheWebViewOrAFetchWithNoCookies() async throws {
        let bytes = pdfBytes()
        let server = try LocalServer()
        server.route = { path in path == "/a.pdf" ? ("application/pdf", bytes) : nil }
        try await server.start()
        defer { server.stop() }
        let view = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 700), configuration: WKWebViewConfiguration())
        let scene = try XCTUnwrap(UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first)
        try XCTUnwrap(scene.windows.first).addSubview(view)
        defer { view.removeFromSuperview() }
        let waiter = URLWaiter()
        view.navigationDelegate = waiter
        try await waiter.load(server.url("/a.pdf"), in: view)
        // the web view's own archive of a PDF is a page about the file, not the file
        let archived = await SnapshotTaker.archivedMainResource(of: view)
        XCTAssertFalse(archived.map { SnapshotTaker.looksLike(.pdf, $0) } ?? false, "so the file is fetched instead")
        let fetched = try await SnapshotTaker.fetchWithoutCookies(server.url("/a.pdf"), maxBytes: 10_000_000, tooLarge: "too large")
        XCTAssertEqual(fetched, bytes, "an ephemeral fetch gives the file as it is")
        XCTAssertTrue(String(decoding: fetched.prefix(5), as: UTF8.self) == "%PDF-")
        XCTAssertTrue(SnapshotTaker.looksLike(.pdf, bytes))
        XCTAssertFalse(SnapshotTaker.looksLike(.pdf, Data("<html>a login page</html>".utf8)), "a sign-in page is not the file")
        XCTAssertFalse(SnapshotTaker.looksLike(.image, Data("nope".utf8)))
    }
}


/// What a capture does not do: wait for ever, or send the person's cookies, or read a picture at screen size when the page has it whole.
@MainActor
final class SnapshotBoundsTests: XCTestCase {
    private func window() throws -> UIWindow {
        let scene = try XCTUnwrap(UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first)
        return try XCTUnwrap(scene.windows.first { $0.isKeyWindow } ?? scene.windows.first)
    }

    func testAnOperationThatNeverAnswersIsGivenUpOn() async {
        let started = Date()
        let late: Int? = await SnapshotExtractor.within(0.3) { try? await Task.sleep(for: .seconds(30)); return 1 }
        XCTAssertNil(late)
        XCTAssertLessThan(Date().timeIntervalSince(started), 3)
        let quick: Int? = await SnapshotExtractor.within(5) { 7 }
        XCTAssertEqual(quick, 7)
    }

    func testAPageThatIsNotOnScreenDoesNotHoldTheCapture() async throws {
        // a web view that is in no window never draws a frame: the capture gives up instead of waiting
        let view = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 700), configuration: WKWebViewConfiguration())
        let waiter = LoadWaiter()
        view.navigationDelegate = waiter
        try await waiter.load("<html><body style='height:3000px'>long</body></html>", in: view)
        let asset = SnapshotExtractor.Asset(id: "s1", isShot: true, kind: .photo, rect: CGRect(x: 0, y: 0, width: 300, height: 200))
        let started = Date()
        let images = await SnapshotShots.capture([asset], in: view, images: 4, screenshots: 4)
        XCTAssertTrue(images.isEmpty)
        XCTAssertLessThan(Date().timeIntervalSince(started), 12, "and it came back")
        XCTAssertTrue(view.isUserInteractionEnabled, "with the finger back on the page")
    }

    func testAPageImageIsReadAtItsNaturalSizeNotAsItIsDrawn() async throws {
        let server = try LocalServer()
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1                                              // 800 x 450 pixels, not points
        let png = UIGraphicsImageRenderer(size: CGSize(width: 800, height: 450), format: format).pngData { context in
            UIColor.systemOrange.setFill(); context.fill(CGRect(x: 0, y: 0, width: 800, height: 450))
        }
        server.route = { path in path == "/pic.png" ? ("image/png", png) : nil }
        try await server.start()
        defer { server.stop() }
        let configuration = WKWebViewConfiguration()
        let view = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 700), configuration: configuration)
        try window().addSubview(view)
        defer { view.removeFromSuperview() }
        let waiter = URLWaiter()
        view.navigationDelegate = waiter
        let address = server.url("/pic.png").absoluteString
        // the picture is drawn small (100 x 56) on a page of the same origin
        server.route = { path in
            if path == "/pic.png" { return ("image/png", png) }
            if path == "/page.html" { return ("text/html", Data("<html><body><img src='\(address)' width=100 height=56></body></html>".utf8)) }
            return nil
        }
        try await waiter.load(server.url("/page.html"), in: view)
        try await Task.sleep(for: .milliseconds(500))
        let asset = SnapshotExtractor.Asset(id: "i1", isShot: false, kind: .graphic, rect: CGRect(x: 8, y: 8, width: 100, height: 56), url: address)
        let image = await SnapshotImageSource.image(for: asset, in: view, deadline: Date().addingTimeInterval(10))
        let picture = try XCTUnwrap(image)
        XCTAssertEqual(picture.width, 800, "the picture as the page has it, not the 100 points it is drawn at")
        XCTAssertEqual(picture.kind, .graphic)
        XCTAssertTrue(server.hits.contains("/pic.png"))
    }

    func testAFetchSendsNoCookiesAndStopsAtItsLimit() async throws {
        let server = try LocalServer()
        try await server.start()
        defer { server.stop() }
        // the person has a cookie for this address
        let view = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 700), configuration: WKWebViewConfiguration())
        let waiter = URLWaiter()
        view.navigationDelegate = waiter
        try await waiter.load(server.url("/set?token=secret"), in: view)
        try await waiter.load(server.url("/echo"), in: view)
        let own = try await view.evaluateJavaScript("document.title") as? String
        XCTAssertEqual(own, "cookies:token=secret", "the page itself carries the cookie (so the check can tell)")
        let data = try await SnapshotTaker.fetchWithoutCookies(server.url("/echo"), maxBytes: 100_000, tooLarge: "big")
        XCTAssertTrue(String(decoding: data, as: UTF8.self).contains("<title>cookies:</title>"), "the fetch sent none")
        do {
            _ = try await SnapshotTaker.fetchWithoutCookies(server.url("/blob"), maxBytes: 1000, tooLarge: "too big")
            XCTFail("2 KB over a 1 KB limit")
        } catch let refusal as SnapshotRefusal {
            XCTAssertEqual(refusal.message, "too big")
        }
    }

    func testAFragmentOfAPdfIsStillThePdf() {
        let plain = URL(string: "https://example.com/paper.pdf?x=1")!
        XCTAssertEqual(TabSession.withoutFragment(URL(string: "https://example.com/paper.pdf?x=1#page=3")!), plain)
        XCTAssertEqual(TabSession.withoutFragment(plain), plain)
    }

    func testAPdfTabKnowsItIsOneAfterGoingBackToIt() async throws {
        let pdf = UIGraphicsPDFRenderer(bounds: CGRect(x: 0, y: 0, width: 612, height: 792)).pdfData { $0.beginPage() }
        let server = try LocalServer()
        server.route = { path in
            if path == "/a.pdf" { return ("application/pdf", pdf) }
            if path == "/b.html" { return ("text/html", Data("<html><head><title>b</title></head><body>b</body></html>".utf8)) }
            return nil
        }
        try await server.start()
        defer { server.stop() }
        let session = TabSession(nodeID: UUID(), profileID: UUID(), configuration: WKWebViewConfiguration())
        try window().addSubview(session.webView)
        session.webView.frame = CGRect(x: 0, y: 0, width: 390, height: 700)
        defer { session.webView.removeFromSuperview() }
        func settle(_ url: URL) async throws {
            for _ in 0..<100 {
                try await Task.sleep(for: .milliseconds(100))
                if !session.webView.isLoading, session.webView.url == url { return }
            }
            XCTFail("never settled on \(url)")
        }
        session.load(server.url("/a.pdf")); try await settle(server.url("/a.pdf"))
        XCTAssertEqual(session.mimeType, "application/pdf")
        session.load(server.url("/b.html")); try await settle(server.url("/b.html"))
        XCTAssertEqual(session.mimeType, "text/html", "the page now shown, not the last one")
        session.goBack(); try await settle(server.url("/a.pdf"))
        XCTAssertEqual(session.mimeType, "application/pdf", "and Back to the PDF still knows it is one")
    }
}
