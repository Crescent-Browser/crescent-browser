import CrescentCore
import PDFKit
import UIKit
import XCTest
@testable import Crescent

/// Capture on fixtures that need no web page: a PDF of 3 pages and of 40, one with more than the limit, a scanned one, a picture; and what the writer made
/// of them (docs/page-snapshots-ios.md, section 6): the file is under the cap, no script, no web address outside a link, the screenshots as expected.
@MainActor
final class SnapshotCaptureTests: XCTestCase {
    private let url = URL(string: "https://example.com/files/report.pdf")!

    /// A PDF whose pages each have a heading and paragraphs of text; `figures` lists the pages (1-based) that also draw a picture.
    private func pdf(pages: Int, figures: Set<Int> = [], text: Bool = true) -> Data {
        let bounds = CGRect(x: 0, y: 0, width: 612, height: 792)
        let renderer = UIGraphicsPDFRenderer(bounds: bounds)
        return renderer.pdfData { context in
            for page in 1...pages {
                context.beginPage()
                if text {
                    "Chapter \(page)".draw(in: CGRect(x: 54, y: 54, width: 504, height: 40), withAttributes: [.font: UIFont.boldSystemFont(ofSize: 28)])
                    let body = (1...3).map { "Paragraph \($0) of chapter \(page). The quick brown fox jumps over the lazy dog, and keeps running through the long grass until the end of the line." }
                        .joined(separator: "\n\n")
                    body.draw(in: CGRect(x: 54, y: 110, width: 504, height: 300), withAttributes: [.font: UIFont.systemFont(ofSize: 12)])
                }
                if figures.contains(page) || !text {
                    UIImage.gradient(width: 400, height: 240).draw(in: CGRect(x: 54, y: 440, width: 400, height: 240))
                }
            }
        }
    }

    private func written(_ result: Result<SnapshotInput, SnapshotRefusal>) throws -> (html: String, written: SnapshotWritten, input: SnapshotInput) {
        let input = try result.get()
        let written = try SnapshotCore.write(extract: input.extract, images: input.images, limits: input.limits)
        return (String(decoding: written.html, as: UTF8.self), written, input)
    }

