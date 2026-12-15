// Copyright 2026 Crescent Authors. MIT License.
import XCTest
@testable import Crescent

@MainActor
final class LocalSearchHistoryTests: XCTestCase {
    func testSearchHistoryRanksAndIsolatesEarlierTerms() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let alternate = root.appendingPathComponent("alternate.json")
        let profile = UUID()
        func context(_ id: UUID = profile, engine: String = "google", privateMode: Bool = false,
                     dataSet: URL) -> EntryContext {
            .init(profileID: id, dataSetID: dataSet, isPrivate: privateMode, engine: .engine(engine), mode: .newPrivate)
        }
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let history = LocalSearchHistory(dataSetID: dataSet)
        let regular = context(dataSet: dataSet)
        for phrase in ["country maps road", "maps rail", "maps town", "Maps   RAIL"] {
            await history.recordSubmitted(phrase, context: regular, at: now)
        }
        let privateContext = context(privateMode: true, dataSet: dataSet)
        await history.recordSubmitted("maps private", context: privateContext, at: now)
        await history.recordSubmitted("maps example.com/private", context: regular, at: now)
        let reloaded = LocalSearchHistory(dataSetID: dataSet)
        let words = await reloaded.matches("maps", context: regular, limit: 4)
        XCTAssertEqual(words, ["Maps   RAIL", "maps town", "country maps road"])
        let wrongEngine = await reloaded.matches("maps", context: context(engine: "bing", dataSet: dataSet), limit: 4)
        let wrongProfile = await reloaded.matches("maps", context: context(UUID(), dataSet: dataSet), limit: 4)
        let privateWords = await reloaded.matches("maps", context: privateContext, limit: 4)
        let other = LocalSearchHistory(dataSetID: alternate)
        let wrongDataSet = await other.matches("maps", context: context(dataSet: alternate), limit: 4)
        XCTAssertEqual(wrongEngine, [])
        XCTAssertEqual(wrongProfile, [])
        XCTAssertEqual(privateWords, [])
        XCTAssertEqual(wrongDataSet, [])
    }

    func testClearRejectsALateWriteAndKeepsOtherIntervals() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let context = EntryContext(profileID: UUID(), dataSetID: dataSet, isPrivate: false, engine: .engine("google"), mode: .newPrivate)
        let history = LocalSearchHistory(dataSetID: dataSet)
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        await history.recordSubmitted("maps old", context: context, at: now.addingTimeInterval(-120))
        await history.recordSubmitted("maps new", context: context, at: now)
        await history.clear(profile: context.profileID, interval: .init(start: now.addingTimeInterval(-50), duration: 65), generation: 1)
        await history.recordSubmitted("maps late", context: context, at: now, generation: 0)
        let matches = await history.matches("maps", context: context, limit: 4)
        XCTAssertEqual(matches, ["maps old"])
        await history.clear(profile: context.profileID, generation: 2)
        let empty = await history.matches("maps", context: context, limit: 4)
        XCTAssertEqual(empty, [])
    }
}
