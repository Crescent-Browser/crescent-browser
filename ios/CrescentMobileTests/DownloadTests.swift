import WebKit
import XCTest
@testable import Crescent

/// Downloads (Settings › Downloads): what a page offers to save is saved in the Downloads folder under a safe, unique name.
@MainActor
final class DownloadTests: XCTestCase {
    func testASuggestedNameBecomesOneVisibleFile() {
        XCTAssertEqual(DownloadCenter.safeFilename("report.pdf"), "report.pdf")
        XCTAssertEqual(DownloadCenter.safeFilename("../../etc/passwd"), "_.._etc_passwd", "no folders: a name cannot climb out of Downloads")
        XCTAssertEqual(DownloadCenter.safeFilename("a\\b:c.txt"), "a_b_c.txt")
        XCTAssertEqual(DownloadCenter.safeFilename(".profile"), "profile", "never a hidden file")
        XCTAssertEqual(DownloadCenter.safeFilename("invoice\u{202E}fdp.exe"), "invoicefdp.exe", "no right-to-left override to disguise the extension")
        XCTAssertEqual(DownloadCenter.safeFilename("tab\tand\nnew line.txt"), "tabandnew line.txt")
        XCTAssertEqual(DownloadCenter.safeFilename("   "), "download")
        XCTAssertEqual(DownloadCenter.safeFilename("", fallback: URL(string: "https://e.example/files/notes.md")), "notes.md")
        XCTAssertEqual(DownloadCenter.safeFilename("..."), "download")
        XCTAssertEqual(DownloadCenter.safeFilename("name. . ."), "name")
        let long = DownloadCenter.safeFilename(String(repeating: "é", count: 300) + ".pdf")
        XCTAssertLessThanOrEqual(long.utf8.count, 255)
        XCTAssertTrue(long.hasSuffix(".pdf"), "a long name keeps its extension")
    }

    func testANameAlreadyTakenGetsANumber() throws {
        let folder = makeTempDirectory()
        XCTAssertEqual(DownloadCenter.unique("a.txt", in: folder), "a.txt")
        try Data().write(to: folder.appendingPathComponent("a.txt"))
        XCTAssertEqual(DownloadCenter.unique("a.txt", in: folder), "a (2).txt")
        try Data().write(to: folder.appendingPathComponent("a (2).txt"))
        XCTAssertEqual(DownloadCenter.unique("a.txt", in: folder), "a (3).txt")
        XCTAssertEqual(DownloadCenter.unique("a.txt", in: folder, taken: ["a (3).txt"]), "a (4).txt", "nor one a running download has")
        XCTAssertEqual(DownloadCenter.unique("README", in: folder), "README")
        let long = String(repeating: "a", count: 251) + ".txt"
        try Data().write(to: folder.appendingPathComponent(long))
        let next = DownloadCenter.unique(long, in: folder)
        XCTAssertTrue(next.hasSuffix(" (2).txt"), "a name at the length limit still gets its number: \(next)")
        XCTAssertLessThanOrEqual(next.utf8.count, 255)
    }

    func testAResponseIsADownloadWhenItSaysSoOrCannotBeShown() {
        let url = URL(string: "https://e.example/x")!
        let attachment = HTTPURLResponse(url: url, statusCode: 200, httpVersion: nil, headerFields: ["Content-Disposition": "attachment; filename=\"x.zip\""])!
        let inline = HTTPURLResponse(url: url, statusCode: 200, httpVersion: nil, headerFields: ["Content-Disposition": "inline"])!
        XCTAssertTrue(TabSession.isDownload(attachment, canShow: true))
        XCTAssertFalse(TabSession.isDownload(inline, canShow: true))
        XCTAssertTrue(TabSession.isDownload(inline, canShow: false), "a type WebKit cannot show is saved")
        let missing = HTTPURLResponse(url: url, statusCode: 404, httpVersion: nil, headerFields: ["Content-Disposition": "attachment"])!
        let empty = HTTPURLResponse(url: url, statusCode: 204, httpVersion: nil, headerFields: nil)!
        XCTAssertFalse(TabSession.isDownload(missing, canShow: false), "an error page is not a file")
        XCTAssertFalse(TabSession.isDownload(empty, canShow: false), "nor is an empty answer")
    }

