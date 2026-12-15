import WebKit
import XCTest
@testable import Crescent

/// Reader Mode's reading of a page, and the page sheet's zoom steps.
@MainActor
final class PageSheetTests: XCTestCase {
    func testAnArticleIsReadAsTitleAndBlocks() throws {
        let json = #"{"title":"A weekend on the coast path","blocks":[{"k":"h","t":"A weekend on the coast path"},{"k":"p","t":"Two days, forty kilometres, and a pack light enough to forget. The path hugs the cliff and drops to a cove every few hours."},{"k":"li","t":"Start early and carry water for the whole day."},{"k":"q","t":"Book the last night in the village at the end of the line, because the bus does not run late."},{"k":"x","t":"unknown kinds are left out"},{"k":"p","t":"   "}]}"#
        let article = try XCTUnwrap(ReaderArticle.parse(json, site: "example.com"))
        XCTAssertEqual(article.title, "A weekend on the coast path")
        XCTAssertEqual(article.blocks.map(\.kind), [.paragraph, .item, .quote], "the title heading is not repeated; empty and unknown blocks go")
        XCTAssertTrue(article.isReadable)
        XCTAssertNil(ReaderArticle.parse("not json", site: ""))
    }

    func testAPageOfLinksIsNotAnArticle() throws {
        let json = #"{"title":"Menu","blocks":[{"k":"li","t":"Home page of the whole site"},{"k":"li","t":"About this company and team"},{"k":"p","t":"Short."}]}"#
        let article = try XCTUnwrap(ReaderArticle.parse(json, site: "example.com"))
        XCTAssertFalse(article.isReadable, "Reader Mode says it is not available rather than showing a page of links")
    }

    func testTheReaderScriptReadsARealPage() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        let first = String(repeating: "Slow reading stays with you longer than skimming does. ", count: 3)
        let second = String(repeating: "The trick is to make slowing down easy, one page at a time. ", count: 3)
        let html = "<html><head><title>Slow</title></head><body><nav><p>Home · About · Contact us today please</p></nav><article><h1>The case for slow reading</h1><p>\(first)</p><p>\(second)</p><blockquote><p>Leave room for the unexpected, always.</p></blockquote></article><footer><p>Copyright and other things at the end of the page.</p></footer></body></html>"
        session.webView.loadHTMLString(html, baseURL: URL(string: "https://reading.example/")!)
        let deadline = Date().addingTimeInterval(15)
        while session.webView.isLoading || session.webView.title != "Slow" {
            if Date() > deadline { return XCTFail("the page did not load") }
            try await Task.sleep(for: .milliseconds(50))
        }
        let article = try await XCTUnwrapAsync(await ReaderArticle.extract(from: session.webView))
        XCTAssertEqual(article.title, "The case for slow reading")
        XCTAssertEqual(article.site, "reading.example")
        XCTAssertEqual(article.blocks.map(\.kind), [.paragraph, .paragraph, .quote], "the article only: no menu, no footer")
        await wipe(env, profile: space.profileID)
    }

    /// Nested lists and quotes are read once, code keeps its line breaks, a page wrapped in a form (ASP.NET) still reads, and a list
    /// of links is not prose.
    func testTheReaderScriptReadsNestedBlocksOnceAndKeepsCode() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        let para = "A paragraph long enough to count as the prose of a real article, with a full stop. It goes on a little, as articles do."
        let html = """
        <html><head><title>Nest</title></head><body><form><div>
        <article><h1>Nesting</h1><p>\(para) One.</p>
        <ul><li>Outer item<ul><li>2 cups flour</li><li>Inner two</li></ul></li></ul>
        <blockquote><ul><li>Quoted item</li></ul></blockquote>
        <pre>line one
          line two</pre>
        <ul><li><a href="/a">Home</a></li><li><a href="/b">About us and more</a></li></ul>
        <p>\(para) Two.</p></article></div></form></body></html>
        """
        session.webView.loadHTMLString(html, baseURL: URL(string: "https://nest.example/")!)
        let deadline = Date().addingTimeInterval(15)
        while session.webView.isLoading || session.webView.title != "Nest" {
            if Date() > deadline { return XCTFail("the page did not load") }
            try await Task.sleep(for: .milliseconds(50))
        }
        let article = try await XCTUnwrapAsync(await ReaderArticle.extract(from: session.webView))
        let texts = article.blocks.map(\.text)
        XCTAssertEqual(texts.filter { $0.contains("Inner two") }.count, 1, "a nested list is read once: \(texts)")
        XCTAssertTrue(texts.contains("2 cups flour"), "short list items (ingredients) are kept")
        XCTAssertEqual(texts.filter { $0.contains("Quoted item") }.count, 1)
        let code = try XCTUnwrap(article.blocks.first { $0.kind == .code })
        XCTAssertTrue(code.text.contains("\n"), "code keeps its line breaks: \(code.text)")
        XCTAssertFalse(texts.contains("Home"), "a list of links is not prose")
        await wipe(env, profile: space.profileID)
    }

    func testZoomIsPerSiteAndCanBeForgotten() {
        let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
        let zoom = SiteZoom(defaults: defaults)
        XCTAssertEqual(zoom.zoom(for: "example.com"), 1)
        zoom.set(1.5, for: "www.example.com")
        XCTAssertEqual(zoom.zoom(for: "example.com"), 1.5, "www. is the same site")
        XCTAssertEqual(zoom.zoom(for: "other.example"), 1)
        zoom.set(1, for: "example.com")
        XCTAssertNil(defaults.dictionary(forKey: "siteZoom")?["example.com"], "100% is not kept")
        zoom.set(2, for: "a.example")
        zoom.removeAll()
        XCTAssertEqual(zoom.zoom(for: "a.example"), 1, "Clear Browsing Data forgets them")
    }

    func testZoomStepsUpAndDownFromAnyZoom() {
        XCTAssertEqual(PageActionsView.zoomStep(from: 1, direction: 1), 1.15)
        XCTAssertEqual(PageActionsView.zoomStep(from: 1, direction: -1), 0.85)
        XCTAssertEqual(PageActionsView.zoomStep(from: 1.1, direction: 1), 1.15, "a zoom between steps goes to the next one")
        XCTAssertEqual(PageActionsView.zoomStep(from: 1.1, direction: -1), 1)
        XCTAssertEqual(PageActionsView.zoomStep(from: 3, direction: 1), 3, "no further than the last step")
        XCTAssertEqual(PageActionsView.zoomStep(from: 0.5, direction: -1), 0.5)
    }
}

private func XCTUnwrapAsync<T>(_ value: T?, file: StaticString = #filePath, line: UInt = #line) async throws -> T {
    try XCTUnwrap(value, file: file, line: line)
}
