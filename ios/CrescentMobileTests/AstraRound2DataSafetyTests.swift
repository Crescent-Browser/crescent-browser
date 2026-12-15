import CrescentCore
import XCTest
@testable import Crescent

/// What the second Astra review found in how the app keeps and reads what it has (each as the failure it described).
@MainActor
final class AstraRound2DataSafetyTests: XCTestCase {
    // MARK: A snooze time no calendar holds

    func testASnoozeTimeFarPastAnyoneSettingDoesNotCrashTheLabelsOrTheWireFormat() throws {
        let now = Date()
        for seconds in [1e12, 1e18, 1e300, Double.greatestFiniteMagnitude] {
            XCTAssertEqual(Snooze.chipText(Date(timeIntervalSince1970: seconds), now: now), "36500d", "\(seconds) s")
        }
        XCTAssertFalse(Snooze.isKeepable(Date(timeIntervalSince1970: 1e300)))
        XCTAssertFalse(Snooze.isKeepable(Date(timeIntervalSince1970: .infinity)))
        XCTAssertTrue(Snooze.isKeepable(now.addingTimeInterval(7 * 86_400)))
        XCTAssertTrue(Snooze.isKeepable(Date(timeIntervalSince1970: -1_000)), "a time in the past (due) is kept")
        // a model read from disk with such a time has none (and a time that is fine stays)
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let far = try XCTUnwrap(store.addPin(url: URL(string: "https://far.example/")!, title: "Far", in: space.id))
        let near = try XCTUnwrap(store.addPin(url: URL(string: "https://near.example/")!, title: "Near", in: space.id))
        var snapshot = store.snapshot
        let soon = now.addingTimeInterval(3_600)
        for index in snapshot.nodes.indices {
            if snapshot.nodes[index].id == far.id { snapshot.nodes[index].snoozeUntil = Date(timeIntervalSince1970: 1e300) }
            if snapshot.nodes[index].id == near.id { snapshot.nodes[index].snoozeUntil = soon }
        }
        let repaired = try XCTUnwrap(snapshot.repaired())
        XCTAssertNil(repaired.nodes.first { $0.id == far.id }?.snoozeUntil, "no snooze")
        XCTAssertEqual(repaired.nodes.first { $0.id == near.id }?.snoozeUntil, soon, "a real one stays")
    }

    // MARK: A parent link a repaired model keeps

