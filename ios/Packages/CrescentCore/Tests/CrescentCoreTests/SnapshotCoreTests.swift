import XCTest
@testable import CrescentCore

/// The snapshot core through its Swift face: the writer with the real libwebp, and the check of a saved file.
final class SnapshotCoreTests: XCTestCase {
    private func json(_ blocks: String, extra: String = "") -> Data {
        Data("""
        {"v":1,"mode":"page","url":"https://example.com/posts/rss","title":"The quiet return of RSS","site":"Example","capturedAt":1764151200000\(extra),"blocks":\(blocks)}
        """.utf8)
    }

    /// A flat-colour picture (a graphic) and a noisy one (a photo).
    private func image(_ id: String, _ kind: SnapshotImage.Kind, width: Int = 64, height: Int = 48) -> SnapshotImage {
        var pixels = Data(count: width * height * 4)
        pixels.withUnsafeMutableBytes { raw in
            let p = raw.bindMemory(to: UInt8.self)
            for y in 0..<height { for x in 0..<width {
                let i = (y * width + x) * 4
                if kind == .graphic { p[i] = 40; p[i + 1] = 90; p[i + 2] = 200 } else { p[i] = UInt8((x * 7 + y * 3) & 255); p[i + 1] = UInt8((x * 3 + y * 11) & 255); p[i + 2] = UInt8((x ^ y) & 255) }
                p[i + 3] = 255
            } }
        }
        return SnapshotImage(id: id, kind: kind, width: width, height: height, rgba: pixels)
    }

    func testTheInterfaceIsTheOneThisBuildWasMadeFor() {
        XCTAssertEqual(SnapshotCore.abiVersion, 1)
        XCTAssertEqual(SnapshotCore.formatVersion.major, 1)
    }

    func testAPageBecomesASnapshotThatSaysWhatItIs() throws {
        let blocks = """
        [{"t":"p","c":["Feeds never went away. ",{"t":"a","href":"https://example.com/feeds","c":["A new wave"]}," of readers."]},
         {"t":"figure","c":[{"t":"img","src":"i1","alt":"A feed reader"},{"t":"figcaption","c":["The reader"]}]},
         {"t":"shot","src":"s1","kind":"chart","alt":"A chart"}]
        """
        let written = try SnapshotCore.write(extract: json(blocks), images: [image("i1", .photo), image("s1", .graphic)])
        let html = String(decoding: written.html, as: UTF8.self)
        XCTAssertTrue(html.contains("<meta name=\"crescent-snapshot\" content=\"1.0\">"))
        XCTAssertTrue(html.contains("data:image/webp;base64,"), "pictures are WebP, encoded by libwebp")
        XCTAssertTrue(html.contains("target=\"_blank\""), "a link opens a new tab")
        XCTAssertFalse(html.contains("<script"), "no script")
        XCTAssertEqual(written.images, 1)
        XCTAssertEqual(written.shots, 1)
        XCTAssertEqual(written.bytes, written.html.count)

        let info = try XCTUnwrap(try SnapshotCore.inspect(written.html))
        XCTAssertTrue(info.canShow)
        XCTAssertEqual(info.major, 1)
        XCTAssertEqual(info.source, "https://example.com/posts/rss")
        XCTAssertEqual(info.site, "Example")
        XCTAssertEqual(info.title, "The quiet return of RSS")
        XCTAssertEqual(info.mode, "page")
    }

    func testAnythingFromThePageThatTriesToBeMarkupIsText() throws {
        let hostile = #"<img src=x onerror=alert(1)><script>alert(2)</script>"#
        let blocks = #"[{"t":"p","c":["\#(hostile.replacingOccurrences(of: "\"", with: "\\\""))",{"t":"a","href":"javascript:alert(3)","c":["click"]}]}]"#
        let written = try SnapshotCore.write(extract: json(blocks), images: [])
        let html = String(decoding: written.html, as: UTF8.self)
        XCTAssertFalse(html.contains("<script>alert"))
        XCTAssertFalse(html.contains("<img src=x"))
        XCTAssertFalse(html.contains("javascript:"), "a link that is not http, https or mailto is dropped")
        XCTAssertTrue(html.contains("&lt;script&gt;"), "and what was written stays as text")
    }

    func testRefusalsComeBackAsErrors() throws {
        XCTAssertThrowsError(try SnapshotCore.write(extract: Data("not json".utf8), images: [])) { XCTAssertEqual($0 as? SnapshotWriteError, .badInput) }
        let newer = Data(#"{"v":99,"url":"https://example.com/","title":"t","capturedAt":1,"blocks":[{"t":"p","c":["x"]}]}"#.utf8)
        XCTAssertThrowsError(try SnapshotCore.write(extract: newer, images: [])) { XCTAssertEqual($0 as? SnapshotWriteError, .badVersion) }
        XCTAssertThrowsError(try SnapshotCore.write(extract: json("[]"), images: [])) { XCTAssertEqual($0 as? SnapshotWriteError, .noContent) }
        // a picture the JSON names but was not passed is not a page: it is left out, and its place says so
        let lost = try SnapshotCore.write(extract: json(#"[{"t":"p","c":["Text"]},{"t":"figure","c":[{"t":"img","src":"missing","alt":"x"}]}]"#), images: [])
        XCTAssertFalse(String(decoding: lost.html, as: UTF8.self).contains("<img"))
        // a picture whose pixels are not width × height × 4 never reaches the core
        let short = SnapshotImage(id: "i1", kind: .photo, width: 10, height: 10, rgba: Data(count: 12))
        XCTAssertThrowsError(try SnapshotCore.write(extract: json("[]"), images: [short])) { XCTAssertEqual($0 as? SnapshotWriteError, .badInput) }
    }

    func testANewerFileSaysItNeedsANewerCrescentAndAStrangerIsNotASnapshot() throws {
        let written = try SnapshotCore.write(extract: json(#"[{"t":"p","c":["Hello"]}]"#), images: [])
        let newer = String(decoding: written.html, as: UTF8.self).replacingOccurrences(of: "content=\"1.0\"", with: "content=\"2.0\"")
        let info = try XCTUnwrap(try SnapshotCore.inspect(Data(newer.utf8)))
        XCTAssertEqual(info.major, 2)
        XCTAssertFalse(info.canShow, "a newer major version needs a newer Crescent")
        XCTAssertNil(try SnapshotCore.inspect(Data("<html><body>hi</body></html>".utf8)))
        XCTAssertNil(try SnapshotCore.inspect(Data()))
    }

    func testTheSizeCapReducesBeforeItRefuses() throws {
        // twenty photos with a small file cap (64 KB is the lowest the interface takes): the writer gives up quality, then pictures, and says so
        let many = (1...20).map { image("i\($0)", .photo, width: 400, height: 300) }
        let blocks = "[" + (1...20).map { #"{"t":"figure","c":[{"t":"img","src":"i\#($0)","alt":"x"}]}"# }.joined(separator: ",") + "]"
        let written = try SnapshotCore.write(extract: json(blocks), images: many, limits: #"{"maxBytes":70000}"#)
        XCTAssertLessThanOrEqual(written.bytes, 70_000)
        XCTAssertFalse(written.notes.isEmpty, "what was given up is reported: \(written.notes)")
    }
}
