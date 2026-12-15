import XCTest
import WebKit
@testable import Crescent

/// A package source that serves prepared CRX files by ID.
struct StubSource: ExtensionPackageSource {
    var packages: [String: Data]
    func fetch(id: String) async throws -> Data {
        guard let data = packages[id] else { throw WebStoreSource.FetchError.http(404) }
        return data
    }
}

/// A real Manifest V3 extension: a content script that marks every 127.0.0.1 page.
enum TestExtension {
    static let manifest = """
    {"manifest_version":3,"name":"Marker","version":"1.2.3","description":"Marks pages",
     "permissions":["storage","sidePanel"],
     "host_permissions":["http://127.0.0.1/*"],
     "content_scripts":[{"matches":["http://127.0.0.1/*"],"js":["marker.js"],"run_at":"document_start"}]}
    """
    static let script = "document.documentElement.dataset.crescentExt = 'ran';"

    static func crx() -> (id: String, data: Data) {
        let keys = Fixtures.rsaKeys()
        let zip = Fixtures.zip([
            .init(name: "manifest.json", data: Data(manifest.utf8), deflate: true),
            .init(name: "marker.js", data: Data(script.utf8)),
        ])
        return (keys.id, Fixtures.crx3(zip: zip, signer: keys))
    }
}

@available(iOS 18.4, *)
@MainActor
final class ExtensionTests: XCTestCase {
    private var server: LocalServer!

    override func setUp() async throws {
        server = try LocalServer()
        try await server.start()
    }
    override func tearDown() async throws { server.stop() }

    private func marker(_ session: TabSession, url: URL) async throws -> String? {
        session.load(url)
        let deadline = Date().addingTimeInterval(20)
        while Date() < deadline {
            try await Task.sleep(for: .milliseconds(100))
            if !session.webView.isLoading, session.webView.url?.absoluteString == url.absoluteString, session.webView.title != nil {
                return try await session.webView.evaluateJavaScript("document.documentElement.dataset.crescentExt ?? 'absent'") as? String
            }
        }
        XCTFail("Timed out loading \(url)")
        return nil
    }

    private func makeEnvironmentWithExtension(directory: URL = makeTempDirectory()) -> (AppEnvironment, ExtensionManager, (id: String, data: Data)) {
        let env = makeEnvironment(directory: directory)
        let manager = env.extensions!
        let package = TestExtension.crx()
        manager.source = StubSource(packages: [package.id: package.data])
        manager.permissionPolicy = .grantAll
        return (env, manager, package)
    }

