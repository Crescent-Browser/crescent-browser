// Copyright 2026 Crescent Authors. MIT License.
import UIKit
import WebKit
import XCTest
@testable import Crescent

@MainActor
final class VisitedIconTests: XCTestCase {
    func testRealWebKitVisitFindsAnInlineIconWithoutExtraRequests() async throws {
        let server = try LocalServer()
        let png = UIGraphicsImageRenderer(size: CGSize(width: 16, height: 16)).pngData { context in
            UIColor.systemOrange.setFill()
            context.fill(CGRect(x: 0, y: 0, width: 16, height: 16))
        }
        let html = Data("""
            <!doctype html><title>Icon visit</title>
            <link rel="icon" href="data:image/png;base64,\(png.base64EncodedString())">
            <p>Icon visit</p>
            """.utf8)
        server.route = { path in path == "/visited" ? ("text/html", html) : nil }
        try await server.start()
        defer { server.stop() }
        let configuration = WKWebViewConfiguration()
        configuration.websiteDataStore = .nonPersistent()
        let session = TabSession(nodeID: UUID(), profileID: UUID(), configuration: configuration)
        let visit = expectation(description: "A successful main-frame WebKit navigation")
        let page = server.url("/visited")
        session.onIconVisit = { _, url, _, _ in
            XCTAssertEqual(url, page)
            visit.fulfill()
        }
        session.load(page)
        await fulfillment(of: [visit], timeout: 12)
        let initialHits = server.hits
        let captured = await VisitedIconCapture.load(from: session.webView, page: page)
        XCTAssertEqual(captured, png)
        XCTAssertEqual(server.hits, initialHits)
        let wrongPage = await VisitedIconCapture.load(from: session.webView, page: server.url("/other"))
        XCTAssertNil(wrongPage)
        XCTAssertEqual(server.hits, initialHits)
    }

