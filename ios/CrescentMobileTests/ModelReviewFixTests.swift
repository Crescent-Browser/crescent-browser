import CrescentCore
import WebKit
import XCTest
@testable import Crescent

/// What the static review of the model, storage and UI found (2026-11-28), each as the failure it described.
@MainActor
final class ModelReviewFixTests: XCTestCase {
    private func cookie(_ name: String) -> HTTPCookie {
        HTTPCookie(properties: [.domain: "example.com", .path: "/", .name: name, .value: "v", .expires: Date().addingTimeInterval(3600)])!
    }

    private func waitUntil(_ timeout: TimeInterval = 15, _ condition: () async -> Bool) async -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if await condition() { return true }
            try? await Task.sleep(for: .milliseconds(200))
        }
        return await condition()
    }

    /// A Profile's website data store with a cookie in it (no reference kept: WebKit refuses to erase a store something holds).
    private func storeWithData(_ env: AppEnvironment, _ id: UUID) async {
        await env.engine.profileStores.store(for: id).httpCookieStore.setCookie(cookie("c"))
    }

    // MARK: A model that is set aside takes its Snapshot files with it

    func testAModelSetAsideForRecoveryKeepsItsSnapshotFiles() throws {
        let dir = makeTempDirectory()
        // one row the app cannot read: the file is kept for recovery and a fresh model starts
        try Data(#"{"version":\#(ModelSnapshot.currentVersion),"nodes":"not a list"}"#.utf8).write(to: dir.appendingPathComponent("model.json"))
        let files = SnapshotStore(directory: dir.appendingPathComponent("Snapshots"))
        let id = UUID()
        try files.write(Data("a page only this phone has".utf8), id: id)
        let env = makeEnvironment(directory: dir)
        let names = try FileManager.default.contentsOfDirectory(atPath: dir.path)
        XCTAssertTrue(names.contains { $0.hasPrefix("model.unreadable-") }, "the model is kept: \(names)")
        let aside = try XCTUnwrap(names.first { $0.hasPrefix("Snapshots.unreadable-") }, "and its files with it: \(names)")
        XCTAssertTrue(FileManager.default.fileExists(atPath: dir.appendingPathComponent(aside).appendingPathComponent("\(id.uuidString.lowercased()).html").path))
        XCTAssertFalse(env.snapshotFiles.contains(id), "the fresh model starts with none")
    }

    // MARK: A Profile that goes takes its website data

    /// WebKit itself is stood in for: its network process keeps a store's session after the last page is gone for longer than any test can wait ("Data store is in use
    /// (by network process)", seen for 40 seconds in the full suite), so the real erase is not something a test can count on. What is checked is what the app asks of it.
    func testADeletedProfileIsErasedAndAnotherIsNot() async throws {
        final class Log: @unchecked Sendable { var erased: [UUID] = [] }
        let log = Log()
        let env = makeEnvironment()
        let work = env.store.addProfile(named: "Work")
        let personal = env.store.profiles[0].id
        env.engine.profileStores.storeIdentifiers = { [work, personal] in [work.id, personal] }
        env.engine.profileStores.removeStore = { id in log.erased.append(id) }
        XCTAssertTrue(env.store.deleteProfile(work.id, origin: .sync))
        XCTAssertTrue(env.settings.profilesToErase.contains(work.id), "it is on the list until its data is gone")
        let gone = await waitUntil { env.settings.profilesToErase.isEmpty }
        XCTAssertTrue(gone, "and leaves it once erased")
        XCTAssertEqual(log.erased, [work.id], "only the deleted Profile's store was asked to go")
    }

    /// WebKit refuses to erase a store the network process still holds ("Data store is in use"): the Profile stays on the list, and each launch or change tries again.
    func testAProfileWhoseDataWebKitWillNotLetGoOfIsTriedAgainAndKeptOnTheListMeanwhile() async throws {
        final class Counter: @unchecked Sendable { var refusals = 6; var erased: [UUID] = [] }          // (one run is five tries: the sixth is the next launch's)
        let counter = Counter()
        let lost = UUID()
        let env = makeEnvironment()
        env.engine.eraseRetryDelay = .milliseconds(5)
        env.engine.profileStores.storeIdentifiers = { [lost] in [lost] }
        env.engine.profileStores.removeStore = { id in
            if counter.refusals > 0 { counter.refusals -= 1; throw NSError(domain: "WKWebSiteDataStore", code: 1, userInfo: [NSLocalizedDescriptionKey: "Data store is in use (by network process)"]) }
            counter.erased.append(id)
        }
        env.settings.profilesToErase = [lost]
        env.eraseDataOfProfilesThatWent()
        let firstRun = await waitUntil(10) { counter.refusals == 1 }
        XCTAssertTrue(firstRun, "five tries, all refused")
        try await Task.sleep(for: .milliseconds(200))
        XCTAssertEqual(env.settings.profilesToErase, [lost], "it stays on the list: WebKit would not let go of it")
        XCTAssertTrue(counter.erased.isEmpty)
        env.eraseDataOfProfilesThatWent()          // the next launch
        let erased = await waitUntil(10) { env.settings.profilesToErase.isEmpty }
        XCTAssertTrue(erased, "tried again, and gone from the list once erased")
        XCTAssertEqual(counter.erased, [lost])
    }

    func testNothingIsErasedForAProfileThatWasNotSeenToGo() async throws {
        let env = makeEnvironment()
        let stray = UUID()          // a store the model does not know of: a model that was set aside, or could not be read, looks just like this
        let own = env.store.profiles[0].id
        await storeWithData(env, stray)
        await storeWithData(env, own)
        env.eraseDataOfProfilesThatWent()
        try await Task.sleep(for: .seconds(1))
        let held = await ProfileStores.existingIdentifiers()
        XCTAssertTrue(held.contains(stray), "not on the list: not erased")
        XCTAssertTrue(held.contains(own))
        await env.engine.profileStores.destroy(profileID: stray)
        await env.engine.profileStores.destroy(profileID: own)
    }

    func testAProfileThatCameBackLeavesTheListAtOnce() throws {
        let env = makeEnvironment()
        let work = env.store.addProfile(named: "Work")
        env.settings.profilesToErase = [work.id]          // (it went, and an erase was refused)
        env.store.renameProfile(work.id, to: "Work again", origin: .sync)          // (the desktop restored it: a Profile change, no deletion)
        XCTAssertTrue(env.settings.profilesToErase.isEmpty, "not left for a later pass")
    }

    /// A Profile that goes while an erase run is still going is not left for the next launch.
    func testAProfileDeletedWhileAnEraseRunsIsErasedToo() async throws {
        final class Log: @unchecked Sendable { var erased: [UUID] = [] }
        let log = Log()
        let env = makeEnvironment()
        let first = env.store.addProfile(named: "A"), second = env.store.addProfile(named: "B")
        env.engine.profileStores.storeIdentifiers = { [first, second] in [first.id, second.id] }
        env.engine.profileStores.removeStore = { id in
            try await Task.sleep(for: .milliseconds(300))          // (the run is busy with the first when the second goes)
            log.erased.append(id)
        }
        XCTAssertTrue(env.store.deleteProfile(first.id, origin: .sync))
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertTrue(env.store.deleteProfile(second.id, origin: .sync))
        let both = await waitUntil(10) { env.settings.profilesToErase.isEmpty }
        XCTAssertTrue(both, "both are gone from the list")
        XCTAssertEqual(Set(log.erased), [first.id, second.id], "and both were erased: \(log.erased)")
    }

    func testAProfileThatCameBackKeepsItsDataAndLeavesTheList() async throws {
        let env = makeEnvironment()
        let work = env.store.addProfile(named: "Work")
        await storeWithData(env, work.id)
        env.settings.profilesToErase = [work.id]          // (it went, and the desktop restored it with the same id)
        env.eraseDataOfProfilesThatWent()
        try await Task.sleep(for: .seconds(1))
        let held = await ProfileStores.existingIdentifiers()
        XCTAssertTrue(held.contains(work.id), "its data is still there")
        XCTAssertTrue(env.settings.profilesToErase.isEmpty, "and it is not on the list any more")
        await env.engine.profileStores.destroy(profileID: work.id)
    }

    @available(iOS 18.4, *)
    func testADeletedProfileLetsGoOfItsExtensionController() async throws {
        let env = makeEnvironment()
        let manager = try XCTUnwrap(env.extensions)
        let work = env.store.addProfile(named: "Work")
        _ = manager.controller(for: work.id)          // (every Profile that has a page has one, with or without an extension)
        XCTAssertTrue(manager.hasController(for: work.id))
        env.store.deleteProfile(work.id, origin: .sync)
        XCTAssertFalse(manager.hasController(for: work.id), "it holds the Profile's website data store, which WebKit will not erase while it does")
    }

    // MARK: A Profile the desktop deletes is erased at once, whatever the Hub keeps of it

    private final class Erased: @unchecked Sendable { var ids: [UUID] = [] }

    /// Deleting a Profile is permanent on the desktop (Settings › Profiles › Remove says "This cannot be undone", and Arc has no way back either): the Hub's Trash only holds
    /// the record of it. So the phone does not wait for the Hub to let go of it: when a pass drops the Profile, its website data goes (owner, 2026-11-28). Through the real
    /// bridge and a real core standing for the Hub; WebKit itself is stood in for (see above).
    func testAProfileTheDesktopMovesToItsTrashIsErasedAtOnce() async throws {
        typealias Host = SyncBridgeSafetyTests.Host
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let made = try await core.createVault()
        XCTAssertTrue(made.isOK, made.text)
        let host = Host(core: core, vault: made["vault"]!.string!)
        func desktop(_ ops: [JSON]) async throws {
            let result = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
            XCTAssertTrue(result.isOK, result.text)
        }
        let log = Erased()
        let env = makeEnvironment()
        let bridge = SyncBridge(store: env.store, engine: host)
        try await desktop([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
            ["op": "node.create", "id": "prof-2", "type": "profile", "parent": "root", "pos": "j", "meta": ["name": "Work"]],
            ["op": "node.create", "id": "space-2", "type": "space", "parent": "prof-2", "pos": "i", "meta": ["name": "Desk", "icon": "star.fill", "theme": "aurora"]],
        ])
        await bridge.run()
        XCTAssertEqual(env.store.profiles.map(\.name), ["Personal", "Work"])
        let work = try XCTUnwrap(env.store.profiles.first { $0.name == "Work" })
        env.engine.eraseRetryDelay = .milliseconds(5)
        env.engine.profileStores.storeIdentifiers = { [work] in [work.id] }
        env.engine.profileStores.removeStore = { id in log.ids.append(id) }

        try await desktop([["op": "node.trash", "id": "prof-2"]])          // (what the desktop's publisher does for a Profile that was removed)
        await bridge.run()
        XCTAssertEqual(env.store.profiles.map(\.name), ["Personal"], "the phone dropped it")
        let done = await waitUntil { env.settings.profilesToErase.isEmpty && !log.ids.isEmpty }
        XCTAssertTrue(done, "and erased its data without waiting for the Hub to let go of it")
        XCTAssertEqual(log.ids, [work.id])
    }
}
