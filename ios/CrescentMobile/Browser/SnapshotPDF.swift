import CoreGraphics
import CrescentCore
import Foundation
import PDFKit
import UIKit

/// A PDF as a snapshot (docs/page-snapshots.md, sections 2 and 3.4). A PDF is not screenshotted from the viewer: its bytes are read with PDFKit, and the
/// copy holds the text of the first 50 pages as headings and paragraphs, a cover image of page 1 (600 pixels wide), and a picture of a page only where the
/// page has figures the text would lose. A PDF with no text keeps up to ten page images, labelled "images only". There is no text recognition.
enum SnapshotPDF {
    static let maxPages = 50
    /// PDFs of more pages than this, or larger than `maxBytes`, are refused.
    static let maxTotalPages = 1000
    static let maxBytes = 200 * 1024 * 1024
    static let coverWidth = 600
    /// Page pictures the copy keeps (the cover counts), as many as the writer's screenshots.
    static let maxShots = 8
    /// A scanned PDF (under 50 characters a page over its first five pages) keeps this many page pictures, and is refused when longer.
    static let maxScannedPages = 10
    static let scannedCharacters = 50

    static func input(pdf data: Data, url: URL, capturedAt: Date = Date()) -> Result<SnapshotInput, SnapshotRefusal> {
        guard data.count <= maxBytes else { return .failure(.init(message: "This PDF is too large to save a small copy of.")) }
        guard let document = PDFDocument(data: data) else { return .failure(.init(message: "This PDF couldn’t be read.")) }
        if document.isLocked { return .failure(.init(message: "This PDF is locked, so it can’t be saved.")) }
        let total = document.pageCount
        guard total > 0 else { return .failure(.init(message: "This PDF has no pages.")) }
        guard total <= maxTotalPages else { return .failure(.init(message: "This PDF is too large to save a small copy of.")) }

        let title = ((document.documentAttributes?[PDFDocumentAttribute.titleAttribute] as? String) ?? "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let name = title.isEmpty ? url.deletingPathExtension().lastPathComponent.removingPercentEncoding ?? url.lastPathComponent : title
        let shown = min(total, maxPages)
        var notes: [String] = shown < total ? ["pages:\(shown):\(total)"] : []

        // Text first: a PDF without any is read as pictures.
        var pages: [[Line]] = []
        for index in 0..<shown { pages.append(document.page(at: index).map(lines(of:)) ?? []) }
        let characters = pages.prefix(5).map { $0.reduce(0) { $0 + $1.text.count } }
        let scanned = !characters.isEmpty && Double(characters.reduce(0, +)) / Double(characters.count) < Double(scannedCharacters)

        var images: [SnapshotImage] = []
        var blocks: [[String: Any]] = []
        var limits: String?

        func addPicture(page index: Int, id: String, alt: String) -> Bool {
            guard let page = document.page(at: index), let picture = picture(of: page) else { return false }
            images.append(picture.with(id: id))
            blocks.append(SnapshotJSON.shot(id: id, kind: "pdf", alt: alt))
            return true
        }

        if scanned {
            guard total <= maxScannedPages else { return .failure(.init(message: "This PDF is scanned pages with no text, and too long to save.")) }
            notes.append("images-only")
            limits = "{\"maxShots\":\(maxScannedPages)}"
            for index in 0..<shown { _ = addPicture(page: index, id: "p\(index + 1)", alt: "Page \(index + 1) of \(total)") }
            if images.isEmpty { return .failure(.init(message: "This PDF couldn’t be read.")) }
        } else {
            // the cover, then each page's text, with a picture of a page where it has figures (the cover is page 1's)
            _ = addPicture(page: 0, id: "p1", alt: "Page 1 of \(total)")
            for index in 0..<shown {
                if index > 0, images.count < maxShots, let page = document.page(at: index), imageCount(of: page) > 0 {
                    _ = addPicture(page: index, id: "p\(index + 1)", alt: "Page \(index + 1) of \(total)")
                }
                blocks += textBlocks(pages[index])
            }
            if blocks.allSatisfy({ ($0["t"] as? String) == "shot" }) { return .failure(.init(message: "There is no text in this PDF to save.")) }
        }
        let json = SnapshotJSON.document(url: url, title: name, site: URLResolver.displayHost(url), capturedAt: capturedAt, notes: notes, blocks: blocks)
        return .success(SnapshotInput(extract: json, images: images, limits: limits))
    }

    // MARK: Text

    /// One line of a page's text with the size of its type.
    struct Line: Equatable {
        var text: String
        var size: CGFloat
    }

    /// The lines of a page, each with its largest font size (PDFKit gives the page's text with its attributes).
    static func lines(of page: PDFPage) -> [Line] {
        guard let attributed = page.attributedString else {
            return (page.string ?? "").components(separatedBy: .newlines).map { Line(text: $0, size: 0) }
        }
        var result: [Line] = []
        let text = attributed.string as NSString
        text.enumerateSubstrings(in: NSRange(location: 0, length: text.length), options: [.byLines, .substringNotRequired]) { _, range, _, _ in
            var size: CGFloat = 0
            attributed.enumerateAttribute(.font, in: range) { value, _, _ in
                if let font = value as? UIFont { size = max(size, font.pointSize) }
            }
            result.append(Line(text: text.substring(with: range), size: size))
        }
        return result
    }

    /// Headings and paragraphs from a page's lines: a short line set in clearly larger type is a heading; the rest is joined into paragraphs, which end
    /// at a blank line or at a line that stops short of the others and finishes a sentence. A word broken with a hyphen at a line end is joined.
    static func textBlocks(_ lines: [Line]) -> [[String: Any]] {
        let measured = lines.filter { $0.size > 0 && !$0.text.trimmingCharacters(in: .whitespaces).isEmpty }
        let body = mostCommonSize(measured)
        let longest = lines.map { $0.text.count }.max() ?? 0
        var blocks: [[String: Any]] = []
        var paragraph = ""
        func flush() {
            let text = paragraph.trimmingCharacters(in: .whitespacesAndNewlines)
            if !text.isEmpty { blocks.append(SnapshotJSON.paragraph(text)) }
            paragraph = ""
        }
        for line in lines {
            let text = line.text.trimmingCharacters(in: .whitespaces)
            if text.isEmpty { flush(); continue }
            if body > 0, line.size >= body * 1.25, text.count <= 140 {
                flush()
                blocks.append(SnapshotJSON.heading(line.size >= body * 1.8 ? 2 : 3, text))
                continue
            }
            if paragraph.hasSuffix("-"), let next = text.first, next.isLowercase { paragraph.removeLast(); paragraph += text } else if paragraph.isEmpty { paragraph = text } else { paragraph += " " + text }
            let ends = text.last.map { ".!?:”\"".contains($0) } ?? false
            if ends, longest > 0, Double(text.count) < Double(longest) * 0.6 { flush() }
        }
        flush()
        return blocks
    }

    /// The type size most of the page's characters are set in.
    static func mostCommonSize(_ lines: [Line]) -> CGFloat {
        var weight: [Int: Int] = [:]
        for line in lines { weight[Int((line.size * 2).rounded()), default: 0] += line.text.count }
        return CGFloat(weight.max { $0.value < $1.value }?.key ?? 0) / 2
    }

    // MARK: Pictures

    /// A page drawn 600 pixels wide, as RGBA.
    static func picture(of page: PDFPage) -> SnapshotImage? {
        let box = page.bounds(for: .mediaBox)
        // a page that is far taller than wide (a mistake, or an attack) is not drawn: its picture would be hundreds of megapixels
        guard box.width > 0, box.height > 0, box.height / box.width <= 4, box.width / box.height <= 4 else { return nil }
        let size = CGSize(width: CGFloat(coverWidth), height: (CGFloat(coverWidth) * box.height / box.width).rounded())
        let image = page.thumbnail(of: size, for: .mediaBox)
        guard let cg = image.cgImage, let decoded = SnapshotRaster.rgba(from: cg, maxWidth: coverWidth) else { return nil }
        return SnapshotImage(id: "", kind: .graphic, width: decoded.width, height: decoded.height, rgba: decoded.rgba)
    }

    /// How many pictures a page draws (its image objects), which says whether its figures would be lost in the text alone.
    static func imageCount(of page: PDFPage) -> Int {
        guard let reference = page.pageRef, let dictionary = reference.dictionary else { return 0 }
        var resources: CGPDFDictionaryRef?
        guard CGPDFDictionaryGetDictionary(dictionary, "Resources", &resources), let resources else { return 0 }
        var objects: CGPDFDictionaryRef?
        guard CGPDFDictionaryGetDictionary(resources, "XObject", &objects), let objects else { return 0 }
        var count = 0
        withUnsafeMutablePointer(to: &count) { pointer in
            CGPDFDictionaryApplyFunction(objects, { _, object, info in
                var stream: CGPDFStreamRef?
                guard CGPDFObjectGetValue(object, .stream, &stream), let stream, let dictionary = CGPDFStreamGetDictionary(stream) else { return }
                var subtype: UnsafePointer<Int8>?
                if CGPDFDictionaryGetName(dictionary, "Subtype", &subtype), let subtype, String(cString: subtype) == "Image" {
                    info?.assumingMemoryBound(to: Int.self).pointee += 1
                }
            }, pointer)
        }
        return count
    }
}

private extension SnapshotImage {
    func with(id: String) -> SnapshotImage { SnapshotImage(id: id, kind: kind, width: width, height: height, rgba: rgba) }
}