    /// What a copy must never hold: a script, a style from outside, or a web address anywhere but a link's `href`.
    private func assertSafe(_ html: String, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertFalse(html.contains("<script"), "no script", file: file, line: line)
        XCTAssertFalse(html.contains("<iframe"), "no frame", file: file, line: line)
        let withoutLinks = html.replacingOccurrences(of: #"href="[^"]*""#, with: "", options: .regularExpression)
            .replacingOccurrences(of: #"content="[^"]*""#, with: "", options: .regularExpression)             // the meta lines name the source
        let strays = withoutLinks.ranges(of: /https?:\/\/[^\s"'<>)]+/).map { String(withoutLinks[$0]) }.filter { !$0.contains("www.w3.org") }
        XCTAssertEqual(strays, [], "no web address outside a link", file: file, line: line)
    }

    // MARK: PDFs

    func testAPdfOfThreePagesBecomesHeadingsParagraphsAndACover() throws {
        let result = try written(SnapshotPDF.input(pdf: pdf(pages: 3), url: url))
        XCTAssertTrue(result.html.contains("Chapter 1") && result.html.contains("Chapter 3"), "the text of every page")
        XCTAssertTrue(result.html.contains("<h2") || result.html.contains("<h3"), "its large type as headings")
        XCTAssertTrue(result.html.contains("Paragraph 2 of chapter 2"), "and its paragraphs")
        XCTAssertEqual(result.written.shots, 1, "the cover is the only picture of a PDF with no figures")
        XCTAssertLessThan(result.written.bytes, 10_000_000, "under the cap")
        XCTAssertTrue(result.written.notes.isEmpty)
        assertSafe(result.html)
        let info = try XCTUnwrap(try SnapshotCore.inspect(result.written.html))
        XCTAssertEqual(info.source, url.absoluteString)
        XCTAssertEqual(info.title, "report")
    }

    func testAPdfOfFortyPagesIsKeptWholeUnderTheCap() throws {
        let result = try written(SnapshotPDF.input(pdf: pdf(pages: 40), url: url))
        XCTAssertTrue(result.html.contains("Chapter 40"))
        XCTAssertLessThan(result.written.bytes, 10_000_000)
        XCTAssertFalse(result.written.notes.contains { $0.hasPrefix("pages:") }, "nothing was cut")
        assertSafe(result.html)
    }

    func testAPdfOfMoreThanFiftyPagesKeepsTheFirstFiftyAndSaysSo() throws {
        let result = try written(SnapshotPDF.input(pdf: pdf(pages: 60), url: url))
        XCTAssertTrue(result.html.contains("Chapter 50"))
        XCTAssertFalse(result.html.contains("Chapter 51"), "pages 51 on are not kept")
        XCTAssertTrue(result.written.notes.contains("pages:50:60"), "\(result.written.notes)")
        XCTAssertEqual(SnapshotMessages.phrase(for: result.written.notes), "Pages 1–50 of 60")
    }

    func testAPageWithAFigureGetsItsOwnPicture() throws {
        let result = try written(SnapshotPDF.input(pdf: pdf(pages: 3, figures: [2]), url: url))
        XCTAssertEqual(result.written.shots, 2, "the cover, and page 2 where the text would lose its figure")
        XCTAssertEqual(result.input.images.map(\.id), ["p1", "p2"])
        assertSafe(result.html)
    }

    func testAScannedPdfKeepsItsPagesAsPicturesAndSaysSo() throws {
        let result = try written(SnapshotPDF.input(pdf: pdf(pages: 4, text: false), url: url))
        XCTAssertEqual(result.written.shots, 4)
        XCTAssertTrue(result.written.notes.contains("images-only"))
        XCTAssertEqual(SnapshotMessages.phrase(for: result.written.notes), "Pages kept as pictures")
        assertSafe(result.html)
        if case .failure(let refusal) = SnapshotPDF.input(pdf: pdf(pages: 12, text: false), url: url) {
            XCTAssertTrue(refusal.message.contains("scanned"), "a scan of more than ten pages is refused: \(refusal.message)")
        } else {
            XCTFail("twelve scanned pages should be refused")
        }
    }

    func testAPdfPageFarTallerThanWideIsNotDrawn() throws {
        let renderer = UIGraphicsPDFRenderer(bounds: CGRect(x: 0, y: 0, width: 4, height: 6000))
        let tall = renderer.pdfData { context in context.beginPage(); "x".draw(at: .zero, withAttributes: [.font: UIFont.systemFont(ofSize: 3)]) }
        let document = try XCTUnwrap(PDFDocument(data: tall))
        XCTAssertNil(SnapshotPDF.picture(of: try XCTUnwrap(document.page(at: 0))), "hundreds of megapixels are not asked for")
    }

    func testAPdfThatIsNotAPdfIsRefusedInPlainWords() {
        guard case .failure(let refusal) = SnapshotPDF.input(pdf: Data("not a pdf".utf8), url: url) else { return XCTFail("garbage is not a PDF") }
        XCTAssertEqual(refusal.message, "This PDF couldn’t be read.")
    }

    func testHeadingsAndParagraphsAreToldApart() {
        let lines: [SnapshotPDF.Line] = [
            .init(text: "A Title", size: 28),
            .init(text: "The body text runs along the line and wraps onto", size: 12),
            .init(text: "the next one, joining it into one paragraph. A hyphen-", size: 12),
            .init(text: "ated word is joined.", size: 12),
            .init(text: "", size: 0),
            .init(text: "A second paragraph.", size: 12),
        ]
        let blocks = SnapshotPDF.textBlocks(lines)
        XCTAssertEqual(blocks.compactMap { $0["t"] as? String }, ["h2", "p", "p"])
        let texts = blocks.compactMap { ($0["c"] as? [String])?.first }
        XCTAssertEqual(texts[0], "A Title")
        XCTAssertEqual(texts[1], "The body text runs along the line and wraps onto the next one, joining it into one paragraph. A hyphenated word is joined.")
    }

    // MARK: Pictures

    func testAPictureAddressBecomesOneFigure() throws {
        let png = try XCTUnwrap(UIImage.gradient(width: 1600, height: 900).pngData())
        let result = try written(SnapshotImagePage.input(image: png, mimeType: "image/png", url: URL(string: "https://example.com/pics/sunrise%20over%20the%20bay.png")!))
        XCTAssertTrue(result.html.contains("<img"), "one picture")
        XCTAssertEqual(result.input.images.count, 1)
        XCTAssertLessThanOrEqual(result.input.images[0].width, 1000, "scaled to 1000 wide")
        XCTAssertEqual(result.input.images[0].kind, .graphic, "a PNG is tried lossless first")
        XCTAssertTrue(result.html.contains("sunrise over the bay"), "named by its file")
        assertSafe(result.html)
    }

    func testAnUnreadablePictureIsRefused() {
        guard case .failure = SnapshotImagePage.input(image: Data("nope".utf8), mimeType: "image/png", url: URL(string: "https://example.com/a.png")!) else { return XCTFail() }
    }

    func testPixelsAreStraightRGBA() throws {
        // a half-transparent red pixel drawn premultiplied comes out as red with half alpha, not as a darker red
        let space = CGColorSpace(name: CGColorSpace.sRGB)!
        let context = try XCTUnwrap(CGContext(data: nil, width: 2, height: 1, bitsPerComponent: 8, bytesPerRow: 8, space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        context.setFillColor(CGColor(red: 1, green: 0, blue: 0, alpha: 0.5))
        context.fill(CGRect(x: 0, y: 0, width: 1, height: 1))
        let image = try XCTUnwrap(context.makeImage())
        let decoded = try XCTUnwrap(SnapshotRaster.rgba(from: image))
        XCTAssertEqual(decoded.width, 2)
        XCTAssertGreaterThan(decoded.rgba[0], 240, "red stays red")
        XCTAssertEqual(Int(decoded.rgba[3]), 128, accuracy: 2, "with half alpha")
        XCTAssertEqual(Array(decoded.rgba[4..<8]), [0, 0, 0, 0], "a transparent pixel is black and clear")
    }

    func testWideImagesAreScaledTo1000Pixels() throws {
        let image = try XCTUnwrap(UIImage.gradient(width: 3000, height: 1500).cgImage)
        let decoded = try XCTUnwrap(SnapshotRaster.rgba(from: image))
        XCTAssertEqual(decoded.width, 1000)
        XCTAssertEqual(decoded.height, 500)
        XCTAssertEqual(decoded.rgba.count, 1000 * 500 * 4)
    }

    // MARK: Licence

    /// The notice the app shows for libwebp is the one that comes with the vendored copy.
    func testTheLibwebpNoticeIsTheVendoredOne() throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
        let vendored = try String(contentsOf: root.appendingPathComponent("Packages/CrescentCore/Sources/CWebP/LICENSE"), encoding: .utf8)
        func words(_ text: String) -> [Substring] { text.split(whereSeparator: \.isWhitespace) }
        XCTAssertEqual(words(LicensesView.libwebp), words(vendored))
        XCTAssertTrue(LicensesView.libwebp.contains("Copyright (c) 2010, Google Inc."))
    }

    // MARK: Words

    func testTheCoresCodesAreSaidInPlainWords() {
        for error in [SnapshotWriteError.badInput, .badVersion, .noContent, .tooLarge, .core("INTERNAL")] {
            let text = SnapshotMessages.message(for: error)
            XCTAssertFalse(text.isEmpty)
            XCTAssertFalse(text.contains("_"), "a sentence, not a code: \(text)")
        }
        XCTAssertNil(SnapshotMessages.phrase(for: []))
        XCTAssertEqual(SnapshotMessages.phrase(for: ["shortened"]), "The text was cut short")
        XCTAssertEqual(SnapshotMessages.phrase(for: ["images-left-out"], leftOut: 3), "3 pictures were left out")
        XCTAssertEqual(SnapshotMessages.phrase(for: ["preview", "shortened"]), "The page showed only a preview, the text was cut short")
        XCTAssertNil(SnapshotMessages.phrase(for: ["images-reduced"]), "nothing is missing then")
    }
}

private extension UIImage {
    /// A colour gradient with some structure, so a picture does not compress to nothing.
    static func gradient(width: Int, height: Int) -> UIImage {
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        return UIGraphicsImageRenderer(size: CGSize(width: width, height: height), format: format).image { context in
            let colors = [UIColor.systemTeal.cgColor, UIColor.systemIndigo.cgColor, UIColor.systemPink.cgColor] as CFArray
            let gradient = CGGradient(colorsSpace: CGColorSpaceCreateDeviceRGB(), colors: colors, locations: [0, 0.5, 1])!
            context.cgContext.drawLinearGradient(gradient, start: .zero, end: CGPoint(x: width, y: height), options: [])
            UIColor.white.withAlphaComponent(0.6).setFill()
            for n in stride(from: 0, to: width, by: 80) { context.fill(CGRect(x: n, y: 0, width: 4, height: height)) }
        }
    }
}