    func testAParentThatIsAnotherProfilesFolderOrAPageIsCutButAFolderAndASplitOfItsOwnStay() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let home = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let office = try XCTUnwrap(store.spaces(in: work.id).first)
        let homeFolder = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let inFolder = try XCTUnwrap(store.addPin(url: URL(string: "https://in.example/")!, title: "In", in: home.id, parentID: homeFolder.id))
        let workPin = try XCTUnwrap(store.addPin(url: URL(string: "https://work.example/")!, title: "Work", in: office.id))
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/")!, in: home.id))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/")!, in: home.id))
        let split = try XCTUnwrap(store.makeSplit([a.id, b.id]))
        var snapshot = store.snapshot
        for index in snapshot.nodes.indices where snapshot.nodes[index].id == workPin.id { snapshot.nodes[index].parentID = homeFolder.id }    // a Work pin under Personal's folder
        let page = try XCTUnwrap(store.addTab(url: URL(string: "https://p.example/")!, in: home.id))
        snapshot = store.snapshot
        for index in snapshot.nodes.indices {
            if snapshot.nodes[index].id == workPin.id { snapshot.nodes[index].parentID = homeFolder.id }
            if snapshot.nodes[index].id == page.id { snapshot.nodes[index].parentID = inFolder.id }          // under a page
        }
        let repaired = try XCTUnwrap(snapshot.repaired())
        func parent(_ id: UUID) -> UUID? { repaired.nodes.first { $0.id == id }?.parentID }
        XCTAssertNil(parent(workPin.id), "another Profile's folder is not its parent")
        XCTAssertNil(parent(page.id), "a page is no one's parent")
        XCTAssertEqual(parent(inFolder.id), homeFolder.id, "a folder of its own Profile, Space and section stays")
        XCTAssertEqual(parent(a.id), split.id, "and a split's panes")
        XCTAssertEqual(parent(b.id), split.id)
    }

    // MARK: The Snapshot writer's size check

    func testASnapshotPictureWhoseSidesMultiplyPastWhatAnIntHoldsIsRefusedNotTrapped() {
        let huge = SnapshotImage(id: "x", kind: .photo, width: Int(Int32.max), height: Int(Int32.max), rgba: Data())
        XCTAssertThrowsError(try SnapshotCore.write(extract: Data("{}".utf8), images: [huge])) { error in
            XCTAssertEqual(error as? SnapshotWriteError, .badInput)
        }
    }

    // MARK: What the Share sheet queues

    func testASharedTitleIsBoundedInBytesNotOnlyInCharacters() {
        let family = String(repeating: "👨‍👩‍👧‍👦", count: 500)               // 500 characters of 25 bytes each: 12 500 bytes
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://x.example/")!, title: family, spaceID: nil, profileID: nil, origin: "share").bounded()
        XCTAssertLessThanOrEqual(command.title?.utf8.count ?? 0, OutboxCommand.maxTitleBytes)
        XCTAssertGreaterThan(command.title?.count ?? 0, 10, "and it is still a title")
        let short = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://x.example/")!, title: "A page", spaceID: nil, profileID: nil, origin: "share").bounded()
        XCTAssertEqual(short.title, "A page", "a title that fits is untouched")
    }

    func testAnOutboxFileTooLargeToBeACommandIsNotReadIntoMemory() throws {
        let dir = makeTempDirectory()
        let outbox = Outbox(directory: dir)
        try outbox.append(OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://ok.example/")!, title: "ok", spaceID: nil, profileID: nil, origin: "share"))
        // a file that is a whole, valid command, padded past the limit: read, it would count
        let big = dir.appendingPathComponent("99999999999999999999.json")
        let valid = try JSONEncoder.crescent.encode(OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://big.example/")!, title: "big", spaceID: nil, profileID: nil, origin: "share"))
        try (valid + Data(repeating: 0x20, count: OutboxCommand.maxFileBytes)).write(to: big)
        XCTAssertEqual(outbox.pending().count, 1, "the command; the file that is not one is skipped")
        XCTAssertTrue(FileManager.default.fileExists(atPath: big.path), "and left where it is")
    }

    // MARK: Settings from the build that kept a different list

    func testProfilesTheShortLivedBuildWasWaitingToEraseJoinTheListAndTheOldKeyGoes() {
        let suite = "crescent-astra2-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        let waiting = UUID(), listed = UUID()
        defaults.set([waiting.uuidString], forKey: "profilesWaitingOnHub")
        defaults.set([listed.uuidString], forKey: "profilesToErase")
        let settings = AppSettings(defaults: defaults)
        XCTAssertEqual(settings.profilesToErase, [waiting, listed])
        XCTAssertNil(defaults.object(forKey: "profilesWaitingOnHub"))
        XCTAssertEqual(Set((defaults.stringArray(forKey: "profilesToErase") ?? []).compactMap(UUID.init(uuidString:))), [waiting, listed], "kept")
        defaults.removePersistentDomain(forName: suite)
    }

    // MARK: A tab's saved history

    func testAHistoryThatCouldNotBeWrittenDoesNotMoveTheAddressOntoTheOldState() throws {
        let dir = makeTempDirectory()
        let states = InteractionStateStore(directory: dir)
        let node = UUID(), profile = UUID()
        let first = URL(string: "https://a.example/")!, second = URL(string: "https://b.example/")!
        states.save(Data("history of a".utf8), for: node, profile: profile, url: first)
        XCTAssertEqual(states.load(node, profile: profile, matching: first), Data("history of a".utf8))
        // the state file cannot be replaced (immutable) while the address file can: the old state stays readable
        let stateFile = try XCTUnwrap(try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil).first { $0.pathExtension == "state" })
        try FileManager.default.setAttributes([.immutable: true], ofItemAtPath: stateFile.path)
        defer { try? FileManager.default.setAttributes([.immutable: false], ofItemAtPath: stateFile.path) }
        states.save(Data("history of b".utf8), for: node, profile: profile, url: second)
        XCTAssertNil(states.load(node, profile: profile, matching: second), "the new address was not written over the old history")
        XCTAssertEqual(states.load(node, profile: profile, matching: first), Data("history of a".utf8), "the old pair is as it was")
    }

    // MARK: A Profile that comes back while its data is being erased

    func testAProfileThatCameBackWhileWebKitWasListingStoresIsNotErased() async {
        let stores = ProfileStores()
        let id = UUID()
        var removed: [UUID] = []
        stores.storeIdentifiers = { [id] }
        stores.removeStore = { removed.append($0) }
        let erased = await stores.destroy(profileID: id, stillGone: { false })
        XCTAssertFalse(erased)
        XCTAssertTrue(removed.isEmpty, "its cookies stayed")
        let gone = await stores.destroy(profileID: id, stillGone: { true })
        XCTAssertTrue(gone)
        XCTAssertEqual(removed, [id])
    }

    // MARK: A pane of a split does not sleep

    func testAPaneOfASplitCannotBeSnoozedButOnceUnsplitItCanAndWakingIsAlwaysAllowed() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let a = try XCTUnwrap(store.addPin(url: URL(string: "https://a.example/")!, title: "A", in: space.id, id: UUID(), origin: .user))
        let b = try XCTUnwrap(store.addPin(url: URL(string: "https://b.example/")!, title: "B", in: space.id, id: UUID(), origin: .user))
        let alone = try XCTUnwrap(store.addPin(url: URL(string: "https://c.example/")!, title: "C", in: space.id, id: UUID(), origin: .user))
        let later = Date().addingTimeInterval(3_600)
        store.setSnooze(alone.id, until: later)
        XCTAssertNotNil(store.node(alone.id)?.snoozeUntil, "(control) a pin that is not in a split sleeps")
        let split = try XCTUnwrap(store.makeSplit([a.id, b.id]))
        store.setSnooze(b.id, until: later)
        XCTAssertNil(store.node(b.id)?.snoozeUntil, "a pane stays awake: it would sit on the screen beside its partner")
        store.dissolveSplit(split.id)
        store.setSnooze(b.id, until: later)
        XCTAssertNotNil(store.node(b.id)?.snoozeUntil, "unsplit, it can sleep")
    }
}
