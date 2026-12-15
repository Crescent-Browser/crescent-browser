import CrescentCore
import Foundation

/// What the platform hands the snapshot core: the extractor's JSON (docs: native/core/snapshot/README.md, "Input") and the pictures it names.
struct SnapshotInput: Sendable {
    /// The JSON block list, version 1.
    var extract: Data
    var images: [SnapshotImage]
    /// Limits the page needs raised (scanned PDFs keep up to ten page images); nil for the defaults.
    var limits: String? = nil
}

/// A page the phone will not make a snapshot of, with the reason in the app's own words (never the core's code).
struct SnapshotRefusal: Error, Equatable {
    var message: String
}

/// Builds the extractor's JSON for the pages the phone reads itself (PDFs and pictures), which `extract.js` does not see.
enum SnapshotJSON {
    /// `{"v":1,"mode":"page","url":…,"title":…,"site":…,"capturedAt":ms,"notes":[…],"blocks":[…]}` as strict JSON (integers, well-formed strings).
    static func document(url: URL, title: String, site: String, capturedAt: Date, notes: [String], blocks: [[String: Any]]) -> Data {
        var object: [String: Any] = [
            "v": 1,
            "mode": "page",
            "url": url.absoluteString,
            "title": title,
            "capturedAt": Int64((capturedAt.timeIntervalSince1970 * 1000).rounded()),
            "blocks": blocks,
        ]
        if !site.isEmpty { object["site"] = site }
        if !notes.isEmpty { object["notes"] = notes }
        return (try? JSONSerialization.data(withJSONObject: object, options: [.sortedKeys])) ?? Data("{}".utf8)
    }

    static func paragraph(_ text: String) -> [String: Any] { ["t": "p", "c": [text]] }
    static func heading(_ level: Int, _ text: String) -> [String: Any] { ["t": "h\(min(max(level, 1), 6))", "c": [text]] }
    static func shot(id: String, kind: String, alt: String) -> [String: Any] { ["t": "shot", "src": id, "kind": kind, "alt": alt] }
    static func figure(imageID: String, alt: String) -> [String: Any] { ["t": "figure", "c": [["t": "img", "src": imageID, "alt": alt]]] }
}
