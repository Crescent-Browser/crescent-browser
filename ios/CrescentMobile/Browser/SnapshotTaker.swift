import CrescentCore
import Foundation
import WebKit

/// Takes a Snapshot of the page a tab shows (docs/page-snapshots-ios.md, section 2): reads the page, hands what it found to the shared core, and keeps
/// the file the core writes in the `SnapshotStore`. Swift never writes snapshot HTML itself.
///
/// - A web page is read by the shared extractor (`extract.js`, run as it is in a content world of its own), which says what to keep; the pictures and
///   screenshots it asks for are taken here.
/// - A PDF is read with PDFKit (`SnapshotPDF`), a picture's own address as one picture (`SnapshotImagePage`).
@MainActor
enum SnapshotTaker {
    /// What was kept.
    struct Taken {
        var capture: SnapshotCapture
        /// The page's address and title, for the tab (Open Live Page).
        var url: URL
        var title: String
        var written: SnapshotWritten
    }

    /// The extractor's quick look at the page: whether a snapshot can be taken (a game, an app, a feed… cannot) and whether Reader has an article.
    static func precheck(in session: TabSession) async -> SnapshotExtractor.Check? {
        await SnapshotExtractor.precheck(in: session.webView)
    }

    /// Whether Reader has an article on this page (Reader is offered only then).
    static func readerAvailable(in session: TabSession) async -> Bool {
        await precheck(in: session)?.readerAvailable ?? false
    }

    /// Reads the page and keeps its copy as a file. Throws `SnapshotRefusal` (a sentence for the person) when the page cannot be saved.
    static func take(from session: TabSession, mode: SnapshotCapture.Mode, files: SnapshotStore) async throws -> Taken {
        guard let url = session.webView.url ?? session.url else { throw SnapshotRefusal(message: "Open a page first.") }
        let pageTitle = session.title.isEmpty ? (session.webView.title ?? "") : session.title
        let commits = session.commitCount
        let input = try await self.input(for: session, url: url, mode: mode)
        // a page that moved on while it was read (a redirect, a script's own navigation) is not the page that was asked for: nothing of it is kept
        guard session.commitCount == commits else { throw SnapshotRefusal(message: "The page changed while it was being saved. Try again.") }
        let written = try await write(input)
        let id = UUID()
        do { try files.write(written.html, id: id) } catch { throw SnapshotRefusal(message: "There wasn’t room on this iPhone to save the snapshot.") }
        // the tab is called what the page was (a PDF or a picture has no title of its own: the core's reading of its name), and the site is the one the page
        // names, else its host
        let info = (try? SnapshotCore.inspect(written.html)) ?? nil
        func filled(_ text: String?) -> String? { text.flatMap { $0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : $0 } }
        let host = URLResolver.displayHost(url)
        let title = filled(pageTitle) ?? filled(info?.title) ?? host
        let site = filled(info?.site) ?? host
        return Taken(capture: SnapshotCapture(id: id, capturedAt: Date(), mode: mode, bytes: written.bytes, site: site), url: url, title: title, written: written)
    }

    // MARK: What to keep

    private static func input(for session: TabSession, url: URL, mode: SnapshotCapture.Mode) async throws -> SnapshotInput {
        let type = (session.mimeType ?? "").split(separator: ";").first.map { $0.trimmingCharacters(in: .whitespaces).lowercased() } ?? ""
        if type == "application/pdf" {
            let data = try await mainResource(of: session, url: url, expecting: .pdf, maxBytes: SnapshotPDF.maxBytes,
                                              tooLarge: "This PDF is too large to save a small copy of.",
                                              unfetchable: "This PDF can’t be fetched without signing in, so it can’t be saved.")
            // reading a PDF (its text, its page pictures) is work for another thread, not the one that draws the screen
            return try await Task.detached(priority: .userInitiated) { try SnapshotPDF.input(pdf: data, url: url).get() }.value
        }
        if type.hasPrefix("image/") {
            let data = try await mainResource(of: session, url: url, expecting: .image, maxBytes: SnapshotImagePage.maxBytes,
                                              tooLarge: "This picture is too large to save a small copy of.",
                                              unfetchable: "This picture can’t be fetched without signing in, so it can’t be saved.")
            return try await Task.detached(priority: .userInitiated) { try SnapshotImagePage.input(image: data, mimeType: type, url: url).get() }.value
        }
        return try await webPage(in: session, mode: mode)
    }

    /// A web page, through the shared extractor: it reads the page into the writer's JSON and lists the parts it needs pictures of (page images and the
    /// screenshots of video, canvas, frames and the like), which are taken here.
    private static func webPage(in session: TabSession, mode: SnapshotCapture.Mode) async throws -> SnapshotInput {
        let webView = session.webView
        let output: SnapshotExtractor.Output
        do {
            output = try await SnapshotExtractor.run(in: webView, mode: mode)
        } catch let refused as SnapshotExtractor.Refused {
            throw SnapshotRefusal(message: SnapshotMessages.message(forExtractorCode: refused.code))
        } catch {
            throw SnapshotRefusal(message: SnapshotMessages.message(forExtractorCode: "error"))
        }
        let images = await SnapshotShots.capture(output.assets, in: webView)
        return SnapshotInput(extract: output.json, images: images)
    }

