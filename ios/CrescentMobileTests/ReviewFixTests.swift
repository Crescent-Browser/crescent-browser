import CryptoKit
import XCTest
import WebKit
@testable import Crescent

/// Regression tests for defects found in the Codex review of main at 7288a05.
@MainActor
final class ShareImportTests: XCTestCase {
    private func command(url: String = "https://shared.example/p", space: UUID? = nil, profile: UUID? = nil, title: String? = "T") -> OutboxCommand {
        OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: url)!, title: title,
                      spaceID: space, profileID: profile, origin: "share")
    }

    /// A crash after import used to erase the pin: the inbox copy was deleted before the snapshot was written.
    func testThePinIsOnDiskBeforeTheInboxFileIsRemoved() throws {
        let dir = makeTempDirectory()
        let env = makeEnvironment(directory: dir)
        let c = command(space: env.store.spaces[0].id)
        try env.outbox.append(c)
        env.importOutbox()
        XCTAssertTrue(env.outbox.pending().isEmpty)
        let onDisk = try XCTUnwrap(SnapshotFile(url: dir.appendingPathComponent("model.json")).load())
        XCTAssertTrue(onDisk.nodes.contains { $0.id == c.id }, "The saved snapshot already holds the pin")
    }

    func testAFailedSnapshotWriteKeepsTheInboxFileForRetry() throws {
        let dir = makeTempDirectory()
        // The snapshot's parent is a regular file, so every save fails.
        let blocker = dir.appendingPathComponent("blocker")
        try Data("x".utf8).write(to: blocker)
        let env = makeEnvironment(directory: dir, snapshotURL: blocker.appendingPathComponent("model.json"))
        let c = command(space: env.store.spaces[0].id)
        try env.outbox.append(c)
        env.importOutbox()
        XCTAssertEqual(env.outbox.pending().map(\.command.id), [c.id], "Not removed: the pin is not durable yet")
        env.importOutbox()
        XCTAssertEqual(env.store.pinned(in: env.store.spaces[0].id).count, 1, "A retry does not pin twice")
    }

    func testADeletedSpaceFallsBackWithinTheSameProfileNotAnother() async throws {
        let env = makeEnvironment()
        let store = env.store
        let personal = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let workHome = store.spaces(in: work.id)[0]
        store.lastSpaceID = personal.id                          // the phone is looking at Personal
        let c = command(space: UUID(), profile: work.id)         // the shared Space has since been deleted
        try env.outbox.append(c)
        env.importOutbox()
        XCTAssertEqual(store.node(c.id)?.spaceID, workHome.id)
        XCTAssertEqual(store.node(c.id)?.profileID, work.id, "A Work page never lands in Personal")
        XCTAssertEqual(store.node(c.id)?.spaceID, workHome.id, "The destination actually used")
        await wipe(env, profile: work.id)
    }

    func testAnUnspecifiedDestinationIsResolvedWhenThePinIsMade() throws {
        let env = makeEnvironment()
        let c = command()
        try env.outbox.append(c)
        env.importOutbox()
        XCTAssertNotNil(env.store.node(c.id)?.spaceID)
        XCTAssertNotNil(env.store.node(c.id)?.profileID)
    }

    func testHugeTitlesAreBoundedAndNonWebAddressesAreRefused() throws {
        let env = makeEnvironment()
        let long = String(repeating: "t", count: 100_000)
        let big = command(title: long)
        let sneaky = command(url: "javascript:alert(1)")
        try env.outbox.append(big)
        try env.outbox.append(sneaky)
        env.importOutbox()
        XCTAssertEqual(env.store.node(big.id)?.title.count, OutboxCommand.maxTitleLength)
        XCTAssertNil(env.store.node(sneaky.id), "Only http and https addresses become pins")
        XCTAssertTrue(env.outbox.pending().isEmpty, "A refused command is dropped, not retried forever")
    }

    /// The extension must write to the real shared container; a private fallback would look saved and reach no one.
    func testTheShareExtensionHasARealSharedContainer() {
        XCTAssertNotNil(AppGroup.sharedContainerURL, "App Group entitlement is applied to this build")
        XCTAssertNotNil(Outbox.sharedWithApp)
    }

    func testAppendIsIdempotentByIDEvenWithADifferentTimestamp() throws {
        let outbox = Outbox(directory: makeTempDirectory())
        var c = command()
        let first = try outbox.append(c)
        c.createdAt = c.createdAt.addingTimeInterval(5)
        XCTAssertEqual(try outbox.append(c), first)
        XCTAssertEqual(outbox.pendingCount(), 1)
    }

    func testPendingWithALimitReturnsTheOldestWithoutDecodingTheRest() throws {
        let outbox = Outbox(directory: makeTempDirectory())
        let base = Date(timeIntervalSince1970: 1_700_000_000)
        for n in 0..<120 {
            try outbox.append(OutboxCommand(id: UUID(), kind: .pinURL, createdAt: base.addingTimeInterval(Double(n)),
                                            url: URL(string: "https://\(n).example")!, title: "\(n)", spaceID: nil, profileID: nil, origin: "t"))
        }
        let firstFifty = outbox.pending(limit: 50)
        XCTAssertEqual(firstFifty.count, 50)
        XCTAssertEqual(firstFifty.first?.command.title, "0")
        XCTAssertEqual(firstFifty.last?.command.title, "49")
        XCTAssertEqual(outbox.pendingCount(), 120)
    }

    func testRemovingAFileThatIsAlreadyGoneIsNotAnError() throws {
        let outbox = Outbox(directory: makeTempDirectory())
        let file = try outbox.append(command())
        try outbox.remove(file)
        XCTAssertNoThrow(try outbox.remove(file))
    }
}