    /// A page that answers with `Content-Disposition: attachment` saves the file in Downloads; the same file again gets "(2)".
    func testAPageOfferingAFileSavesItInDownloads() async throws {
        let server = try LocalServer()
        try await server.start()
        let env = makeEnvironment()
        var events: [DownloadCenter.Event] = []
        env.downloads.onEvent = { _, event, _ in events.append(event) }
        let space = env.store.spaces[0]
        for round in 1...2 {
            let tab = try XCTUnwrap(env.store.addTab(url: server.url("/file?name=notes%20for%20you.txt"), in: space.id))
            env.engine.session(for: tab.id)
            for _ in 0..<200 where env.downloads.items.filter({ $0.state == .finished }).count < round { try await Task.sleep(for: .milliseconds(50)) }
            XCTAssertEqual(env.downloads.items.filter { $0.state == .finished }.count, round, "download \(round) finished")
            XCTAssertNil(env.store.node(tab.id), "a tab opened only for the file is gone (it would fetch the file again when reopened)")
            XCTAssertFalse(env.store.archive.contains { $0.id == tab.id }, "and is not in the Archive either")
        }
        XCTAssertEqual(env.downloads.items.map(\.filename), ["notes for you (2).txt", "notes for you.txt"], "the newest first")
        let file = env.downloads.fileURL(env.downloads.items[1])
        XCTAssertEqual(try String(contentsOf: file, encoding: .utf8), "hello from notes for you.txt")
        XCTAssertEqual(file.deletingLastPathComponent().lastPathComponent, "Downloads")
        XCTAssertEqual(events, [.started, .finished, .started, .finished])

        env.downloads.remove(env.downloads.items[1].id)
        XCTAssertFalse(FileManager.default.fileExists(atPath: file.path), "deleting it from the list deletes the file")
        XCTAssertEqual(env.downloads.items.count, 1)
    }

    /// A failed download's name stays taken: deleting its row later must not delete the file of the download that took its place.
    func testAFailedDownloadsNameIsNotReused() async throws {
        let folder = makeTempDirectory()
        let failed = DownloadCenter.Item(id: UUID(), filename: "report.pdf", source: nil, date: Date(), state: .failed, problem: "Network")
        try JSONEncoder().encode([failed]).write(to: folder.appendingPathComponent("downloads.json"))
        let server = try LocalServer()
        try await server.start()
        let env = makeEnvironment(directory: folder)
        XCTAssertEqual(env.downloads.items.map(\.filename), ["report.pdf"])
        let tab = try XCTUnwrap(env.store.addTab(url: server.url("/file?name=report.pdf"), in: env.store.spaces[0].id))
        env.engine.session(for: tab.id)
        for _ in 0..<200 where !env.downloads.items.contains(where: { $0.state == .finished }) { try await Task.sleep(for: .milliseconds(50)) }
        let done = try XCTUnwrap(env.downloads.items.first { $0.state == .finished })
        XCTAssertEqual(done.filename, "report (2).pdf")
        env.downloads.remove(failed.id)
        XCTAssertTrue(FileManager.default.fileExists(atPath: env.downloads.fileURL(done).path), "the new file is untouched")
    }

    /// The list survives a relaunch; a download still running when the app quit is shown as stopped, and a file deleted in Files leaves.
    func testTheListIsKeptAcrossALaunch() throws {
        let folder = makeTempDirectory(), list = folder.appendingPathComponent("downloads.json")
        let downloads = folder.appendingPathComponent("Downloads")
        try FileManager.default.createDirectory(at: downloads, withIntermediateDirectories: true)
        try Data("x".utf8).write(to: downloads.appendingPathComponent("kept.txt"))
        try Data("12345".utf8).write(to: downloads.appendingPathComponent("whole.bin"))
        try Data("12".utf8).write(to: downloads.appendingPathComponent("half.bin"))
        let items = [DownloadCenter.Item(id: UUID(), filename: "kept.txt", source: nil, date: Date(), bytes: 1, state: .finished),
                     DownloadCenter.Item(id: UUID(), filename: "gone.txt", source: nil, date: Date(), bytes: 1, state: .finished),
                     DownloadCenter.Item(id: UUID(), filename: "half.bin", source: nil, date: Date(), bytes: 5, state: .running),
                     DownloadCenter.Item(id: UUID(), filename: "whole.bin", source: nil, date: Date(), bytes: 5, state: .running)]
        try JSONEncoder().encode(items).write(to: list)
        let center = DownloadCenter(directory: downloads, listFile: list)
        XCTAssertEqual(center.items.map(\.filename), ["kept.txt", "half.bin", "whole.bin"])
        XCTAssertEqual(center.items[1].state, .failed, "a partial file is not a download")
        XCTAssertFalse(FileManager.default.fileExists(atPath: downloads.appendingPathComponent("half.bin").path))
        XCTAssertEqual(center.items[2].state, .finished, "one WebKit finished while the app was away is kept")
    }
}
