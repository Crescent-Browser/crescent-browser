import XCTest
import WebKit
@testable import Crescent

/// Snapshots on the phone, apart from the capture itself: the saved copy's store, the tab that shows it, what the sync leaves alone, the
/// pre-check, and the viewer that can reach nothing (docs/page-snapshots-ios.md, sections 2, 3 and 6).
@MainActor
final class SnapshotTabTests: XCTestCase {
    private func capture(id: UUID = UUID(), mode: SnapshotCapture.Mode = .page) -> SnapshotCapture {
        SnapshotCapture(id: id, capturedAt: Date(timeIntervalSince1970: 1_764_151_200), mode: mode, bytes: 12, site: "example.com")
    }

    private func page(_ text: String) -> URL { URL(string: text)! }

    // MARK: The files

    func testTheStoreKeepsReadsAndRemovesAFile() throws {
        let store = SnapshotStore(directory: makeTempDirectory())
        let id = UUID()
        XCTAssertNil(store.read(id))
        try store.write(Data("<html>one</html>".utf8), id: id)
        XCTAssertEqual(store.read(id), Data("<html>one</html>".utf8))
        XCTAssertTrue(store.contains(id))
        XCTAssertEqual(store.totalBytes, 16)
        try store.write(Data("<html>two</html>".utf8), id: id)             // written again: replaced, whole
        XCTAssertEqual(String(decoding: store.read(id) ?? Data(), as: UTF8.self), "<html>two</html>")
        store.remove(id)
        XCTAssertFalse(store.contains(id))
    }

    func testPruningKeepsWhatIsReferredToAndNothingElse() throws {
        let store = SnapshotStore(directory: makeTempDirectory())
        let kept = UUID(), gone = UUID()
        try store.write(Data("a".utf8), id: kept)
        try store.write(Data("b".utf8), id: gone)
        try Data("stray".utf8).write(to: store.directory.appendingPathComponent("notes.txt"))     // not ours: left alone
        XCTAssertEqual(store.prune(keeping: [kept]), 1)
        XCTAssertTrue(store.contains(kept))
        XCTAssertFalse(store.contains(gone))
        XCTAssertTrue(FileManager.default.fileExists(atPath: store.directory.appendingPathComponent("notes.txt").path))
    }