final class KeyAndRouteReviewTests: XCTestCase {
    /// Two processes (the app and a background launch) creating the key together.
    func testConcurrentFirstUseYieldsOneKeyForEveryone() throws { try concurrentFirstUse(secureEnclave: false) }

    /// The same with the Secure Enclave key: two permanent keys under one tag would make "the" key ambiguous.
    func testConcurrentFirstUseYieldsOneSecureEnclaveKeyForEveryone() throws {
        try XCTSkipUnless(SecureEnclave.isAvailable, "no Secure Enclave here")
        try concurrentFirstUse(secureEnclave: true)
    }

    private func concurrentFirstUse(secureEnclave: Bool) throws {
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        defer { DeviceKeyStore(service: service, allowSecureEnclave: secureEnclave).delete() }
        let keys = SendableBox<[Data]>([])
        let errors = SendableBox<[Error]>([])
        let lock = NSLock()
        DispatchQueue.concurrentPerform(iterations: 12) { _ in
            let store = DeviceKeyStore(service: service, allowSecureEnclave: secureEnclave)     // separate instances: only the process-wide lock orders them
            do {
                let key = try store.loadOrCreate()
                lock.lock(); keys.value.append(key.publicKeyX963); lock.unlock()
            } catch { lock.lock(); errors.value.append(error); lock.unlock() }
        }
        XCTAssertTrue(errors.value.isEmpty, "\(errors.value)")
        XCTAssertEqual(Set(keys.value).count, 1, "Everyone ended up with the same identity")
    }

    func testStaleProbeResultsFromAnEarlierNetworkAreIgnored() {
        let lan = Route(kind: .sameNetwork, endpoint: "desk.local:7443")
        let tail = Route(kind: .tailnet, endpoint: "100.64.0.9:7443")
        let t0 = Date(timeIntervalSince1970: 1_700_000_000)
        var p = RoutePlanner()
        p.setRoutes([lan, tail], now: t0)
        let oldGeneration = p.generation
        for i in 1...3 { p.report(lan, success: false, now: t0.addingTimeInterval(Double(i))) }
        XCTAssertEqual(p.current, tail)
        p.networkChanged(now: t0.addingTimeInterval(4))
        p.setRoutes([lan, tail], now: t0.addingTimeInterval(5))                 // rediscovered on the new network
        p.report(lan, success: true, now: t0.addingTimeInterval(30), generation: oldGeneration)
        p.report(lan, success: true, now: t0.addingTimeInterval(31), generation: oldGeneration)
        XCTAssertEqual(p.current, tail, "Two late successes from the old network do not promote the LAN route")
        p.report(lan, success: true, now: t0.addingTimeInterval(32))
        p.report(lan, success: true, now: t0.addingTimeInterval(33))
        XCTAssertEqual(p.current, lan, "Fresh successes still do")
    }
}

// MARK: - Extensions (Codex review)

@available(iOS 18.4, *)
@MainActor
final class ExtensionReviewTests: XCTestCase {
    private var server: LocalServer!
    override func setUp() async throws { server = try LocalServer(); try await server.start() }
    override func tearDown() async throws { server.stop() }

    struct SlowSource: ExtensionPackageSource {
        let data: Data
        func fetch(id: String) async throws -> Data { try await Task.sleep(for: .milliseconds(150)); return data }
    }

    private func make() -> (AppEnvironment, ExtensionManager, (id: String, data: Data)) {
        let env = makeEnvironment()
        let manager = env.extensions!
        let package = TestExtension.crx()
        manager.source = StubSource(packages: [package.id: package.data])
        manager.permissionPolicy = .grantAll
        return (env, manager, package)
    }

