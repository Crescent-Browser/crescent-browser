import Foundation

/// A page that is a file the web view shows by itself (a PDF, a picture, a video, plain text) rather than a web page. Such a page has no page of its own to
/// offer a download button, so the browser's own bar above it does (`FileBarView`), and so does the page sheet. A file the web view cannot show, or one the
/// server marks as an attachment, is saved at once and never gets here (`TabSession.isDownload`).
struct FilePage: Equatable {
    enum Kind: Equatable { case pdf, image, video, audio, text, other }

    let kind: Kind
    /// What the person would call it: the last part of the address ("report.pdf"), or the site when the address has none.
    let name: String

    var symbol: String {
        switch kind {
        case .pdf: "doc.richtext"
        case .image: "photo"
        case .video: "film"
        case .audio: "waveform"
        case .text: "doc.plaintext"
        case .other: "doc"
        }
    }

    var kindName: String {
        switch kind {
        case .pdf: "PDF"
        case .image: "Image"
        case .video: "Video"
        case .audio: "Audio"
        case .text: "Text file"
        case .other: "File"
        }
    }

    /// The file a page is, or nil for a web page (HTML, XHTML), for a page that has not answered yet, and for an address that is not on the web (the file would
    /// be fetched again to be saved, which only a web address can be).
    static func make(mimeType: String?, url: URL?) -> FilePage? {
        guard let type = mimeType?.lowercased().split(separator: ";").first.map({ $0.trimmingCharacters(in: .whitespaces) }), !type.isEmpty,
              let url, ["http", "https"].contains(url.scheme?.lowercased() ?? "") else { return nil }
        if type == "text/html" || type == "application/xhtml+xml" { return nil }
        let kind: Kind
        switch type {
        case "application/pdf": kind = .pdf
        case _ where type.hasPrefix("image/"): kind = .image
        case _ where type.hasPrefix("video/"): kind = .video
        case _ where type.hasPrefix("audio/"): kind = .audio
        case _ where type.hasPrefix("text/"), "application/json", "application/xml": kind = .text
        default: kind = .other
        }
        let last = url.lastPathComponent.removingPercentEncoding ?? url.lastPathComponent
        let name = last.isEmpty || last == "/" ? (url.host ?? "file") : last
        return FilePage(kind: kind, name: name)
    }
}