    func testExactAddressProfileAndExpiryLeaveOtherRowsOnTheGlobe() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let store = VisitedIconStore(dataSetID: dataSet)
        let profile = UUID()
        func context(_ id: UUID = profile, privateMode: Bool = false) -> EntryContext {
            .init(profileID: id, dataSetID: dataSet, isPrivate: privateMode, engine: .engine("google"), mode: .newPrivate)
        }
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let page = try XCTUnwrap(URL(string: "https://example.com/article?edition=1#section"))
        let samePage = try XCTUnwrap(URL(string: "https://example.com:443/article?edition=1#other"))
        let differentPage = try XCTUnwrap(URL(string: "https://example.com/"))
        let data = UIGraphicsImageRenderer(size: CGSize(width: 90, height: 70)).pngData { context in
            UIColor.systemOrange.setFill()
            context.fill(CGRect(x: 0, y: 0, width: 90, height: 70))
        }
        let empty = await store.cachedIcon(for: samePage, context: context(), now: now)
        XCTAssertNil(empty)
        await store.record(page: page, icon: data, context: context(privateMode: true), at: now, generation: 0)
        let afterPrivateVisit = await store.cachedIcon(for: samePage, context: context(), now: now)
        XCTAssertNil(afterPrivateVisit)
        await store.record(page: page, icon: Data("<svg/>".utf8), context: context(), at: now, generation: 0)
        let afterInvalidImage = await store.cachedIcon(for: samePage, context: context(), now: now)
        XCTAssertNil(afterInvalidImage)
        await store.record(page: page, icon: data, context: context(), at: now, generation: 0)
        let bytes = await store.cachedIcon(for: samePage, context: context(), now: now)
        let image = try XCTUnwrap(bytes.flatMap { UIImage(data: $0) })
        XCTAssertLessThanOrEqual(image.size.width, 32)
        XCTAssertLessThanOrEqual(image.size.height, 32)
        let wrongPath = await store.cachedIcon(for: differentPage, context: context(), now: now)
        let wrongProfile = await store.cachedIcon(for: samePage, context: context(UUID()), now: now)
        let privateRead = await store.cachedIcon(for: samePage, context: context(privateMode: true), now: now)
        let expired = await store.cachedIcon(for: samePage, context: context(), now: now.addingTimeInterval(30 * 86400))
        XCTAssertNil(wrongPath)
        XCTAssertNil(wrongProfile)
        XCTAssertNil(privateRead)
        XCTAssertNil(expired)
        await store.clear(profile: profile, generation: 1)
        await store.record(page: page, icon: data, context: context(), at: now, generation: 0)
        let afterClear = await store.cachedIcon(for: samePage, context: context(), now: now)
        XCTAssertNil(afterClear)
    }

    func testNavigationKeepsTheStorageVersionSampledBeforeItsReply() async throws {
        let server = try LocalServer()
        let canReply = DispatchSemaphore(value: 0)
        server.route = { path in
            guard path == "/delayed-icon", canReply.wait(timeout: .now() + 8) == .success else { return nil }
            return ("text/html", Data("<title>Delayed visit</title>".utf8))
        }
        try await server.start()
        defer { canReply.signal(); server.stop() }
        let configuration = WKWebViewConfiguration()
        configuration.websiteDataStore = .nonPersistent()
        let session = TabSession(nodeID: UUID(), profileID: UUID(), configuration: configuration)
        let started = expectation(description: "The navigation captures its storage version before the server replies")
        let finished = expectation(description: "The navigation finishes with its original storage version")
        var storeVersion = 4
        var finishedVersion: Int?
        session.iconStorageVersion = {
            started.fulfill()
            return storeVersion
        }
        session.onIconVisit = { _, _, _, version in
            finishedVersion = version
            finished.fulfill()
        }
        session.load(server.url("/delayed-icon"))
        await fulfillment(of: [started], timeout: 4)
        storeVersion = 5
        canReply.signal()
        await fulfillment(of: [finished], timeout: 4)
        XCTAssertEqual(finishedVersion, 4)
    }

    func testFailedRemovalHidesBothIndexesUntilRetryIncludingAfterReopen() async throws {
        let root = makeTempDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let context = makeIndexContext(dataSet)
        let search = LocalSearchHistory(dataSetID: dataSet, removeFile: failRemoval)
        let icons = VisitedIconStore(dataSetID: dataSet, removeFile: failRemoval)
        let page = URL(string: "https://example.com/visited")!
        let now = Date()
        await search.recordSubmitted("maps routes", context: context, at: now)
        await icons.record(page: page, icon: makeIcon(), context: context, at: now, generation: 0)
        let searchCleared = await search.clear(profile: context.profileID, generation: 1)
        let iconCleared = await icons.clear(profile: context.profileID, generation: 1)
        XCTAssertFalse(searchCleared)
        XCTAssertFalse(iconCleared)
        let reopenedSearch = LocalSearchHistory(dataSetID: dataSet)
        let reopenedIcons = VisitedIconStore(dataSetID: dataSet)
        let searches = await reopenedSearch.matches("maps", context: context, limit: 4)
        let icon = await reopenedIcons.cachedIcon(for: page, context: context, now: now)
        XCTAssertEqual(searches, [])
        XCTAssertNil(icon)
        XCTAssertTrue(FileManager.default.fileExists(atPath: indexFile(dataSet, "earlier-searches", context).path))
        XCTAssertTrue(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", context).path))
        await reopenedSearch.retryPendingDeletions()
        await reopenedIcons.pruneExpired(now: now)
        XCTAssertFalse(FileManager.default.fileExists(atPath: indexFile(dataSet, "earlier-searches", context).path))
        XCTAssertFalse(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", context).path))
    }

    func testProfileErasureKeepsItsRetryMarkerWhenAnIndexCannotBeRemoved() async throws {
        let root = makeTempDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        let env = makeEnvironment(directory: root, removeAddressIndex: failRemoval)
        let removed = UUID()
        env.settings.profilesToErase = [removed]
        let erase = try XCTUnwrap(env.eraseDataOfProfilesThatWent())
        await erase.value
        XCTAssertTrue(env.settings.profilesToErase.contains(removed))

        // Remove the synthetic deletion markers before leaving this fixture.
        let reopenedSearch = LocalSearchHistory(dataSetID: env.addressDataSet)
        let reopenedIcons = VisitedIconStore(dataSetID: env.addressDataSet)
        await reopenedSearch.retryPendingDeletions()
        await reopenedIcons.pruneExpired(now: Date())
    }

    func testExpiredIconFilesAreRemovedOnLookupAndOnForegroundPrune() async throws {
        let root = makeTempDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let store = VisitedIconStore(dataSetID: dataSet)
        let read = makeIndexContext(dataSet)
        let untouched = makeIndexContext(dataSet)
        let page = URL(string: "https://example.com/visited")!
        let old = Date(timeIntervalSince1970: 1_800_000_000)
        let future = old.addingTimeInterval(30 * 86_400)
        for context in [read, untouched] {
            await store.record(page: page, icon: makeIcon(), context: context, at: old, generation: 0)
            XCTAssertTrue(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", context).path))
        }
        let expired = await store.cachedIcon(for: page, context: read, now: future)
        XCTAssertNil(expired)
        XCTAssertFalse(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", read).path))
        await store.pruneExpired(now: future)
        XCTAssertFalse(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", untouched).path))
    }

    func testAQueuedSweepKeepsAnIconRecordedAfterItsClockSample() async throws {
        let root = makeTempDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let context = makeIndexContext(dataSet)
        let store = VisitedIconStore(dataSetID: dataSet)
        let page = URL(string: "https://example.com/newer")!
        let queuedAt = Date(timeIntervalSince1970: 1_800_000_000)
        let recordedAt = queuedAt.addingTimeInterval(1)
        await store.record(page: page, icon: makeIcon(), context: context, at: recordedAt, generation: 0)

        await store.pruneExpired(now: queuedAt)
        let icon = await store.cachedIcon(for: page, context: context, now: recordedAt)
        XCTAssertNotNil(icon)
        XCTAssertTrue(FileManager.default.fileExists(atPath: indexFile(dataSet, "visited-icons", context).path))
    }

    func testActivationAfterALockedLaunchRetriesIndexesWithTheLiveUnlockCheck() async throws {
        let root = makeTempDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        let dataSet = root.appendingPathComponent("model.json")
        let snapshot = TabStore.freshSnapshot()
        try SnapshotFile(url: dataSet).save(snapshot)
        try FileManager.default.setAttributes([.posixPermissions: 0], ofItemAtPath: dataSet.path)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: dataSet.path) }
        var protectedDataAvailable = false
        let env = makeEnvironment(directory: root, snapshotURL: dataSet, readProtectedData: { protectedDataAvailable })
        XCTAssertTrue(env.modelWaitsForUnlock)
        let profile = try XCTUnwrap(snapshot.profiles.first)
        let context = EntryContext(profileID: profile.id, dataSetID: dataSet, isPrivate: false,
                                   engine: .engine("google"), mode: .newPrivate)
        let page = URL(string: "https://example.com/expired")!
        await env.visitedIcons.record(page: page, icon: makeIcon(), context: context,
                                      at: Date(timeIntervalSince1970: 100), generation: 0)
        let savedIcon = indexFile(dataSet, "visited-icons", context)
        XCTAssertTrue(FileManager.default.fileExists(atPath: savedIcon.path))
        let pendingSearch = LocalSearchHistory(dataSetID: dataSet, removeFile: failRemoval)
        await pendingSearch.recordSubmitted("maps offline", context: context, at: Date())
        let removed = await pendingSearch.clear(profile: profile.id, generation: 1)
        XCTAssertFalse(removed)
        let savedSearch = indexFile(dataSet, "earlier-searches", context)
        XCTAssertTrue(FileManager.default.fileExists(atPath: savedSearch.path))
        XCTAssertNil(env.prepareAddressIndexes())

        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: dataSet.path)
        protectedDataAvailable = true
        let preparation = try XCTUnwrap(env.prepareAddressIndexes())
        await preparation.value
        XCTAssertFalse(env.modelWaitsForUnlock)
        XCTAssertNotNil(env.store.profile(profile.id))
        XCTAssertFalse(FileManager.default.fileExists(atPath: savedIcon.path))
        XCTAssertFalse(FileManager.default.fileExists(atPath: savedSearch.path))
    }

    private var failRemoval: LocalIndexDeletion.RemoveFile {
        { _ in throw CocoaError(.fileWriteNoPermission) }
    }

    private func makeIndexContext(_ location: URL) -> EntryContext {
        .init(profileID: UUID(), dataSetID: location, isPrivate: false, engine: .engine("google"), mode: .newPrivate)
    }

    private func indexFile(_ dataSet: URL, _ name: String, _ context: EntryContext) -> URL {
        dataSet.deletingLastPathComponent().appendingPathComponent(dataSet.lastPathComponent + "." + name)
            .appendingPathComponent(context.profileID.uuidString + ".json")
    }

    private func makeIcon() -> Data {
        UIGraphicsImageRenderer(size: CGSize(width: 16, height: 16)).pngData {
            UIColor.systemOrange.setFill()
            $0.fill(CGRect(x: 0, y: 0, width: 16, height: 16))
        }
    }

}