    /// A length longer than the header used to trap the whole app before any signature check.
    func testAHostileProtobufLengthIsRefusedNotFatal() {
        var header = Data([0x12])                                   // field 2, length-delimited
        header.append(contentsOf: [UInt8](repeating: 0xFF, count: 9) + [0x01])   // a varint of 2^64 - 1
        var crx = Data("Cr24".utf8)
        crx.append(le32: 3); crx.append(le32: UInt32(header.count)); crx.append(header); crx.append(Data(repeating: 0, count: 16))
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: String(repeating: "a", count: 32))) {
            XCTAssertEqual($0 as? CRXPackage.CRXError, .malformedHeader)
        }
    }

    func testTwoAddsOfOneExtensionCannotRace() async throws {
        let (env, manager, package) = make()
        manager.source = SlowSource(data: package.data)
        let profile = env.store.profiles[0].id
        async let first = manager.prepare(id: package.id, profileID: profile)
        try await Task.sleep(for: .milliseconds(40))
        do { _ = try await manager.prepare(id: package.id, profileID: profile); XCTFail("second add should be refused") }
        catch { XCTAssertEqual(error as? ExtensionManager.ExtensionError, .busy) }
        let prepared = try await first
        _ = try await manager.commit(prepared)
        do { _ = try await manager.commit(prepared); XCTFail("a prepared extension is single-use") }
        catch { XCTAssertEqual(error as? ExtensionManager.ExtensionError, .busy) }
        XCTAssertEqual(manager.registry.records.count, 1)
        await manager.remove(id: package.id, profileID: profile)
    }

    func testAProfileDeletedWhileAnInstallWasPendingGetsNoExtension() async throws {
        let (env, manager, package) = make()
        let work = env.store.addProfile(named: "Work")
        let prepared = try await manager.prepare(id: package.id, profileID: work.id)
        env.store.deleteProfile(work.id)
        do { _ = try await manager.commit(prepared); XCTFail("must not install into a deleted Profile") }
        catch { XCTAssertEqual(error as? ExtensionManager.ExtensionError, .unknownProfile) }
        XCTAssertTrue(manager.registry.records.isEmpty)
        XCTAssertFalse(FileManager.default.fileExists(atPath: manager.root.appendingPathComponent(work.id.uuidString).path))
    }

    func testAFailedUnpackLeavesNothingBehind() async throws {
        let (env, manager, _) = make()
        let keys = Fixtures.rsaKeys()
        // A package whose second file has a wrong checksum: the first file is already written when it fails.
        var zip = Fixtures.zip([.init(name: "manifest.json", data: Data(TestExtension.manifest.utf8)), .init(name: "b.js", data: Data("hello world".utf8))])
        zip[zip.range(of: Data("hello world".utf8))!.lowerBound] ^= 0xFF
        manager.source = StubSource(packages: [keys.id: Fixtures.crx3(zip: zip, signer: keys)])
        do { _ = try await manager.prepare(id: keys.id, profileID: env.store.profiles[0].id); XCTFail("corrupt package") } catch {}
        let staging = manager.root.appendingPathComponent("staging")
        XCTAssertTrue(((try? FileManager.default.contentsOfDirectory(atPath: staging.path)) ?? []).isEmpty, "No half-unpacked files")
    }

    /// An adapter handed out before a page changed Profile must stop working.
    func testAnOldProfilesTabAdapterCannotTouchAPageThatMoved() async throws {
        let (env, manager, package) = make()
        let store = env.store
        let personal = store.profiles[0]
        let work = store.addProfile(named: "Work")
        _ = try await manager.install(id: package.id, profileID: personal.id)
        let context = try XCTUnwrap(manager.context(id: package.id, profileID: personal.id))
        let tab = store.addTab(url: URL(string: "https://personal.example/secret")!, title: "Secret", in: store.spaces[0].id)!
        let adapter = manager.tab(tab.id)
        XCTAssertEqual(adapter.title(for: context), "Secret")

        store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces(in: work.id)[0].id, parentID: nil, index: 0))
        XCTAssertNil(adapter.title(for: context), "The Personal extension no longer sees a tab that is now in Work")
        XCTAssertNil(adapter.url(for: context))
        let pinned = expectation(description: "pin refused")
        adapter.setPinned(true, for: context) { error in XCTAssertNotNil(error); pinned.fulfill() }
        await fulfillment(of: [pinned], timeout: 2)
        XCTAssertEqual(store.node(tab.id)?.section, .today, "...and cannot change it")
        XCTAssertFalse(manager.tab(tab.id) === adapter, "A new adapter belongs to the new Profile")
        XCTAssertEqual(manager.tab(tab.id).profileID, work.id)
        await manager.remove(id: package.id, profileID: personal.id)
        await wipe(env, profile: work.id)
    }

    func testTheRegistryDropsDamagedRecordsAndKeepsMemoryInStepWithDisk() throws {
        let dir = makeTempDirectory()
        let file = dir.appendingPathComponent("extensions.json")
        let good = ExtensionRecord(id: "abcdefghijklmnopabcdefghijklmnop", profileID: UUID(), name: "G", version: "1", enabled: true,
                                   origin: .manual, directoryName: "abcdefghijklmnopabcdefghijklmnop", installedAt: Date(),
                                   notes: [], grantedPermissions: [], grantedHosts: [])
        var evil = good; evil.id = "../../Library"; evil.directoryName = "../../Library"
        try JSONEncoder.crescent.encode([good, evil]).write(to: file)
        let registry = ExtensionRegistry(file: file)
        XCTAssertEqual(registry.records.map(\.id), [good.id], "A record that could name a path outside Extensions/ is ignored")

        // A save that fails must not leave memory ahead of disk.
        let blocker = dir.appendingPathComponent("blocker")
        try Data("x".utf8).write(to: blocker)
        let failing = ExtensionRegistry(file: blocker.appendingPathComponent("extensions.json"))
        XCTAssertThrowsError(try failing.upsert(good))
        XCTAssertTrue(failing.records.isEmpty)
    }

    func testTheDownloadStopsAtItsLimit() async throws {
        let id = "abcdefghijklmnopabcdefghijklmnop"
        let small = WebStoreSource(base: server.url("/blob"), maxBytes: 1000)
        do { _ = try await small.fetch(id: id); XCTFail("over the limit") }
        catch { XCTAssertEqual(error as? WebStoreSource.FetchError, .tooLarge) }
        let roomy = WebStoreSource(base: server.url("/blob"), maxBytes: 10_000)
        let data = try await roomy.fetch(id: id)
        XCTAssertEqual(data.count, 2048)
    }

    func testZipRefusesDuplicateAndConflictingNamesAndOverlap() {
        XCTAssertThrowsError(try ZipArchive(data: Fixtures.zip([.init(name: "a.js", data: Data("1".utf8)), .init(name: "a.js", data: Data("2".utf8))])), "duplicate")
        XCTAssertThrowsError(try ZipArchive(data: Fixtures.zip([.init(name: "a.js", data: Data("1".utf8)), .init(name: "A.JS", data: Data("2".utf8))])), "case-folded duplicate")
        XCTAssertThrowsError(try ZipArchive(data: Fixtures.zip([.init(name: "lib", data: Data("1".utf8)), .init(name: "lib/x.js", data: Data("2".utf8))])), "file and folder")
        // Two directory entries that point at the same stored bytes.
        var zip = Fixtures.zip([.init(name: "a.txt", data: Data("one".utf8)), .init(name: "b.txt", data: Data("two".utf8))])
        let eocd = zip.range(of: Data([0x50, 0x4b, 0x05, 0x06]), options: .backwards)!.lowerBound
        let directoryOffset = Int(zip[eocd + 16]) | Int(zip[eocd + 17]) << 8 | Int(zip[eocd + 18]) << 16
        let secondEntry = directoryOffset + 46 + 5                                  // after the first entry (46 + "a.txt")
        zip.replaceSubrange((secondEntry + 42)..<(secondEntry + 46), with: [0, 0, 0, 0])   // second entry's local offset := first's
        XCTAssertThrowsError(try ZipArchive(data: zip), "overlapping")
    }

    func testAStreamLongerThanDeclaredIsRefused() throws {
        var zip = Fixtures.zip([.init(name: "a.txt", data: Data(String(repeating: "abc", count: 50).utf8), deflate: true)])
        let eocd = zip.range(of: Data([0x50, 0x4b, 0x05, 0x06]), options: .backwards)!.lowerBound
        let directoryOffset = Int(zip[eocd + 16]) | Int(zip[eocd + 17]) << 8 | Int(zip[eocd + 18]) << 16
        zip.replaceSubrange((directoryOffset + 24)..<(directoryOffset + 28), with: [10, 0, 0, 0])   // claims 10 bytes; stream holds 150
        let archive = try ZipArchive(data: zip)
        XCTAssertThrowsError(try archive.contents(of: archive.entries[0]))
    }
}

