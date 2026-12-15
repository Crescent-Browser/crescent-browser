import XCTest
@testable import Crescent

final class OutboxTests: XCTestCase {
    func testAppendKeepsOrderAndRoundTrips() throws {
        let outbox = Outbox(directory: makeTempDirectory())
        let base = Date(timeIntervalSince1970: 1_700_000_000)
        let commands = (0..<3).map {
            OutboxCommand(id: UUID(), kind: .pinURL, createdAt: base.addingTimeInterval(Double($0)),
                          url: URL(string: "https://\($0).example")!, title: "T\($0)", spaceID: nil, profileID: nil, origin: "share")
        }
        for command in commands.reversed() { try outbox.append(command) }
        XCTAssertEqual(outbox.pending().map(\.command), commands, "Oldest first, regardless of write order")
    }

    func testRemoveAndUnreadableFilesSurvive() throws {
        let dir = makeTempDirectory()
        let outbox = Outbox(directory: dir)
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://a.example")!,
                                    title: nil, spaceID: nil, profileID: nil, origin: "share")
        let file = try outbox.append(command)
        try Data("not json".utf8).write(to: dir.appendingPathComponent("00000000000000000001-garbage.json"))
        XCTAssertEqual(outbox.pending().count, 1, "A damaged file is skipped")
        try outbox.remove(file)
        XCTAssertTrue(outbox.pending().isEmpty)
        XCTAssertTrue(FileManager.default.fileExists(atPath: dir.appendingPathComponent("00000000000000000001-garbage.json").path),
                      "A damaged file is never deleted")
    }

    func testCommandIDIsStableForRetries() throws {
        let outbox = Outbox(directory: makeTempDirectory())
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(timeIntervalSince1970: 1_000), url: URL(string: "https://a.example")!,
                                    title: nil, spaceID: nil, profileID: nil, origin: "share")
        try outbox.append(command)
        try outbox.append(command)   // same id and time: same file, not two commands
        XCTAssertEqual(outbox.pending().count, 1)
    }
}

@MainActor
final class PersistenceTests: XCTestCase {
    func testSaveThenLoad() throws {
        let file = SnapshotFile(url: makeTempDirectory().appendingPathComponent("model.json"))
        let store = TabStore()
        _ = store.addTab(url: URL(string: "https://a.example")!, in: store.spaces[0].id)
        try file.save(store.snapshot)
        let loaded = try XCTUnwrap(file.load())
        XCTAssertEqual(loaded.nodes.map(\.id), store.nodes.map(\.id))
        XCTAssertEqual(loaded.spaces, store.spaces)
        XCTAssertEqual(try JSONEncoder.crescent.encode(loaded), try JSONEncoder.crescent.encode(store.snapshot),
                       "Saving what was loaded reproduces the file")
    }

    func testCorruptFileIsMovedAsideNotDeleted() throws {
        let dir = makeTempDirectory()
        let url = dir.appendingPathComponent("model.json")
        try Data("{ broken".utf8).write(to: url)
        XCTAssertNil(SnapshotFile(url: url).load())
        let names = try FileManager.default.contentsOfDirectory(atPath: dir.path)
        XCTAssertTrue(names.contains { $0.hasPrefix("model.unreadable-") }, "Unreadable state is kept for recovery: \(names)")
    }

    func testNewerVersionIsNotOverwritten() throws {
        let url = makeTempDirectory().appendingPathComponent("model.json")
        var snapshot = TabStore.freshSnapshot()
        snapshot.version = ModelSnapshot.currentVersion + 1
        try SnapshotFile(url: url).save(snapshot)
        XCTAssertNil(SnapshotFile(url: url).load(), "A newer file format is not read as if it were ours")
    }

