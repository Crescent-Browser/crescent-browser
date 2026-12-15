import WebKit
import XCTest
@testable import Crescent

/// What the static review of the browser and shell found (2026-11-28), each as the failure it described.
@MainActor
final class CodexReviewFixTests: XCTestCase {
    private let google = SearchEngine.engine("google")

    // MARK: A pairing code is not a search

    func testAPairingCodeIsNeverSearchedForOrOpened() {
        for text in ["crescent-pair://v2?d=SECRETSECRET", "  CRESCENT-PAIR://v2?d=abc  ", "code: crescent-pair://v2?d=abc&r=192.168.1.5"] {
            XCTAssertNil(URLResolver.resolve(text, searchEngine: google), "\(text) would have gone to the search provider")
        }
        XCTAssertNotNil(URLResolver.resolve("how to pair a phone", searchEngine: google), "ordinary words still search")
        XCTAssertEqual(URLResolver.resolve("crescent-pair: not working", searchEngine: google)?.host, "www.google.com", "words about it are a search like any other")
        XCTAssertEqual(URLResolver.resolve("https://github.com/x/issues?q=crescent-pair://v2", searchEngine: google)?.host, "github.com",
                       "an address that names a host goes to that host, as typed")
    }

    // MARK: The lock protects every private page

    func testAPrivatePageThatIsNotOnTheWebStillCountsForTheLock() throws {
        let env = makeEnvironment()
        let profile = env.store.profiles[0].id
        XCTAssertFalse(env.store.hasPrivatePages)
        let empty = try XCTUnwrap(env.store.addPrivateTab(url: nil, profileID: profile))
        XCTAssertFalse(env.store.hasPrivatePages, "a tab with no page has nothing to hide")
        env.store.recordNavigation(empty.id, url: URL(string: "data:text/html,<p>secret</p>"), title: "")
        XCTAssertTrue(env.store.hasPrivatePages, "a data: page shows content")
        XCTAssertTrue(env.store.privateTabRecords.isEmpty, "though nothing of it is kept")
    }

    func testTheLockEngagesForAPrivatePageThatIsNotKept() throws {
        let authenticator = FakeAuthenticator()
        let env = makeEnvironment(authenticator: authenticator)
        env.settings.lockPrivateBrowsing = true
        let tab = try XCTUnwrap(env.store.addPrivateTab(url: nil, profileID: env.store.profiles[0].id))
        env.store.recordNavigation(tab.id, url: URL(string: "data:text/html,<p>secret</p>"), title: "")
        env.privateLock.appLeft()
        XCTAssertTrue(env.privateLock.isLocked, "the page was shown again without asking")
    }

    // MARK: A model file that cannot be read is not a new install