// MARK: - Model and shell (Codex review)

@MainActor
final class ModelReviewTests: XCTestCase {
    private let a = URL(string: "https://a.example/")!
    private let b = URL(string: "https://b.example/")!

    // Profile isolation on move
    func testAMovedPageAndItsSavedHistoryNeverCarryTheOldProfile() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let tab = store.addTab(url: a, in: store.spaces[0].id)!
        let personal = tab.profileID
        // A saved history for the tab in Personal.
        env.engine.states.save(Data("personal-history".utf8), for: tab.id, profile: personal, url: a)
        XCTAssertNotNil(env.engine.states.load(tab.id, profile: personal, matching: a))
        store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces(in: work.id)[0].id, parentID: nil, index: 0))
        XCTAssertNil(env.engine.states.load(tab.id, profile: work.id, matching: a), "Work never gets Personal's history")
        env.engine.saveAllStates()      // prunes by (tab, profile)
        XCTAssertNil(env.engine.states.load(tab.id, profile: personal, matching: a), "The old Profile's copy is deleted")
    }

    func testASavedHistoryIsIgnoredIfThePageHasMovedOn() {
        let states = InteractionStateStore(directory: makeTempDirectory())
        let node = UUID(), profile = UUID()
        states.save(Data("blob".utf8), for: node, profile: profile, url: a)
        XCTAssertNotNil(states.load(node, profile: profile, matching: a))
        XCTAssertNil(states.load(node, profile: profile, matching: b), "The model is newer than the blob: use the model")
    }

    func testAMovedLivePageIsRebuiltInItsNewProfile() throws {
        let env = makeEnvironment()
        let store = env.store
        let work = store.addProfile(named: "Work")
        let tab = store.addTab(url: nil, in: store.spaces[0].id)!
        let before = try XCTUnwrap(env.engine.session(for: tab.id))
        store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces(in: work.id)[0].id, parentID: nil, index: 0))
        XCTAssertNil(env.engine.existingSession(for: tab.id), "The change itself drops the session; nothing can reuse it")
        let after = try XCTUnwrap(env.engine.session(for: tab.id))
        XCTAssertFalse(before === after)
        XCTAssertTrue(after.webView.configuration.websiteDataStore === env.engine.profileStores.store(for: work.id))
    }

    /// WebKit hands `createWebViewWith` a copy of the opener's configuration: it must carry the opener's store.
    func testAnOpenersConfigurationCarriesItsProfilesStore() throws {
        let env = makeEnvironment()
        let tab = env.store.addTab(url: nil, in: env.store.spaces[0].id)!
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        XCTAssertTrue(session.webView.configuration.websiteDataStore === env.engine.profileStores.store(for: tab.profileID))
    }

    func testPagesDoNotLoadUntilTheBlockingRulesAreReady() async throws {
        let server = try LocalServer(); try await server.start(); defer { server.stop() }
        let env = makeEnvironment(rulesReady: false)
        let tab = env.store.addTab(url: server.url("/page/1"), in: env.store.spaces[0].id)!
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        try await Task.sleep(for: .milliseconds(400))
        XCTAssertFalse(session.hasContent, "Nothing was requested before the rules were attached")
        XCTAssertNil(session.webView.url)
        await env.engine.prepare()
        XCTAssertTrue(env.engine.rulesReady)
        let deadline = Date().addingTimeInterval(15)
        while session.webView.url == nil, Date() < deadline { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(session.webView.url?.path, "/page/1", "It loads as soon as the rules are in")
    }

    // Model integrity
    func testMovingAFolderHoldingASplitCarriesThePanesToo() {
        let store = TabStore()
        let space = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let workSpace = store.spaces(in: work.id)[0]
        let p1 = store.addPin(url: a, in: space.id)!, p2 = store.addPin(url: b, in: space.id)!
        let split = store.makeSplit([p1.id, p2.id])!
        let folder = store.createFolder(named: "F", in: space.id)!
        XCTAssertTrue(store.move(split.id, to: Placement(section: .pinned, spaceID: space.id, parentID: folder.id, index: nil)))
        XCTAssertTrue(store.move(folder.id, to: Placement(section: .pinned, spaceID: workSpace.id, parentID: nil, index: nil)))
        for id in [split.id, p1.id, p2.id] {
            XCTAssertEqual(store.node(id)?.profileID, work.id)
            XCTAssertEqual(store.node(id)?.spaceID, workSpace.id)
        }
        XCTAssertTrue(store.deleteProfile(store.profiles[0].id))
        XCTAssertNotNil(store.node(p1.id), "Deleting the old Profile does not take the moved panes with it")
    }

    func testAVeryDeepFolderTreeStillRefusesACycle() {
        let store = TabStore()
        let space = store.spaces[0]
        var parent: UUID? = nil
        var ids: [UUID] = []
        for n in 0..<120 {
            let folder = store.createFolder(named: "f\(n)", in: space.id, parentID: parent)!
            ids.append(folder.id); parent = folder.id
        }
        XCTAssertFalse(store.move(ids[0], to: Placement(section: .pinned, spaceID: space.id, parentID: ids[119], index: nil)),
                       "A folder cannot move under its own 119th descendant")
        XCTAssertEqual(store.ancestors(of: ids[119]).count, 119)
    }

    func testUnsplittingPutsThePanesBackWhereTheSplitWasInItsFolder() {
        let store = TabStore()
        let space = store.spaces[0]
        let folder = store.createFolder(named: "F", in: space.id)!
        let first = store.addPin(url: a, in: space.id, parentID: folder.id)!
        let p1 = store.addPin(url: a, in: space.id, parentID: folder.id)!, p2 = store.addPin(url: b, in: space.id, parentID: folder.id)!
        let last = store.addPin(url: b, in: space.id, parentID: folder.id)!
        // Only top-level pages can be split: lift two out, split, put the split back inside.
        let top1 = store.addPin(url: a, in: space.id)!, top2 = store.addPin(url: b, in: space.id)!
        let split = store.makeSplit([top1.id, top2.id])!
        XCTAssertTrue(store.move(split.id, to: Placement(section: .pinned, spaceID: space.id, parentID: folder.id, index: 2)))
        store.dissolveSplit(split.id)
        let inFolder = store.children(of: folder.id).map(\.id)
        XCTAssertTrue(inFolder.contains(top1.id) && inFolder.contains(top2.id), "The panes stay in the folder")
        XCTAssertEqual(inFolder.firstIndex(of: top1.id).map { $0 + 1 }, inFolder.firstIndex(of: top2.id), "In order, side by side")
        _ = (first, p1, p2, last)
    }

    func testSplitsNeedDistinctPagesOfOneProfileAndNeverFavorites() {
        let store = TabStore()
        let space = store.spaces[0]
        let t = store.addTab(url: a, in: space.id)!
        XCTAssertNil(store.makeSplit([t.id, t.id]), "The same page twice")
        let work = store.addProfile(named: "Work")
        let f1 = store.addTab(url: a, in: space.id)!, f2 = store.addTab(url: b, in: store.spaces(in: work.id)[0].id)!
        store.setFavorite(f1.id, true); store.setFavorite(f2.id, true)
        XCTAssertNil(store.makeSplit([f1.id, f2.id]), "Favorites of different Profiles, or any Favorites")
    }

    func testAFolderOnlyHoldsItemsOfItsOwnSpace() {
        let store = TabStore()
        let personal = store.spaces[0]
        let other = store.addSpace(named: "Other", in: personal.profileID)!
        let folder = store.createFolder(named: "F", in: personal.id)!
        XCTAssertNil(store.addPin(url: a, in: other.id, parentID: folder.id), "A pin of another Space cannot go in this folder")
        XCTAssertNil(store.createFolder(named: "G", in: other.id, parentID: folder.id))
        let pin = store.addPin(url: a, in: other.id)!
        XCTAssertFalse(store.move(pin.id, to: Placement(section: .pinned, spaceID: other.id, parentID: folder.id, index: nil)))
    }

    func testARenameSurvivesNavigationAndCanBeCleared() {
        let store = TabStore()
        let pin = store.addPin(url: a, title: "Inbox", in: store.spaces[0].id)!
        store.rename(pin.id, to: "Work mail")
        store.recordNavigation(pin.id, url: b, title: "Inbox (3)")
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Work mail")
        store.rename(pin.id, to: "  ")
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Inbox (3)", "An empty name gives the page's own title back")
    }

    func testClosingAPinSendsItBackToItsSavedPage() {
        let store = TabStore()
        let pin = store.addPin(url: a, in: store.spaces[0].id)!
        store.recordNavigation(pin.id, url: b, title: nil)
        store.resetToSavedURL(pin.id)
        XCTAssertEqual(store.node(pin.id)?.url, a)
    }

    func testClearTodayArchivesEverythingExceptTheVisibleSplit() {
        let store = TabStore()
        let space = store.spaces[0]
        let tabs = (0..<6).map { store.addTab(url: URL(string: "https://\($0).example")!, in: space.id)! }
        let keep = store.makeSplit([tabs[0].id, tabs[1].id])!
        let other = store.makeSplit([tabs[2].id, tabs[3].id])!
        let closed = store.clearToday(in: space.id, keeping: tabs[1].id)      // the active page is a pane of `keep`
        XCTAssertNotNil(store.node(keep.id), "The split on screen survives intact")
        XCTAssertEqual(store.panes(of: keep.id).count, 2)
        XCTAssertNil(store.node(other.id))
        XCTAssertEqual(Set(closed), Set([tabs[2].id, tabs[3].id, tabs[4].id, tabs[5].id]))
        XCTAssertEqual(Set(store.archive.map(\.id)), Set(closed), "Nothing was deleted outright: all of it is in the Archive")
        XCTAssertNotNil(store.restore(tabs[2].id))
    }

    // Persistence
    func testASnapshotWithNoSpacesIsRepairedNotInstalled() {
        let empty = ModelSnapshot(profiles: [], spaces: [], nodes: [], archive: [], lastSpaceID: nil)
        XCTAssertNil(empty.repaired())
        let store = TabStore(snapshot: empty)
        XCTAssertFalse(store.spaces.isEmpty, "A usable model is built instead")
    }

    func testRepairDropsOrphansCutsCyclesAndFixesLastSpace() {
        let store = TabStore()
        let space = store.spaces[0]
        let f1 = store.createFolder(named: "1", in: space.id)!, f2 = store.createFolder(named: "2", in: space.id, parentID: f1.id)!
        var snapshot = store.snapshot
        snapshot.nodes[snapshot.nodes.firstIndex { $0.id == f1.id }!].parentID = f2.id          // a cycle
        snapshot.nodes.append(Node(id: UUID(), profileID: UUID(), spaceID: UUID(), section: .today, kind: .page, parentID: nil,
                                   title: "orphan", url: a, savedURL: nil, createdAt: Date(), lastActiveAt: Date()))
        snapshot.lastSpaceID = UUID()
        let repaired = snapshot.repaired()
        XCTAssertNotNil(repaired)
        XCTAssertEqual(repaired?.nodes.count, 2, "The orphan is dropped")
        XCTAssertTrue(repaired?.nodes.contains { $0.parentID == nil } ?? false, "A parent cycle is cut")
        XCTAssertEqual(repaired?.lastSpaceID, space.id)
    }

    func testANewerAppsFileIsLeftAloneAndNeverPruned() throws {
        let dir = makeTempDirectory()
        let url = dir.appendingPathComponent("model.json")
        var newer = TabStore.freshSnapshot()
        newer.version = ModelSnapshot.currentVersion + 1
        try SnapshotFile(url: url).save(newer)
        let before = try Data(contentsOf: url)
        let states = InteractionStateStore(directory: dir.appendingPathComponent("tab-state"))
        let someTab = UUID(), someProfile = UUID()
        states.save(Data("keep me".utf8), for: someTab, profile: someProfile, url: nil)

        let env = AppEnvironment(snapshotFile: SnapshotFile(url: url), settings: AppSettings(defaults: UserDefaults(suiteName: "newer-\(UUID())")!),
                                 outbox: Outbox(directory: dir.appendingPathComponent("outbox")),
                                 states: states,
                                 blocker: ContentBlocker(bundle: .main, overrideDirectory: dir.appendingPathComponent("b")),
                                 extensionsRoot: dir.appendingPathComponent("x"))
        _ = env.store.addTab(url: a, in: env.store.spaces[0].id)
        env.persistNow()
        XCTAssertEqual(try Data(contentsOf: url), before, "The newer app's file is byte-for-byte untouched")
        XCTAssertNotNil(states.load(someTab, profile: someProfile, matching: nil), "Its tab histories are not pruned")
    }

    // Shell
    /// A fresh window takes no page from the background and makes no empty tab: it says there are no open tabs (+ opens one).
    func testAFreshWindowMakesNoEmptyTabNorTakesABackgroundOne() {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let background = env.store.addTab(url: a, in: space.id)!
        let first = BrowserViewController(environment: env, state: WindowState(spaceID: space.id, activeNodeID: background.id))
        first.loadViewIfNeeded()
        let other = env.store.addTab(url: b, in: space.id)!                      // a page open in the background
        let state = WindowState.restored(from: nil, store: env.store, startFresh: true)
        let second = BrowserViewController(environment: env, state: state)
        let count = env.store.nodes.count
        second.loadViewIfNeeded()
        XCTAssertEqual(env.store.nodes.count, count, "no empty tab is made")
        XCTAssertNil(state.activeNodeID, "nor a background page taken")
        XCTAssertNotEqual(state.activeNodeID, other.id)
    }

    func testTwoWindowsNeverShowTheSamePageAndHandOffDoesNotRecurse() {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let pages = (0..<3).map { env.store.addTab(url: URL(string: "https://\($0).example")!, in: space.id)! }
        let one = BrowserViewController(environment: env, state: WindowState(spaceID: space.id, activeNodeID: pages[0].id))
        one.loadViewIfNeeded()
        let two = BrowserViewController(environment: env, state: WindowState(spaceID: space.id, activeNodeID: pages[1].id))
        two.loadViewIfNeeded()
        two.select(pages[0].id)                                                  // takes window one's page
        XCTAssertEqual(two.mountedNodeIDs, [pages[0].id])
        XCTAssertTrue(Set(one.mountedNodeIDs).isDisjoint(with: two.mountedNodeIDs), "Window one moved on: \(one.mountedNodeIDs)")
        XCTAssertFalse(one.mountedNodeIDs.isEmpty)
    }

    func testADialogFromAHiddenPageIsDismissedNotLeftHanging() async throws {
        let server = try LocalServer(); try await server.start(); defer { server.stop() }
        let env = makeEnvironment()
        let tab = env.store.addTab(url: nil, in: env.store.spaces[0].id)!
        let session = try XCTUnwrap(env.engine.session(for: tab.id))
        XCTAssertFalse(session.canPresent(), "No window shows this page")
        session.load(server.url("/page/1"))
        let deadline = Date().addingTimeInterval(15)
        while (session.webView.isLoading || session.webView.url == nil), Date() < deadline { try await Task.sleep(for: .milliseconds(50)) }
        // The page asks a question nobody can see. It must be answered with "no", not wait forever.
        let answer = try await session.webView.evaluateJavaScript("confirm('Delete everything?')") as? Bool
        XCTAssertEqual(answer, false)
    }

    func testAFragmentStaysPartOfTheAddress() {
        let google = SearchEngine.engine("google")
        XCTAssertEqual(URLResolver.resolve("docs.example#notes", searchEngine: google)?.host, "docs.example")
        XCTAssertEqual(URLResolver.resolve("docs.example#notes", searchEngine: google)?.fragment, "notes", "Not sent to the search provider")
        XCTAssertEqual(URLResolver.resolve("localhost:3000#x", searchEngine: google)?.port, 3000)
    }

    func testRestoringAWindowIgnoresAPageThatLeftItsSpace() {
        let store = TabStore()
        let personal = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let tab = store.addTab(url: a, in: personal.id)!
        let state = WindowState(spaceID: personal.id, activeNodeID: tab.id)
        let activity = state.activity()
        store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces(in: work.id)[0].id, parentID: nil, index: 0))
        let restored = WindowState.restored(from: activity, store: store)
        XCTAssertEqual(restored.spaceID, personal.id)
        XCTAssertNotEqual(restored.activeNodeID, tab.id, "The page now belongs to Work")
    }
}

