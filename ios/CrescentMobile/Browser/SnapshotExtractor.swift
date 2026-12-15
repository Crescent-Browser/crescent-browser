import CoreGraphics
import CrescentCore
import Foundation
import WebKit

/// The shared extractor (`native/core/snapshot/extract.js`, docs/page-snapshots.md section 4) on the page a web view shows. The script is bundled as it is, one
/// copy for both apps, and run in a `WKContentWorld` of its own: the page can neither see it nor change what it reads.
///
/// Evaluating the file defines `__crescentSnapshot` in that world: `precheck()`, `run({mode})` (a promise of the writer's JSON, with the `assets` the app
/// must supply, or a refusal) and `hideFixed(bool)`.
@MainActor
enum SnapshotExtractor {
    static let world = WKContentWorld.world(name: "com.crescentbrowser.ios.snapshot-extractor")
    /// The longest a page may take to read (the extractor's own limits add up to well under this).
    static let timeout: Duration = .seconds(30)

    /// The extractor's quick look at a page: whether a snapshot can be taken, and whether Reader has an article.
    struct Check: Equatable {
        var ok: Bool
        var code: String
        var readerAvailable: Bool
    }

    /// A part of the page the app supplies a picture of: a page image (`type` "image") or a screenshot of what is not text (`type` "shot").
    struct Asset: Equatable {
        var id: String
        var isShot: Bool
        var kind: SnapshotImage.Kind
        /// Where it is, in CSS pixels from the top left of the document.
        var rect: CGRect
        /// A page image's address (the picture itself is read from the page or fetched, and only screenshotted when neither works).
        var url: String? = nil
    }

    struct Output {
        /// The writer's input, exactly as the extractor returned it (the writer ignores the extractor's additions).
        var json: Data
        var assets: [Asset]
        var readerAvailable: Bool
    }

    /// Why the extractor would not read a page: its refusal code (`game`, `map`, `app`, `feed`, `changing`, `video`, `empty`, `no-article`, `scheme`, `error`).
    struct Refused: Error, Equatable {
        var code: String
    }

    /// Lets the first of two tasks answer, and the second find it too late.
    @MainActor
    private final class Race {
        private var done = false
        func finish(_ value: String?, _ continuation: CheckedContinuation<String?, Never>) {
            guard !done else { return }
            done = true
            continuation.resume(returning: value)
        }
    }

    /// The bundled script.
    static var source: String? {
        Bundle.main.url(forResource: "extract", withExtension: "js").flatMap { try? String(contentsOf: $0, encoding: .utf8) }
    }

    /// Defines the extractor in the page's world if it is not there yet (a new page starts without it). False when it could not be loaded.
    static func ensureLoaded(in webView: WKWebView) async -> Bool {
        let there = try? await webView.evaluateJavaScript("typeof globalThis.__crescentSnapshot === 'object'", in: nil, contentWorld: world) as? Bool
        if there == true { return true }
        guard let source, !source.isEmpty else { return false }
        return (try? await webView.evaluateJavaScript(source, in: nil, contentWorld: world) as? String) == "ready"
    }

    /// The quick check, at once. Nil when the extractor could not be run.
    static func precheck(in webView: WKWebView) async -> Check? {
        // a page whose main thread is busy answers late or never: the quick check waits a few seconds, no more
        let text: String? = await within(4) {
            guard await ensureLoaded(in: webView) else { return nil }
            return try? await webView.callAsyncJavaScript("return globalThis.__crescentSnapshot.precheck()", arguments: [:], in: nil, contentWorld: world) as? String
        }
        guard let text, let object = try? JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: Any] else { return nil }
        return Check(ok: object["ok"] as? Bool ?? false, code: object["code"] as? String ?? "", readerAvailable: object["readerAvailable"] as? Bool ?? false)
    }

    /// Reads the page. Throws `Refused` for a page that cannot be saved (`error` for one that took too long or could not be read).
    static func run(in webView: WKWebView, mode: SnapshotCapture.Mode) async throws -> Output {
        guard await ensureLoaded(in: webView) else { throw Refused(code: "error") }
        // the page's answer, or nothing after the time limit (whichever comes first; the script itself cannot be cancelled)
        let race = Race()
        let answer: String? = await withCheckedContinuation { continuation in
            Task { @MainActor in
                let text = try? await webView.callAsyncJavaScript("return await globalThis.__crescentSnapshot.run({ mode: mode })", arguments: ["mode": mode.rawValue],
                                                                  in: nil, contentWorld: world) as? String
                race.finish(text, continuation)
            }
            Task { @MainActor in
                try? await Task.sleep(for: timeout)
                race.finish(nil, continuation)
            }
        }
        guard let text = answer else { throw Refused(code: "error") }
        return try parse(text)
    }

    /// The extractor's JSON: a refusal, or the writer's input and its assets.
    static func parse(_ text: String) throws -> Output {
        guard let object = try? JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: Any] else { throw Refused(code: "error") }
        if let refused = object["refused"] as? [String: Any] { throw Refused(code: refused["code"] as? String ?? "error") }
        let assets: [Asset] = (object["assets"] as? [[String: Any]] ?? []).compactMap { entry in
            guard let id = entry["id"] as? String, let rect = entry["rect"] as? [NSNumber], rect.count == 4 else { return nil }
            let box = CGRect(x: rect[0].doubleValue, y: rect[1].doubleValue, width: rect[2].doubleValue, height: rect[3].doubleValue)
            guard box.width > 0, box.height > 0 else { return nil }
            return Asset(id: id, isShot: entry["type"] as? String == "shot", kind: entry["kind"] as? String == "graphic" ? .graphic : .photo, rect: box,
                         url: entry["url"] as? String)
        }
        return Output(json: Data(text.utf8), assets: assets, readerAvailable: object["readerAvailable"] as? Bool ?? false)
    }

    /// Runs `operation` and gives its answer, or nil once `seconds` have passed (a page whose main thread is busy, or that has left the screen, must not hold a
    /// capture for ever; what the operation does after that is ignored).
    static func within<T: Sendable>(_ seconds: Double, _ operation: @escaping @MainActor () async -> T?) async -> T? {
        let race = TimedRace<T>()
        return await withCheckedContinuation { continuation in
            let work = Task { @MainActor in race.finish(await operation(), continuation) }
            Task { @MainActor in
                try? await Task.sleep(for: .seconds(seconds))
                race.finish(nil, continuation)
                work.cancel()                  // what can stop (a fetch) stops; a script in the page cannot, and its answer is dropped
            }
        }
    }

    @MainActor
    private final class TimedRace<T: Sendable> {
        private var done = false
        func finish(_ value: T?, _ continuation: CheckedContinuation<T?, Never>) {
            guard !done else { return }
            done = true
            continuation.resume(returning: value)
        }
    }

    /// Hides (or shows again) the page's fixed and sticky elements, for the screenshots.
    static func hideFixed(_ hide: Bool, in webView: WKWebView) async {
        _ = await within(4) {
            try? await webView.callAsyncJavaScript("return globalThis.__crescentSnapshot ? globalThis.__crescentSnapshot.hideFixed(hide) : 0",
                                                   arguments: ["hide": hide], in: nil, contentWorld: world) as? Int
        }
    }
}