    func testAModelFileThatIsThereButCannotBeReadIsLeftAlone() throws {
        let dir = makeTempDirectory()
        let url = dir.appendingPathComponent("model.json")
        let file = SnapshotFile(url: url)
        guard case .missing = file.loadResult() else { return XCTFail("no file is a first launch") }
        try file.save(TabStore.freshSnapshot())
        try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: url.path)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: url.path) }
        guard case .locked = file.loadResult(protectedDataAvailable: false) else { return XCTFail("a file that is there is not a missing one, and the phone has not been unlocked yet: it is read when it is") }
        XCTAssertTrue(FileManager.default.fileExists(atPath: url.path), "not moved aside, and this run must not write over it")
        // With the phone unlocked, waiting will not help: it is set aside like a file that cannot be decoded, and the next launch starts again.
        guard case .unreadable(let aside) = file.loadResult() else { return XCTFail("still unreadable") }
        XCTAssertTrue(aside)
        XCTAssertFalse(FileManager.default.fileExists(atPath: url.path))
        XCTAssertTrue(try FileManager.default.contentsOfDirectory(atPath: dir.path).contains { $0.hasPrefix("model.unreadable-") })
    }

    /// The Share extension reads the model for its list of Spaces. A damaged model it meets first must stay where it is, for the app to set aside with its Snapshots.
    func testAReaderThatIsNotTheAppNeverMovesADamagedModelAside() throws {
        let dir = makeTempDirectory()
        let url = dir.appendingPathComponent("model.json")
        try Data("{ not a model".utf8).write(to: url)
        XCTAssertNil(SnapshotFile(url: url).loadWithoutSettingAside())
        XCTAssertTrue(FileManager.default.fileExists(atPath: url.path), "left where it is")
        XCTAssertFalse(try FileManager.default.contentsOfDirectory(atPath: dir.path).contains { $0.hasPrefix("model.unreadable-") }, "nothing set aside")
        guard case .unreadable(let aside) = SnapshotFile(url: url).loadResult() else { return XCTFail("the app's own start sets it aside") }
        XCTAssertTrue(aside)
        XCTAssertFalse(FileManager.default.fileExists(atPath: url.path))
        // a model that reads well is read by either
        try SnapshotFile(url: url).save(TabStore.freshSnapshot())
        XCTAssertNotNil(SnapshotFile(url: url).loadWithoutSettingAside())
    }

    func testStartingOnAnUnreadableModelNeitherWritesNorPrunes() throws {
        let dir = makeTempDirectory()
        let url = dir.appendingPathComponent("model.json")
        try SnapshotFile(url: url).save(TabStore.freshSnapshot())
        let before = try Data(contentsOf: url)
        // a copy only this phone has
        let kept = dir.appendingPathComponent("Snapshots")
        let files = SnapshotStore(directory: kept)
        let id = UUID()
        try files.write(Data("a copy".utf8), id: id)
        try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: url.path)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: url.path) }
        // and a tab-switcher picture of a tab the saved model has
        let pictureID = UUID()
        let pictures = dir.appendingPathComponent("tab-snapshots")
        try FileManager.default.createDirectory(at: pictures, withIntermediateDirectories: true)
        let picture = pictures.appendingPathComponent("\(pictureID.uuidString).jpg")
        try Data("a picture".utf8).write(to: picture)
        let env = makeEnvironment(directory: dir, snapshotURL: url, protectedDataAvailable: false)
        let tab = try XCTUnwrap(env.store.addTab(url: URL(string: "https://example.com"), in: env.store.spaces[0].id))
        XCTAssertTrue(env.store.close(tab.id), "a change that prunes the pictures of what is not open")
        env.persistNow()
        XCTAssertTrue(FileManager.default.fileExists(atPath: picture.path), "the picture of a tab the saved model has is not pruned against the fresh one")
        try FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: url.path)
        XCTAssertEqual(try Data(contentsOf: url), before, "the person's file is exactly as it was")
        XCTAssertTrue(files.contains(id), "and the copy it refers to was not deleted as an orphan")
    }

    // MARK: A run that starts with the phone locked reads the person's model when it is unlocked

    /// A model with a pin of the person's, saved in `directory`, and the file made unreadable (the phone restarted and was not unlocked yet). `restore` makes it readable.
    private func lockedModel(in directory: URL) throws -> (pin: Node, profileID: UUID, restore: () -> Void) {
        let url = directory.appendingPathComponent("model.json")
        let first = makeEnvironment(directory: directory)
        let pin = try XCTUnwrap(first.store.addPin(url: URL(string: "https://kept.example/")!, title: "Kept", in: first.store.spaces[0].id))
        first.persistNow()
        let profileID = first.store.profiles[0].id
        try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: url.path)
        let restore = { try? FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: url.path) }
        return (pin, profileID, { _ = restore() })
    }

    func testTheModelThatCouldNotBeReadAtStartIsReadWhenThePhoneIsUnlockedAndSavedAfterwards() throws {
        let directory = makeTempDirectory()
        let url = directory.appendingPathComponent("model.json")
        let (pin, profileID, restore) = try lockedModel(in: directory)
        defer { restore() }
        let env = makeEnvironment(directory: directory, protectedDataAvailable: false)
        XCTAssertTrue(env.modelWaitsForUnlock)
        XCTAssertNil(env.store.node(pin.id), "this run began with an empty model of its own")
        XCTAssertNotEqual(env.store.profiles[0].id, profileID)
        // asked while it is still locked: nothing is read, nothing is set aside
        env.phoneWasUnlocked()
        XCTAssertTrue(env.modelWaitsForUnlock)
        XCTAssertFalse(try FileManager.default.contentsOfDirectory(atPath: directory.path).contains { $0.hasPrefix("model.unreadable-") }, "the person's file is not moved aside")
        // the phone is unlocked
        restore()
        env.phoneIsUnlocked = { true }
        let before = env.store.revision
        env.phoneWasUnlocked()
        XCTAssertFalse(env.modelWaitsForUnlock)
        XCTAssertNotNil(env.store.node(pin.id), "the person's pin is in the model the app shows")
        XCTAssertEqual(env.store.profiles.map(\.id), [profileID])
        XCTAssertGreaterThan(env.store.revision, before, "the windows are told")
        // edits are saved from now on, beside what was there
        let opened = try XCTUnwrap(env.store.addTab(url: URL(string: "https://new.example/"), in: env.store.spaces[0].id))
        env.persistNow()
        let saved = try XCTUnwrap(SnapshotFile(url: url).load())
        XCTAssertTrue(saved.nodes.contains { $0.id == pin.id }, "what was kept is still there")
        XCTAssertTrue(saved.nodes.contains { $0.id == opened.id }, "and the edit made after the unlock is saved, not lost at the next start")
    }

    func testAShareCommandWaitsForTheModelAndIsTakenIntoIt() throws {
        let directory = makeTempDirectory()
        let (pin, _, restore) = try lockedModel(in: directory)
        defer { restore() }
        let env = makeEnvironment(directory: directory, protectedDataAvailable: false)
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://shared.example/")!, title: "Shared", spaceID: nil, profileID: nil, origin: "share")
        try env.outbox.append(command)
        env.importOutbox()
        XCTAssertNil(env.store.node(command.id), "not pinned into the empty model")
        XCTAssertEqual(env.outbox.pendingCount(), 1, "and its file waits")
        restore()
        env.phoneIsUnlocked = { true }
        env.phoneWasUnlocked()
        env.importOutbox()
        XCTAssertNotNil(env.store.node(pin.id))
        XCTAssertNotNil(env.store.node(command.id), "taken into the person's model")
        XCTAssertEqual(env.outbox.pendingCount(), 0)
    }

    func testSyncIsNotRunOnTheEmptyModelAndTriesToReadTheSavedOneFirst() async throws {
        let directory = makeTempDirectory()
        let (pin, _, restore) = try lockedModel(in: directory)
        defer { restore() }
        let env = makeEnvironment(directory: directory, protectedDataAvailable: false)
        let report = await env.deliver(reason: .foreground)
        XCTAssertNil(report)
        XCTAssertTrue(env.modelWaitsForUnlock, "still locked: it keeps waiting")
        // unlocked, and the notification was missed: the next sync reads the model before it does anything
        restore()
        env.phoneIsUnlocked = { true }
        _ = await env.deliver(reason: .foreground)
        XCTAssertFalse(env.modelWaitsForUnlock)
        XCTAssertNotNil(env.store.node(pin.id))
    }

    func testPrivateTabsAreReadAfterTheModelBecauseTheyBelongToItsProfiles() throws {
        let directory = makeTempDirectory()
        let url = directory.appendingPathComponent("model.json")
        let first = makeEnvironment(directory: directory)
        let profileID = first.store.profiles[0].id
        let privateTab = try XCTUnwrap(first.store.addPrivateTab(url: URL(string: "https://private.example/")!, profileID: profileID))
        first.persistNow()
        let privateFile = directory.appendingPathComponent("private-tabs.json")
        XCTAssertTrue(FileManager.default.fileExists(atPath: privateFile.path))
        let paths = [url.path, privateFile.path]
        for path in paths { try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: path) }
        defer { for path in paths { try? FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: path) } }
        let env = makeEnvironment(directory: directory, protectedDataAvailable: false)
        XCTAssertTrue(env.store.privateTabs.isEmpty)
        for path in paths { try FileManager.default.setAttributes([.posixPermissions: 0o644], ofItemAtPath: path) }
        env.phoneIsUnlocked = { true }
        env.phoneWasUnlocked()
        XCTAssertEqual(env.store.privateTabs.map(\.id), [privateTab.id], "back, in the Profile they were opened in (the empty model's Profile is not that one)")
        env.persistNow()
        XCTAssertEqual(PrivateTabsFile(url: privateFile).load()?.map(\.id), [privateTab.id], "and saved again, not rewritten without them")
    }

    func testAFileThatStaysUnreadableOnceThePhoneIsUnlockedIsSetAsideAndTheFreshModelIsSaved() throws {
        let directory = makeTempDirectory()
        let url = directory.appendingPathComponent("model.json")
        let (pin, _, restore) = try lockedModel(in: directory)
        defer { restore() }
        let env = makeEnvironment(directory: directory, protectedDataAvailable: false)
        env.phoneIsUnlocked = { true }          // unlocked, and the file still cannot be read: waiting will not help (as at a start with the phone unlocked)
        env.phoneWasUnlocked()
        XCTAssertFalse(env.modelWaitsForUnlock)
        XCTAssertTrue(try FileManager.default.contentsOfDirectory(atPath: directory.path).contains { $0.hasPrefix("model.unreadable-") }, "kept for recovery")
        XCTAssertNil(env.store.node(pin.id))
        let opened = try XCTUnwrap(env.store.addTab(url: URL(string: "https://new.example/"), in: env.store.spaces[0].id))
        env.persistNow()
        XCTAssertTrue(try XCTUnwrap(SnapshotFile(url: url).load()).nodes.contains { $0.id == opened.id }, "this run's work is saved")
    }

    // MARK: A live page is not shown as a saved copy

    func testAPageThatBecameASnapshotIsRebuiltAsOne() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 12, site: "example.com")
        let node = try XCTUnwrap(env.store.addSnapshot(of: nil, url: URL(string: "https://example.com/live")!, title: "T", capture: capture, in: space.id))
        // a live web view for a pin that has a capture: what a pin was when the computer gave it one
        let live = try XCTUnwrap(env.engine.adopt(webView: WKWebView(frame: .zero), as: node))
        XCTAssertFalse(live.isSnapshot)
        env.engine.reconcile()
        XCTAssertNil(env.engine.existingSession(for: node.id), "the live page goes, and the window mounts the copy")
        let rebuilt = try XCTUnwrap(env.engine.session(for: node.id))
        XCTAssertTrue(rebuilt.isSnapshot)
        env.engine.reconcile()
        XCTAssertTrue(env.engine.existingSession(for: node.id) === rebuilt, "a copy that is right is left alone")
    }

    // MARK: Downloads: the list is trimmed, the files are the person's

    func testTheOldestRowsLeaveTheListButTheirFilesStay() throws {
        let dir = makeTempDirectory()
        let center = DownloadCenter(directory: dir.appendingPathComponent("Downloads"), listFile: dir.appendingPathComponent("downloads.json"))
        try FileManager.default.createDirectory(at: center.directory, withIntermediateDirectories: true)
        var first: DownloadCenter.Item?
        for n in 0...DownloadCenter.limit {          // one more than the list keeps
            let item = DownloadCenter.Item(id: UUID(), filename: "f\(n).txt", source: nil, date: Date(timeIntervalSince1970: Double(n)), state: .finished)
            try Data("x".utf8).write(to: center.fileURL(item))
            if n == 0 { first = item }
            center.record(item)
        }
        XCTAssertEqual(center.items.count, DownloadCenter.limit)
        XCTAssertFalse(center.items.contains { $0.id == first?.id }, "the oldest left the list")
        XCTAssertTrue(FileManager.default.fileExists(atPath: center.fileURL(try XCTUnwrap(first)).path), "but its file is still in Files")
    }

    func testARunningDownloadIsNeverTrimmed() throws {
        let dir = makeTempDirectory()
        let center = DownloadCenter(directory: dir.appendingPathComponent("Downloads"), listFile: dir.appendingPathComponent("downloads.json"))
        let running = DownloadCenter.Item(id: UUID(), filename: "big.zip", source: nil, date: Date(timeIntervalSince1970: 0), state: .running)
        center.record(running)
        for n in 1...DownloadCenter.limit { center.record(.init(id: UUID(), filename: "f\(n).txt", source: nil, date: Date(), state: .finished)) }
        XCTAssertEqual(center.items.count, DownloadCenter.limit)
        XCTAssertTrue(center.items.contains { $0.id == running.id }, "the transfer in progress keeps its row; a finished one went instead")
    }
}
