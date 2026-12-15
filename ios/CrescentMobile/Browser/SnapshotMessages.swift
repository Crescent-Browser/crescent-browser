import CrescentCore
import Foundation

/// What the snapshot core and the extractor report, in the app's own words. The core's error codes and note codes are for programs; the person sees a
/// sentence.
enum SnapshotMessages {
    /// Why the writer made nothing.
    static func message(for error: SnapshotWriteError) -> String {
        switch error {
        case .badInput: "This page couldn’t be read for a snapshot."
        case .badVersion: "This page can’t be saved by this version of Crescent."
        case .noContent: "There was nothing on this page to keep."
        case .tooLarge: "This page is too large to save a small copy of."
        case .core: "Something went wrong saving this page. Try again."
        }
    }

    /// Why the extractor would not read a page (its refusal `code`), in the app's own words.
    static func message(forExtractorCode code: String) -> String {
        switch code {
        case "game": "Games and Flash can’t be saved."
        case "map": "Maps can’t be saved."
        case "app": "This is an app, not a page, so it can’t be saved."
        case "feed": "This is a feed. Open one post to save it."
        case "changing": "This page keeps changing, so it can’t be saved."
        case "video": "This page is mostly video."
        case "empty": "There’s nothing on this page to save."
        case "no-article": "No article found on this page."
        case "scheme": "Browser pages can’t be saved."
        default: "This page couldn’t be read."
        }
    }

    /// What the copy lost or only half has, as a short phrase for the end of "Snapshot saved to …", or nil when it is all there. `notes` are the codes the
    /// writer reports (`shortened`, `images-left-out`, `images-reduced`, the extractor's `preview`, `pages:50:312`, `images-only`).
    static func phrase(for notes: [String], leftOut: Int = 0) -> String? {
        var parts: [String] = []
        for note in notes {
            if note == "shortened" { parts.append("the text was cut short") }
            else if note == "images-left-out" { parts.append(leftOut > 1 ? "\(leftOut) pictures were left out" : "a picture was left out") }
            else if note == "preview" { parts.append("the page showed only a preview") }
            else if note == "images-only" { parts.append("pages kept as pictures") }
            else if note.hasPrefix("pages:") {
                let numbers = note.split(separator: ":").dropFirst().compactMap { Int($0) }
                if numbers.count == 2 { parts.append("pages 1–\(numbers[0]) of \(numbers[1])") }
            }
        }
        guard !parts.isEmpty else { return nil }
        let text = parts.joined(separator: ", ")
        return text.prefix(1).uppercased() + text.dropFirst()
    }
}