    /// The shared writer: the JSON and the pictures in, Crescent Snapshot HTML out. Encoding pictures takes a moment, so it is not done on the main thread.
    private static func write(_ input: SnapshotInput) async throws -> SnapshotWritten {
        do {
            return try await Task.detached(priority: .userInitiated) {
                try SnapshotCore.write(extract: input.extract, images: input.images, limits: input.limits)
            }.value
        } catch let error as SnapshotWriteError {
            throw SnapshotRefusal(message: SnapshotMessages.message(for: error))
        }
    }

    // MARK: The bytes of a PDF or a picture

    /// What a main resource must look like to be the file the page showed (a web archive of a document the web view draws itself may hold something else).
    enum Expected { case pdf, image }

    static func looksLike(_ expected: Expected, _ data: Data) -> Bool {
        switch expected {
        case .pdf: String(decoding: data.prefix(1024), as: UTF8.self).contains("%PDF-")
        case .image: SnapshotRaster.decode(data) != nil
        }
    }

    /// What the page's main resource is, as bytes: from the web view's own copy of it when that is the file (the page's cookies were already used to load it),
    /// else fetched again with no cookies at all, so the person's sign-in is never sent anywhere new. (The web view draws a PDF itself, and its archive of it is
    /// a page about the file, not the file; so a PDF is nearly always fetched.) A file that needs a sign-in cannot be fetched that way and is said so.
    static func mainResource(of session: TabSession, url: URL, expecting: Expected, maxBytes: Int, tooLarge: String, unfetchable: String) async throws -> Data {
        if let data = await archivedMainResource(of: session.webView), looksLike(expecting, data) {
            guard data.count <= maxBytes else { throw SnapshotRefusal(message: tooLarge) }
            return data
        }
        let data = try await fetchWithoutCookies(url, maxBytes: maxBytes, tooLarge: tooLarge)
        guard looksLike(expecting, data) else { throw SnapshotRefusal(message: unfetchable) }
        return data
    }

    /// The main resource's bytes from a web archive of the page (nil when there is none).
    static func archivedMainResource(of webView: WKWebView) async -> Data? {
        let archive: Data? = await withCheckedContinuation { continuation in
            webView.createWebArchiveData { result in continuation.resume(returning: try? result.get()) }
        }
        guard let archive,
              let plist = try? PropertyListSerialization.propertyList(from: archive, options: 0, format: nil) as? [String: Any],
              let main = plist["WebMainResource"] as? [String: Any],
              let data = main["WebResourceData"] as? Data, !data.isEmpty else { return nil }
        return data
    }

    /// An ephemeral fetch: no cookies, no cache, no credentials; stopped as soon as it is known to be over `maxBytes` (by the size the server announces, or by what
    /// has arrived), not after the whole body is on the phone.
    static func fetchWithoutCookies(_ url: URL, maxBytes: Int, tooLarge: String) async throws -> Data {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.httpCookieStorage = nil
        configuration.httpShouldSetCookies = false
        configuration.urlCredentialStorage = nil
        configuration.urlCache = nil
        configuration.timeoutIntervalForRequest = 15              // no bytes for this long: give up
        configuration.timeoutIntervalForResource = 120
        let collector = Collector(limit: maxBytes)
        let queue = OperationQueue()
        queue.maxConcurrentOperationCount = 1                      // the collector is touched one callback at a time
        let session = URLSession(configuration: configuration, delegate: collector, delegateQueue: queue)
        defer { session.invalidateAndCancel() }
        // a fetch whose task is cancelled (the time limit) stops downloading at once, not when its own limits run out
        let outcome: Collector.Outcome = await withTaskCancellationHandler {
            await withCheckedContinuation { continuation in
                collector.continuation = continuation
                session.dataTask(with: url).resume()
            }
        } onCancel: {
            session.invalidateAndCancel()
        }
        switch outcome {
        case .data(let data): return data
        case .tooLarge: throw SnapshotRefusal(message: tooLarge)
        case .failed: throw SnapshotRefusal(message: "This page couldn’t be fetched to save it.")
        }
    }

    /// Collects a response up to a limit.
    private final class Collector: NSObject, URLSessionDataDelegate, @unchecked Sendable {
        enum Outcome { case data(Data), tooLarge, failed }
        let limit: Int
        var continuation: CheckedContinuation<Outcome, Never>?
        private var data = Data()
        private var exceeded = false
        private var badStatus = false

        init(limit: Int) { self.limit = limit }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                        completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
            if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) { badStatus = true; completionHandler(.cancel); return }
            if response.expectedContentLength > Int64(limit) { exceeded = true; completionHandler(.cancel); return }
            completionHandler(.allow)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive chunk: Data) {
            data.append(chunk)
            if data.count > limit { exceeded = true; dataTask.cancel() }
        }

        func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
            let outcome: Outcome = exceeded ? .tooLarge : (badStatus || error != nil ? .failed : .data(data))
            continuation?.resume(returning: outcome)
            continuation = nil
        }
    }
}