    func testPrepareDescribesWhatTheExtensionAsksFor() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let prepared = try await manager.prepare(id: package.id, profileID: env.store.profiles[0].id)
        XCTAssertEqual(prepared.name, "Marker")
        XCTAssertEqual(prepared.version, "1.2.3")
        XCTAssertTrue(prepared.permissions.contains("storage"))
        XCTAssertTrue(prepared.hosts.contains { $0.contains("127.0.0.1") }, "hosts: \(prepared.hosts)")
        XCTAssertTrue(prepared.notes.contains { $0.contains("sidePanel") }, "Warns about an API iOS cannot show: \(prepared.notes)")
        XCTAssertTrue(manager.registry.records.isEmpty, "Nothing is installed until the person approves")
        manager.discard(prepared)
    }

    /// Done-when (#63): an extension installs and runs in the right Profile.
    func testExtensionRunsInItsProfileAndNotInAnother() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let store = env.store
        let personal = store.profiles[0]
        let work = store.addProfile(named: "Work")
        let workSpace = store.spaces(in: work.id)[0]

        _ = try await manager.install(id: package.id, profileID: personal.id)

        let personalTab = store.addTab(url: nil, in: store.spaces[0].id)!
        let workTab = store.addTab(url: nil, in: workSpace.id)!
        let personalSession = try XCTUnwrap(env.engine.session(for: personalTab.id))
        let workSession = try XCTUnwrap(env.engine.session(for: workTab.id))
        let url = server.url("/page/1")

        let inPersonal = try await marker(personalSession, url: url)
        XCTAssertEqual(inPersonal, "ran", "The content script runs in the Profile it was installed in")
        let inWork = try await marker(workSession, url: server.url("/page/2"))
        XCTAssertEqual(inWork, "absent", "A second Profile does not get the extension")
        XCTAssertNotNil(manager.context(id: package.id, profileID: personal.id))
        XCTAssertNil(manager.context(id: package.id, profileID: work.id))
        XCTAssertFalse(manager.controller(for: personal.id) === manager.controller(for: work.id))
        await manager.remove(id: package.id, profileID: personal.id)
        await wipe(env, profile: work.id)
    }

    func testRemovingStopsItAndDeletesTheFiles() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let profile = env.store.profiles[0]
        _ = try await manager.install(id: package.id, profileID: profile.id)
        let files = manager.root.appendingPathComponent(profile.id.uuidString).appendingPathComponent(package.id)
        XCTAssertTrue(FileManager.default.fileExists(atPath: files.path))
        await manager.remove(id: package.id, profileID: profile.id)
        XCTAssertFalse(FileManager.default.fileExists(atPath: files.path))
        XCTAssertTrue(manager.registry.records.isEmpty)
        let tab = env.store.addTab(url: nil, in: env.store.spaces[0].id)!
        let result = try await marker(try XCTUnwrap(env.engine.session(for: tab.id)), url: server.url("/page/3"))
        XCTAssertEqual(result, "absent")
    }

    func testDisablingAndEnabling() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let profile = env.store.profiles[0]
        _ = try await manager.install(id: package.id, profileID: profile.id)
        try await manager.setEnabled(false, id: package.id, profileID: profile.id)
        XCTAssertNil(manager.context(id: package.id, profileID: profile.id))
        XCTAssertEqual(manager.registry.record(id: package.id, profileID: profile.id)?.enabled, false)
        try await manager.setEnabled(true, id: package.id, profileID: profile.id)
        XCTAssertNotNil(manager.context(id: package.id, profileID: profile.id))
        await manager.remove(id: package.id, profileID: profile.id)
    }

    /// An installed extension is loaded again after a relaunch.
    func testRelaunchLoadsInstalledExtensions() async throws {
        let dir = makeTempDirectory()
        let (env, manager, package) = makeEnvironmentWithExtension(directory: dir)
        let profile = env.store.profiles[0]
        _ = try await manager.install(id: package.id, profileID: profile.id)
        env.persistNow()
        manager.unloadAll()        // the first launch is over before the second begins

        let relaunched = makeEnvironment(directory: dir)
        let again = relaunched.extensions!
        XCTAssertEqual(again.registry.records.map(\.id), [package.id], "The registry persisted")
        XCTAssertNil(again.context(id: package.id, profileID: profile.id), "Not loaded until start-up runs")
        await again.loadInstalled()
        XCTAssertNotNil(again.context(id: package.id, profileID: profile.id))
        let tab = relaunched.store.addTab(url: nil, in: relaunched.store.spaces[0].id)!
        let result = try await marker(try XCTUnwrap(relaunched.engine.session(for: tab.id)), url: server.url("/page/4"))
        XCTAssertEqual(result, "ran")
        await again.remove(id: package.id, profileID: profile.id)
    }

    func testAPackageSignedForAnotherIDIsNeverInstalled() async throws {
        let (env, manager, _) = makeEnvironmentWithExtension()
        let genuine = TestExtension.crx()
        let victim = Fixtures.rsaKeys()
        manager.source = StubSource(packages: [victim.id: genuine.data])   // a route that serves the wrong package
        do {
            _ = try await manager.install(id: victim.id, profileID: env.store.profiles[0].id)
            XCTFail("Installed a package that does not belong to the requested ID")
        } catch let error as CRXPackage.CRXError {
            guard case .idMismatch = error else { return XCTFail("\(error)") }
        }
        XCTAssertTrue(manager.registry.records.isEmpty)
    }

    func testInstallingTwiceIsRefused() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        _ = try await manager.install(id: package.id, profileID: env.store.profiles[0].id)
        do {
            _ = try await manager.install(id: package.id, profileID: env.store.profiles[0].id)
            XCTFail("second install should fail")
        } catch { XCTAssertEqual(error as? ExtensionManager.ExtensionError, .alreadyInstalled) }
        await manager.remove(id: package.id, profileID: env.store.profiles[0].id)
    }

    /// The seam the desktop's synced extension list will drive. The desktop approved *its* copy, so the
    /// phone installs the extension switched off and ungranted until the person reviews it here.
    func testSyncedExtensionsWaitForReviewOnThisPhone() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let profile = env.store.profiles[0]
        await manager.reconcile(profileID: profile.id, desired: [(package.id, true)])
        var record = try XCTUnwrap(manager.registry.record(id: package.id, profileID: profile.id))
        XCTAssertEqual(record.origin, .synced)
        XCTAssertFalse(record.approved)
        XCTAssertFalse(record.enabled, "Not on until reviewed, even though the desktop has it on")
        XCTAssertTrue(record.grantedPermissions.isEmpty && record.grantedHosts.isEmpty, "Nothing granted yet")
        XCTAssertNil(manager.context(id: package.id, profileID: profile.id), "Not loaded")
        do { try await manager.setEnabled(true, id: package.id, profileID: profile.id); XCTFail("should need review") }
        catch { XCTAssertEqual(error as? ExtensionManager.ExtensionError, .needsReview) }

        let review = try await manager.prepareReview(id: package.id, profileID: profile.id)
        XCTAssertTrue(review.isReview)
        XCTAssertTrue(review.hosts.contains { $0.contains("127.0.0.1") })
        manager.discard(review)                                           // a review's folder is the installed one: untouched
        let again = try? await manager.prepareReview(id: package.id, profileID: profile.id)
        XCTAssertNotNil(again, "Files survive a cancelled review")
        _ = try await manager.commit(review)
        record = try XCTUnwrap(manager.registry.record(id: package.id, profileID: profile.id))
        XCTAssertTrue(record.approved && record.enabled)
        XCTAssertTrue(record.grantedHosts.contains { $0.contains("127.0.0.1") })
        XCTAssertNotNil(manager.context(id: package.id, profileID: profile.id))

        await manager.reconcile(profileID: profile.id, desired: [(package.id, false)])
        XCTAssertEqual(manager.registry.record(id: package.id, profileID: profile.id)?.enabled, false, "Reviewed extensions follow the desktop's on/off")
        await manager.reconcile(profileID: profile.id, desired: [])
        XCTAssertTrue(manager.registry.records.isEmpty)
    }

    func testDeletingAProfileForgetsItsExtensions() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let work = env.store.addProfile(named: "Work")
        _ = try await manager.install(id: package.id, profileID: work.id)
        env.store.deleteProfile(work.id)       // through the model, as the app does
        XCTAssertTrue(manager.registry.records(for: work.id).isEmpty, "Deleting a Profile forgets its extensions")
        await wipe(env, profile: work.id)
    }

    /// A Profile the model merely does not have (a model from a newer app, or one set aside and a temporary one in its place) is not a deleted Profile: when the
    /// temporary model gets a Profile of its own, the real Profiles' extensions stay.
    func testAProfileTheModelMerelyLacksKeepsItsExtensionsWhenAnotherProfileIsMade() async throws {
        let (env, manager, package) = makeEnvironmentWithExtension()
        let absent = UUID()                         // a Profile of the model on disk, not of the temporary one in memory
        let work = env.store.addProfile(named: "Work")
        _ = try await manager.install(id: package.id, profileID: work.id)
        var record = try XCTUnwrap(manager.registry.record(id: package.id, profileID: work.id))
        record.profileID = absent
        try manager.registry.upsert(record)
        XCTAssertEqual(manager.registry.records(for: absent).count, 1)
        _ = env.store.addProfile(named: "Another")  // the change that used to prune every Profile the model did not have
        XCTAssertEqual(manager.registry.records(for: absent).count, 1, "its extensions stay")
        XCTAssertEqual(manager.registry.records(for: work.id).count, 1)
        env.store.deleteProfile(work.id)            // one that is seen to go still takes its own
        XCTAssertTrue(manager.registry.records(for: work.id).isEmpty)
        XCTAssertEqual(manager.registry.records(for: absent).count, 1, "and only its own")
        await wipe(env, profile: work.id)
    }

    func testIDParsingAcceptsAnIDOrAWebStoreAddress() {
        let id = "abcdefghijklmnopabcdefghijklmnop"
        XCTAssertEqual(ExtensionIDParser.id(from: id), id)
        XCTAssertEqual(ExtensionIDParser.id(from: " \(id)\n"), id)
        XCTAssertEqual(ExtensionIDParser.id(from: "https://chromewebstore.google.com/detail/ublock-origin-lite/\(id)?hl=en"), id)
        XCTAssertNil(ExtensionIDParser.id(from: "https://evil.example/detail/x/\(id)"))
        XCTAssertNil(ExtensionIDParser.id(from: "https://chromewebstore.google.com.evil.example/detail/x/\(id)"), "Look-alike host")
        XCTAssertNil(ExtensionIDParser.id(from: "https://evilchromewebstore.google.com/detail/x/\(id)"), "Suffix match is not enough")
        XCTAssertNil(ExtensionIDParser.id(from: "http://chromewebstore.google.com/detail/x/\(id)"), "https only")
        XCTAssertNil(ExtensionIDParser.id(from: "not an id"))
    }

    func testWebStoreRequestIsAnHTTPSURLForThatID() throws {
        let url = try WebStoreSource().url(for: "abcdefghijklmnopabcdefghijklmnop")
        XCTAssertEqual(url.scheme, "https")
        XCTAssertEqual(url.host, "clients2.google.com")
        XCTAssertTrue(url.absoluteString.contains("abcdefghijklmnopabcdefghijklmnop"))
        XCTAssertThrowsError(try WebStoreSource().url(for: "../../etc"))
    }

    /// WebKit calls only the delegate methods whose Objective-C selector the object answers. A Swift label
    /// that differs from the SDK's compiles with a warning and is never called (this hid the popup method).
    func testTheDelegateAnswersEverySelectorWebKitCalls() {
        let env = makeEnvironment()
        let manager: NSObject = env.extensions!
        let selectors = [
            "webExtensionController:openWindowsForExtensionContext:",
            "webExtensionController:focusedWindowForExtensionContext:",
            "webExtensionController:openNewWindowUsingConfiguration:forExtensionContext:completionHandler:",
            "webExtensionController:openNewTabUsingConfiguration:forExtensionContext:completionHandler:",
            "webExtensionController:openOptionsPageForExtensionContext:completionHandler:",
            "webExtensionController:promptForPermissions:inTab:forExtensionContext:completionHandler:",
            "webExtensionController:promptForPermissionToAccessURLs:inTab:forExtensionContext:completionHandler:",
            "webExtensionController:promptForPermissionMatchPatterns:inTab:forExtensionContext:completionHandler:",
            "webExtensionController:presentPopupForAction:forExtensionContext:completionHandler:",
        ]
        for name in selectors {
            XCTAssertTrue(manager.responds(to: NSSelectorFromString(name)), "Not implemented as WebKit expects: \(name)")
        }
    }
}