final class CRXBoundsTests: XCTestCase {
    func testAnOversizedHeaderIsRefusedBeforeAnyCryptography() {
        var crx = Data("Cr24".utf8)
        crx.append(le32: 3); crx.append(le32: 300_000); crx.append(Data(repeating: 0, count: 300_100))
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: String(repeating: "a", count: 32))) {
            XCTAssertEqual($0 as? CRXPackage.CRXError, .malformedHeader)
        }
    }

    func testTooManyProofsAreRefused() throws {
        let keys = Fixtures.rsaKeys()
        let zip = Fixtures.zip([.init(name: "manifest.json", data: Data("{}".utf8))])
        let good = Fixtures.crx3(zip: zip, signer: keys)
        // Rebuild the header with 17 copies of the (valid) proof.
        let headerLength = Int(good[8]) | Int(good[9]) << 8 | Int(good[10]) << 16
        let header = good[12..<(12 + headerLength)]
        var reader = ProtoReader([UInt8](header))
        var proofBody = Data(), signedHeader = Data()
        while let field = try reader.next() {
            guard case .bytes(let value) = field.payload else { continue }
            if field.number == 2 { proofBody = Data(value) } else if field.number == 10000 { signedHeader = Data(value) }
        }
        var many = Data()
        for _ in 0..<17 { many.append(Fixtures.proto(field: 2, bytes: proofBody)) }
        many.append(Fixtures.proto(field: 10000, bytes: signedHeader))
        var crx = Data("Cr24".utf8)
        crx.append(le32: 3); crx.append(le32: UInt32(many.count)); crx.append(many); crx.append(zip)
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: keys.id)) { XCTAssertEqual($0 as? CRXPackage.CRXError, .malformedHeader) }
        XCTAssertNoThrow(try CRXPackage(data: good, expectedID: keys.id), "A normal package is still accepted")
    }
}
