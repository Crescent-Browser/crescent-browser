import XCTest
@testable import Crescent

/// Which pages are files the browser shows by itself (and so get a Download bar), and what the bar calls them.
final class FilePageTests: XCTestCase {
    private func file(_ type: String?, _ address: String) -> FilePage? { FilePage.make(mimeType: type, url: URL(string: address)) }

    func testAPdfIsAFileNamedByTheLastPartOfItsAddress() {
        let pdf = file("application/pdf", "https://file-examples.com/storage/fe/2017/10/Field%20notes.pdf?x=1")
        XCTAssertEqual(pdf?.kind, .pdf)
        XCTAssertEqual(pdf?.name, "Field notes.pdf", "the name is decoded, and has no query")
        XCTAssertEqual(pdf?.kindName, "PDF")
    }

    func testPicturesVideoAudioAndTextAreFilesToo() {
        XCTAssertEqual(file("image/png", "https://a.example/p.png")?.kind, .image)
        XCTAssertEqual(file("video/mp4", "https://a.example/v.mp4")?.kind, .video)
        XCTAssertEqual(file("audio/mpeg", "https://a.example/s.mp3")?.kind, .audio)
        XCTAssertEqual(file("text/plain; charset=utf-8", "https://a.example/readme.txt")?.kind, .text, "a type with parameters is read by its first part")
        XCTAssertEqual(file("application/json", "https://a.example/data.json")?.kind, .text)
        XCTAssertEqual(file("application/zip", "https://a.example/a.zip")?.kind, .other)
    }

    func testAWebPageIsNotAFile() {
        XCTAssertNil(file("text/html", "https://a.example/"))
        XCTAssertNil(file("text/html; charset=UTF-8", "https://a.example/page"))
        XCTAssertNil(file("application/xhtml+xml", "https://a.example/page"))
        XCTAssertNil(file("TEXT/HTML", "https://a.example/page"), "the type is not case sensitive")
    }

    func testAPageThatHasNotAnsweredYetOrIsNotOnTheWebIsNotOffered() {
        XCTAssertNil(file(nil, "https://a.example/x.pdf"), "no type yet")
        XCTAssertNil(file("", "https://a.example/x.pdf"))
        XCTAssertNil(file("application/pdf", "file:///tmp/x.pdf"), "only a web address can be fetched again to be saved")
        XCTAssertNil(file("application/pdf", "blob:https://a.example/1234"))
        XCTAssertNil(FilePage.make(mimeType: "application/pdf", url: nil))
    }

    func testAnAddressWithNoFileNameIsNamedAfterItsSite() {
        XCTAssertEqual(file("application/pdf", "https://reports.example/")?.name, "reports.example")
        XCTAssertEqual(file("image/svg+xml", "https://a.example/logo.svg")?.name, "logo.svg")
    }
}