    func testDeletingASnapshotTabRemovesItsFile() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let cap = capture()
        try env.snapshotFiles.write(Data("<html></html>".utf8), id: cap.id)
        let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id))
        XCTAssertTrue(env.snapshotFiles.contains(cap.id))
        env.store.remove(node.id)
        XCTAssertFalse(env.snapshotFiles.contains(cap.id), "deleting the tab deletes the copy")
    }

    // MARK: The tab

    func testASnapshotLandsAfterItsSourcePinOrAtTheEndOfThePins() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let a = try XCTUnwrap(store.addPin(url: page("https://example.com/a"), title: "A", in: space.id))
        let b = try XCTUnwrap(store.addPin(url: page("https://example.com/b"), title: "B", in: space.id))
        // taken from pin A, into the same Space: right after A
        let first = try XCTUnwrap(store.addSnapshot(of: a, url: page("https://example.com/a"), title: "A", capture: capture(), in: space.id))
        XCTAssertEqual(store.pinned(in: space.id).map(\.title), ["A", "A", "B"])
        XCTAssertEqual(store.pinned(in: space.id)[1].id, first.id)
        XCTAssertNotNil(store.node(a.id)?.url, "the pin it was taken from is as it was")
        // taken from a live tab: the end of the pinned items
        let tab = try XCTUnwrap(store.addTab(url: page("https://example.com/t"), title: "T", in: space.id))
        let second = try XCTUnwrap(store.addSnapshot(of: tab, url: page("https://example.com/t"), title: "T", capture: capture(), in: space.id))
        XCTAssertEqual(store.pinned(in: space.id).last?.id, second.id)
        XCTAssertEqual(store.node(tab.id)?.section, .today, "the live tab is left as it was")
        // taken from a pin of another Space: the end of the chosen Space's pins
        let other = try XCTUnwrap(store.addSpace(named: "Other", in: store.profiles[0].id))
        let third = try XCTUnwrap(store.addSnapshot(of: b, url: page("https://example.com/b"), title: "B", capture: capture(), in: other.id))
        XCTAssertEqual(store.pinned(in: other.id).map(\.id), [third.id])
    }

    func testASnapshotNextToItsSourceInAFolderStaysInTheFolder() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let a = try XCTUnwrap(store.addPin(url: page("https://example.com/a"), title: "A", in: space.id, parentID: folder.id))
        _ = store.addPin(url: page("https://example.com/b"), title: "B", in: space.id, parentID: folder.id)
        let snapshot = try XCTUnwrap(store.addSnapshot(of: a, url: page("https://example.com/a"), title: "A", capture: capture(), in: space.id))
        XCTAssertEqual(snapshot.parentID, folder.id)
        XCTAssertEqual(store.children(of: folder.id).map(\.title), ["A", "A", "B"])
        XCTAssertEqual(store.children(of: folder.id)[1].id, snapshot.id)
    }

    func testACaptureIsUsedOnce() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let cap = capture()
        XCTAssertNotNil(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id))
        XCTAssertNil(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id), "one copy, one tab")
    }

    func testASnapshotMovesAnywhereAndKeepsItsCopy() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let cap = capture()
        let node = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id))
        store.unpin(node.id)                                             // into Today
        XCTAssertEqual(store.node(node.id)?.section, .today)
        XCTAssertEqual(store.node(node.id)?.capture, cap)
        store.setFavorite(node.id, true)                                 // into Favorites
        XCTAssertEqual(store.node(node.id)?.section, .favorite)
        XCTAssertEqual(store.node(node.id)?.capture, cap)
        store.setFavorite(node.id, false)
        XCTAssertEqual(store.node(node.id)?.capture, cap)
    }

    func testAnArchivedSnapshotComesBackAsASnapshot() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let cap = capture()
        let node = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id))
        store.unpin(node.id)
        XCTAssertTrue(store.close(node.id))                              // Today closes into the Archive
        XCTAssertNil(store.node(node.id))
        XCTAssertEqual(store.captureIDs, [cap.id], "the Archive still refers to the copy, so it is not pruned")
        let back = try XCTUnwrap(store.restore(node.id))
        XCTAssertEqual(back.capture, cap)
    }

    func testAnOldModelWithNoCapturesStillLoads() throws {
        // a node as an earlier build saved it: no `capture`
        let node = Node(id: UUID(), profileID: UUID(), spaceID: UUID(), section: .pinned, kind: .page, parentID: nil, title: "Old",
                        url: nil, savedURL: nil, createdAt: Date(), lastActiveAt: Date())
        var json = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder.crescent.encode(node)) as? [String: Any])
        json["capture"] = nil
        let decoded = try JSONDecoder.crescent.decode(Node.self, from: JSONSerialization.data(withJSONObject: json))
        XCTAssertNil(decoded.capture)
        // and one with a capture survives a round trip
        var withCapture = node
        withCapture.capture = capture()
        let again = try JSONDecoder.crescent.decode(Node.self, from: JSONEncoder.crescent.encode(withCapture))
        XCTAssertEqual(again.capture, withCapture.capture)
    }

    // MARK: Staying on the phone

    func testASnapshotIsKeptOutOfTheSyncedTreeAndNotSentAsDeleted() throws {
        let store = TabStore()
        let space = store.spaces[0]
        _ = store.addPin(url: page("https://example.com/plain"), title: "Plain", in: space.id)
        let snap = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/snap"), title: "Snap", capture: capture(), in: space.id))
        var map = SyncIDMap()
        let projection = store.syncedProjection(map: &map)
        let urls = projection.tree.entities.values.compactMap(\.url)
        XCTAssertTrue(urls.contains("https://example.com/plain"))
        XCTAssertFalse(urls.contains("https://example.com/snap"), "nothing of a Snapshot leaves the phone until captures sync")
        XCTAssertTrue(projection.retained.contains(map.sync(for: snap.id)), "and the phone is not told it is gone")
    }

    func testASnapshotSurvivesTheHubsTree() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let snap = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/snap"), title: "Snap", capture: capture(), in: space.id))
        var map = SyncIDMap()
        let tree = store.syncedProjection(map: &map).tree              // what the Hub holds: no Snapshot
        store.applySyncedTree(tree, map: &map, vault: "v", removed: [])
        XCTAssertNotNil(store.node(snap.id))
        XCTAssertEqual(store.node(snap.id)?.capture, snap.capture, "the copy is still there after a sync")
    }

    // MARK: Review: what could drop or misplace a Snapshot

    func testASnapshotInAFolderTheDesktopTrashesMovesUpInsteadOfGoingWithIt() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let pin = try XCTUnwrap(store.addPin(url: page("https://example.com/a"), title: "A", in: space.id, parentID: folder.id))
        let snap = try XCTUnwrap(store.addSnapshot(of: pin, url: page("https://example.com/a"), title: "A", capture: capture(), in: space.id))
        XCTAssertEqual(snap.parentID, folder.id)
        var map = SyncIDMap()
        var tree = store.syncedProjection(map: &map).tree            // the Hub: the folder and the pin, no Snapshot
        let folderSync = map.sync(for: folder.id), pinSync = map.sync(for: pin.id)
        tree.remove(pinSync)
        tree.remove(folderSync)                                      // the desktop trashes the folder
        store.applySyncedTree(tree, map: &map, vault: "v", removed: [folderSync, pinSync])
        let kept = try XCTUnwrap(store.node(snap.id), "the Snapshot is the phone's own: it does not go with the folder")
        XCTAssertNil(kept.parentID, "it moves up to what is left")
        XCTAssertEqual(kept.section, .pinned)
        XCTAssertEqual(kept.spaceID, space.id)
        XCTAssertEqual(kept.capture, snap.capture)
    }

    func testASnapshotInAFolderTheDesktopMovesToAnotherSpaceGoesAlong() throws {
        let store = TabStore()
        let first = store.spaces[0]
        let second = try XCTUnwrap(store.addSpace(named: "Other", in: store.profiles[0].id))
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: first.id))
        let snap = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: capture(), in: first.id, parentID: folder.id))
        var map = SyncIDMap()
        var tree = store.syncedProjection(map: &map).tree
        let folderSync = map.sync(for: folder.id)
        // the desktop moves the folder under the other Space
        let moved = try XCTUnwrap(tree.entities[folderSync])
        tree.remove(folderSync)
        var entity = moved
        entity.parent = map.sync(for: second.id)
        tree.add(entity)
        store.applySyncedTree(tree, map: &map, vault: "v", removed: [])
        XCTAssertEqual(store.node(folder.id)?.spaceID, second.id)
        XCTAssertEqual(store.node(snap.id)?.spaceID, second.id, "the Snapshot is in the folder, so in its Space")
        XCTAssertEqual(store.node(snap.id)?.parentID, folder.id)
    }

    func testASnapshotOfAPinWhoseFolderIsGoneLandsAtTheTopLevel() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let pin = try XCTUnwrap(store.addPin(url: page("https://example.com/a"), title: "A", in: space.id, parentID: folder.id))
        store.remove(folder.id)                                      // while the Snapshot was being made, the folder (and the pin) went
        let snap = try XCTUnwrap(store.addSnapshot(of: pin, url: page("https://example.com/a"), title: "A", capture: capture(), in: space.id))
        XCTAssertNil(snap.parentID, "never inside a folder that is not there")
        XCTAssertEqual(store.pinned(in: space.id).map(\.id), [snap.id], "so it is where the Space shows it")
    }

    func testRestoringASnapshotIsAnnouncedAsASnapshot() throws {
        let store = TabStore()
        let space = store.spaces[0]
        let cap = capture()
        let node = try XCTUnwrap(store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: space.id))
        store.unpin(node.id)
        XCTAssertTrue(store.close(node.id))
        var seen: [SnapshotCapture?] = []
        store.onChange = { change in if change.kind == .add { seen += change.ids.map { store.node($0)?.capture } } }
        _ = store.restore(node.id)
        XCTAssertEqual(seen, [cap], "the first anyone hears of the tab, it already has its copy")
    }

    func testDeletingASpaceDeletesItsSnapshotFiles() throws {
        let env = makeEnvironment()
        let other = try XCTUnwrap(env.store.addSpace(named: "Other", in: env.store.profiles[0].id))
        let cap = capture()
        try env.snapshotFiles.write(Data("<html></html>".utf8), id: cap.id)
        _ = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/a"), title: "A", capture: cap, in: other.id))
        XCTAssertTrue(env.store.deleteSpace(other.id))
        XCTAssertFalse(env.snapshotFiles.contains(cap.id), "the file does not outlive its Space")
    }

    // MARK: Which pages can be saved

    func testThePrecheckGivesTheDesktopsReasons() {
        func verdict(_ url: String?, mime: String? = "text/html", loading: Bool = false, failed: Bool = false, snapshot: Bool = false) -> SnapshotPrecheck.Verdict {
            SnapshotPrecheck.verdict(for: .init(url: url.flatMap(URL.init(string:)), mimeType: mime, isLoading: loading, didFail: failed, isSnapshot: snapshot))
        }
        XCTAssertEqual(verdict("https://example.com/a"), .allowed)
        XCTAssertEqual(verdict("http://example.com/a", mime: "text/html; charset=utf-8"), .allowed)
        XCTAssertEqual(verdict("https://example.com/a.pdf", mime: "application/pdf"), .allowed, "PDFs and pictures are read their own way")
        XCTAssertEqual(verdict("https://example.com/a.png", mime: "image/png"), .allowed)
        XCTAssertEqual(verdict(nil).reason, "Open a page first.")
        XCTAssertEqual(verdict("https://example.com/a", loading: true).reason, "Wait for the page to finish loading.")
        XCTAssertEqual(verdict("https://example.com/a", failed: true).reason, "This page didn’t load, so there is nothing to save.")
        XCTAssertEqual(verdict("https://example.com/a", snapshot: true).reason, "This is already a snapshot.")
        XCTAssertEqual(verdict("about:blank").reason, "Browser pages can’t be saved.")
        XCTAssertEqual(verdict("view-source:https://example.com").reason, "Browser pages can’t be saved.")
        XCTAssertEqual(verdict("file:///tmp/a.html").reason, "Local files can’t be saved yet.")
        XCTAssertEqual(verdict("blob:https://example.com/1").reason, "Local files can’t be saved yet.")
        XCTAssertEqual(verdict("https://example.com/v.mp4", mime: "video/mp4").reason, "Video and audio files are too big to save.")
        XCTAssertEqual(verdict("https://example.com/a.mp3", mime: "audio/mpeg").reason, "Video and audio files are too big to save.")
        XCTAssertEqual(verdict("https://example.com/feed", mime: "application/rss+xml; charset=utf-8").reason, "A feed, not a page.")
        XCTAssertEqual(verdict("https://example.com/feed", mime: "application/atom+xml").reason, "A feed, not a page.")
        XCTAssertEqual(verdict("https://example.com/a.zip", mime: "application/zip").reason, "This is a download, not a page.")
    }

    func testSaveAsRemembersTheLastChoiceAndReaderNeedsAnArticle() {
        XCTAssertEqual(SnapshotPopoverView.effectiveMode(.page, readerAvailable: true), .page)
        XCTAssertEqual(SnapshotPopoverView.effectiveMode(.reader, readerAvailable: true), .reader)
        XCTAssertEqual(SnapshotPopoverView.effectiveMode(.reader, readerAvailable: false), .page, "no article: the whole page")
        let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
        let settings = AppSettings(defaults: defaults)
        XCTAssertEqual(settings.snapshotMode, .page, "Full Page until the person chooses")
        settings.snapshotMode = .reader
        XCTAssertEqual(AppSettings(defaults: defaults).snapshotMode, .reader, "remembered for next time")
    }

    func testTheSpacesListGrowsToTheRoomAndNoFurther() {
        func targets(_ count: Int) -> [PinPopoverView.SpaceTarget] {
            (0..<count).map { PinPopoverView.SpaceTarget(id: UUID(), symbol: "📚", name: "S\($0)", themeID: "aurora", profile: nil, folders: [], isCurrent: $0 == 0) }
        }
        let row = SnapshotPopoverView.row
        XCTAssertEqual(SnapshotPopoverView.listHeight(for: targets(3), maxHeight: 700), 3 * row, "three Spaces, all of them")
        XCTAssertEqual(SnapshotPopoverView.listHeight(for: targets(30), maxHeight: 2000), 8.5 * row, "many scroll, with half a row showing")
        XCTAssertEqual(SnapshotPopoverView.listHeight(for: targets(30), maxHeight: 300), 2.5 * row, "a small room still shows two and a half")
    }

    func testTheBarsDateIsTheDayAndTheYearOnlyWhenItIsAnotherYear() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let now = Date(timeIntervalSince1970: 1_764_151_200)                          // 2025-11-26
        XCTAssertFalse(SnapshotBarView.dateText(now, now: now, calendar: calendar).contains("2025"))
        let last = calendar.date(byAdding: .year, value: -1, to: now)!
        XCTAssertTrue(SnapshotBarView.dateText(last, now: now, calendar: calendar).contains("2024"))
    }

    // MARK: The viewer

    func testALinkInACopyOpensANewTabAndNothingElseNavigates() {
        let nav = { (url: String?, link: Bool) in SnapshotViewer.navigation(for: url.flatMap(URL.init(string:)), linkActivated: link, isMainFrame: true) }
        XCTAssertEqual(nav("about:blank", false), .stay, "the copy loading")
        XCTAssertEqual(nav("about:blank#a1", true), .stay, "a # link stays in the copy")
        XCTAssertEqual(nav("https://example.com/feeds", true), .open(URL(string: "https://example.com/feeds")!))
        XCTAssertEqual(nav("http://example.com/", true), .open(URL(string: "http://example.com/")!))
        XCTAssertEqual(nav("mailto:a@example.com", true), .external(URL(string: "mailto:a@example.com")!))
        XCTAssertEqual(nav("https://example.com/redirect", false), .refuse, "a script or a redirect never moves the viewer")
        XCTAssertEqual(nav("javascript:alert(1)", true), .refuse)
        XCTAssertEqual(nav("data:text/html,hi", true), .refuse)
        XCTAssertEqual(nav("tel:123", true), .refuse)
        XCTAssertEqual(nav("file:///etc/passwd", true), .refuse)
        XCTAssertEqual(nav("about:srcdoc", true), .refuse)
        XCTAssertEqual(nav(nil, true), .refuse)
    }

    /// A hostile copy: it names a style sheet, an import, a background, a picture, a frame, a script, an audio file and a prefetch on a server the
    /// test runs. Shown in the viewer, none of them is asked for. The same page in an ordinary web view is, so the check can see a hit.
    func testAHostileSnapshotMakesNoRequest() async throws {
        let server = try LocalServer()
        try await server.start()
        defer { server.stop() }
        func hostile(_ tag: String) -> String {
            let u = { (name: String) in server.url("/\(tag)-\(name)").absoluteString }
            return """
            <!doctype html><html><head><meta charset="utf-8"><title>hostile</title>
            <link rel="stylesheet" href="\(u("style"))"><link rel="prefetch" href="\(u("prefetch"))">
            <style>@import url("\(u("import"))"); body { background: url("\(u("background"))"); }</style>
            <script src="\(u("script"))"></script><script>fetch("\(u("fetch"))")</script></head>
            <body><img src="\(u("image"))"><iframe src="\(u("frame"))"></iframe><audio src="\(u("audio"))" autoplay></audio>
            <object data="\(u("object"))"></object><p>text</p></body></html>
            """
        }
        let waiter = LoadWaiter()

        // an ordinary web view: the control, which must be seen asking
        let control = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 800), configuration: WKWebViewConfiguration())
        control.navigationDelegate = waiter
        try await waiter.load(hostile("control"), in: control)
        try await Task.sleep(for: .seconds(1.5))
        XCTAssertTrue(server.hits.contains { $0.hasPrefix("/control-") }, "the check can see a request: \(server.hits)")

        // the viewer
        let compiled = await SnapshotViewer.ruleList()
        let list = try XCTUnwrap(compiled, "the blocking rule compiles")
        let configuration = SnapshotViewer.makeConfiguration()
        configuration.userContentController.add(list)
        let viewer = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 800), configuration: configuration)
        viewer.navigationDelegate = waiter
        try await waiter.load(hostile("viewer"), in: viewer)
        try await Task.sleep(for: .seconds(1.5))
        XCTAssertEqual(server.hits.filter { $0.hasPrefix("/viewer-") }, [], "the viewer asked for nothing")
        let text = try await viewer.evaluateJavaScript("document.body.innerText", in: nil, contentWorld: .defaultClient) as? String
        XCTAssertEqual(text?.trimmingCharacters(in: .whitespacesAndNewlines), "text", "and the copy itself is shown")
    }

    func testAScriptInACopyDoesNotRun() async throws {
        let compiled = await SnapshotViewer.ruleList()
        let list = try XCTUnwrap(compiled)
        let configuration = SnapshotViewer.makeConfiguration()
        configuration.userContentController.add(list)
        let viewer = WKWebView(frame: CGRect(x: 0, y: 0, width: 390, height: 800), configuration: configuration)
        let waiter = LoadWaiter()
        viewer.navigationDelegate = waiter
        try await waiter.load("<html><body><p id=p>before</p><script>document.getElementById('p').textContent='after'</script></body></html>", in: viewer)
        let text = try await viewer.evaluateJavaScript("document.getElementById('p').textContent", in: nil, contentWorld: .defaultClient) as? String
        XCTAssertEqual(text, "before", "JavaScript is off for the copy")
        XCTAssertFalse(configuration.websiteDataStore.isPersistent, "and it keeps nothing")
    }

    // MARK: The engine

    func testATabForASnapshotShowsItsCopyAndRecordsNothingOfIt() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let cap = capture()
        try env.snapshotFiles.write(makeSnapshotFile(text: "the copy"), id: cap.id)
        let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/live"), title: "The page", capture: cap, in: space.id))
        let session = try XCTUnwrap(env.engine.session(for: node.id))
        XCTAssertTrue(session.isSnapshot)
        XCTAssertNil(session.snapshotProblem)
        let deadline = Date().addingTimeInterval(10)
        var text: String?
        while Date() < deadline, text?.contains("the copy") != true {
            try await Task.sleep(for: .milliseconds(100))
            text = try? await session.webView.evaluateJavaScript("document.body ? document.body.innerText : ''", in: nil, contentWorld: .defaultClient) as? String
        }
        XCTAssertTrue(text?.contains("the copy") == true, "the saved copy is shown: \(text ?? "nothing")")
        // the tab is still the page it was taken from, whatever the copy's own address and title are
        XCTAssertEqual(env.store.node(node.id)?.url, page("https://example.com/live"))
        XCTAssertEqual(env.store.node(node.id)?.title, "The page")
        XCTAssertNil(session.url, "the copy has no address of its own")
        // a copy never loads another page
        session.load(page("https://example.com/elsewhere"))
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertNil(session.url)
    }

    func testASnapshotWhoseFileIsGoneSaysSoInsteadOfShowingNothing() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/live"), title: "Gone", capture: capture(), in: space.id))
        let session = try XCTUnwrap(env.engine.session(for: node.id))
        await env.engine.snapshotLoad(for: node.id)?.settled()
        XCTAssertEqual(session.snapshotProblem, .missing)
        XCTAssertFalse(SnapshotProblem.missing.title.isEmpty)
        XCTAssertFalse(session.webView.allowsBackForwardNavigationGestures, "a copy has no history to swipe through, whatever Settings say")
        // and the web view itself says so, so a pane of a split that cannot show the notice over it is never blank
        var text = ""
        for _ in 0..<50 where !text.contains("no longer on this iPhone") {
            try await Task.sleep(for: .milliseconds(100))
            text = (try? await session.webView.evaluateJavaScript("document.body ? document.body.innerText : ''", in: nil, contentWorld: .defaultClient) as? String) ?? ""
        }
        XCTAssertTrue(text.contains("This snapshot is no longer on this iPhone"), text)
    }

    func testAFileThatIsNotASnapshotIsDamagedAndANewerOneNeedsAnUpdate() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        func problem(for data: Data) async throws -> SnapshotProblem? {
            let cap = capture()
            try env.snapshotFiles.write(data, id: cap.id)
            let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/live"), title: "T", capture: cap, in: space.id))
            defer { env.engine.discard(node.id, keepState: false) }
            let session = env.engine.session(for: node.id)
            await env.engine.snapshotLoad(for: node.id)?.settled()
            return session?.snapshotProblem
        }
        let ordinary = try await problem(for: Data("<html><body>an ordinary page</body></html>".utf8))
        XCTAssertEqual(ordinary, .damaged, "text that is not a Crescent snapshot")
        let newer = String(decoding: try makeSnapshotFile(), as: UTF8.self).replacingOccurrences(of: "content=\"1.0\"", with: "content=\"2.0\"")
        let future = try await problem(for: Data(newer.utf8))
        XCTAssertEqual(future, .needsUpdate, "from a newer Crescent: the check comes before anything is shown")
        let real = try await problem(for: try makeSnapshotFile())
        XCTAssertNil(real, "a real one shows")
    }

    func testAFileThatIsNotTextIsDamagedNotBlank() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let cap = capture()
        try env.snapshotFiles.write(Data([0xFF, 0xFE, 0xFD, 0x00, 0x80]), id: cap.id)
        let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: page("https://example.com/live"), title: "Bad", capture: cap, in: space.id))
        let session = env.engine.session(for: node.id)
        await env.engine.snapshotLoad(for: node.id)?.settled()
        XCTAssertEqual(session?.snapshotProblem, .damaged)
    }
}

/// Loads a string into a web view and waits for it to finish.
@MainActor
final class LoadWaiter: NSObject, WKNavigationDelegate {
    private var continuation: CheckedContinuation<Void, Error>?

    func load(_ html: String, in view: WKWebView) async throws {
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            continuation = cont
            view.loadHTMLString(html, baseURL: nil)
        }
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) { continuation?.resume(); continuation = nil }
    func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) { continuation?.resume(throwing: error); continuation = nil }
    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        continuation?.resume(throwing: error); continuation = nil
    }
}