    func testShareExtensionPinsArriveWhenAppForegrounds() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://shared.example/p")!,
                                    title: "Shared", spaceID: space.id, profileID: space.profileID, origin: "share")
        try env.outbox.append(command)
        env.importOutbox()
        let pin = env.store.pinned(in: space.id).first
        XCTAssertEqual(pin?.savedURL, command.url)
        XCTAssertTrue(env.outbox.pending().isEmpty, "A command is removed only after the model took it")
        env.importOutbox()
        XCTAssertEqual(env.store.pinned(in: space.id).count, 1, "Importing twice does not pin twice")
    }

    func testShareForDeletedSpaceFallsBackToCurrentSpace() throws {
        let env = makeEnvironment()
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://x.example")!,
                                    title: nil, spaceID: UUID(), profileID: nil, origin: "share")
        try env.outbox.append(command)
        env.importOutbox()
        XCTAssertEqual(env.store.nodes.filter { $0.section == .pinned }.count, 1)
    }

    /// The person chose a Space of the Work Profile; the desktop moved that Space to Personal before the command was imported. The pin stays in Work: a shared page must
    /// not cross into another Profile (and from there to the desktop) without the person choosing it.
    func testASharedPinStaysInTheProfileTheSharerChoseWhenItsSpaceMovedToAnotherProfile() throws {
        let env = makeEnvironment()
        let work = env.store.addProfile(named: "Work")
        let workSpace = env.store.spaces(in: work.id)[0]
        let personal = env.store.profiles[0].id
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://shared.example/m")!,
                                    title: "Shared", spaceID: workSpace.id, profileID: work.id, origin: "share")
        // the command names a Space that is another Profile's than the one it carries (the case after the desktop moved the Space)
        let other = try XCTUnwrap(env.store.spaces(in: personal).first)
        let crossing = OutboxCommand(id: command.id, kind: .pinURL, createdAt: command.createdAt, url: command.url, title: command.title,
                                     spaceID: other.id, profileID: work.id, origin: "share")
        XCTAssertEqual(env.destination(for: crossing)?.id, workSpace.id, "the Space named is Personal's: the pin goes to Work's")
        XCTAssertEqual(env.destination(for: command)?.id, workSpace.id, "a Space still in its Profile is used as chosen")
    }

    func testASharePinIsRememberedAsAShareCommandInTheSameFileAsThePin() throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://shared.example/q")!,
                                    title: "Shared", spaceID: space.id, profileID: space.profileID, origin: "share")
        try env.outbox.append(command)
        env.importOutbox()
        XCTAssertTrue(env.store.snapshot.sync?.shareIDs.contains(command.id.uuidString) == true, "what the file holds says this pin is a command with this id (SPEC 6.6a)")
    }

    func testPinsAnEarlierBuildQueuedForTheDesktopAreTakenByTheirOwnIds() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let space = env.store.spaces[0]
        let legacy = Outbox(directory: directory.appendingPathComponent("sync-queue"))
        // one whose pin was made before the app stopped, and one whose pin never was
        let made = try XCTUnwrap(env.store.addPin(url: URL(string: "https://made.example/")!, title: "Made", in: space.id))
        let queuedMade = OutboxCommand(id: made.id, kind: .pinURL, createdAt: Date(), url: URL(string: "https://made.example/")!, title: "Made", spaceID: space.id, profileID: space.profileID, origin: "share")
        let queuedLost = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: URL(string: "https://lost.example/")!, title: "Lost", spaceID: space.id, profileID: space.profileID, origin: "share")
        try legacy.append(queuedMade)
        try legacy.append(queuedLost)
        env.importOutbox()
        XCTAssertEqual(env.store.node(queuedLost.id)?.savedURL, queuedLost.url, "pinned with the command's id")
        XCTAssertEqual(env.store.snapshot.sync?.shareIDs, [made.id.uuidString, queuedLost.id.uuidString], "both go to the desktop as the Share commands they were")
        XCTAssertTrue(legacy.pending().isEmpty, "and the old queue is empty once the model has them")
    }
}
