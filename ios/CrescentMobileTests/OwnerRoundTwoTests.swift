import UIKit
import XCTest
@testable import Crescent

/// From the owner's second look at the TestFlight build (2026-12-01): the "saved" toast opens the Files app, a tab says which Space and Profile it is in, and a new
/// tab says where it will open.
@MainActor
final class OwnerRoundTwoTests: XCTestCase {
    // MARK: Files

    func testTheFilesLinkNamesTheFolderByItsRealPathWithItsSpacesEncoded() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Crescent Test \(UUID().uuidString)/Downloads", isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let url = try XCTUnwrap(FilesApp.url(showing: folder))
        XCTAssertEqual(url.scheme, "shareddocuments")
        XCTAssertTrue(url.absoluteString.hasPrefix("shareddocuments:///"), "the path after three slashes: \(url)")
        XCTAssertTrue(url.absoluteString.contains("Crescent%20Test"), "the space in the folder's name is encoded: \(url)")
        // an app's folder on a phone is under /var/mobile/Containers: left as the system gave it
        let onAPhone = URL(fileURLWithPath: "/var/mobile/Containers/Data/Application/ABCD/Documents/Downloads", isDirectory: true)
        XCTAssertEqual(FilesApp.url(showing: onAPhone)?.absoluteString, "shareddocuments:///var/mobile/Containers/Data/Application/ABCD/Documents/Downloads")
        XCTAssertTrue(url.absoluteString.hasSuffix("/Downloads"))
        XCTAssertEqual(url.path, folder.standardizedFileURL.path, "it reads back as the folder")
        XCTAssertEqual(FilesApp.home.absoluteString, "shareddocuments://")
    }

    private func finishedDownload() -> DownloadCenter.Item {
        DownloadCenter.Item(id: UUID(), filename: "sample.pdf", source: URL(string: "https://a.example/sample.pdf"), date: Date(), bytes: 10, state: .finished)
    }

    private func toast(in window: BrowserViewController) -> UIView? {
        window.view.subviews.first { $0.accessibilityIdentifier == "toast" }
    }

    func testTappingTheSavedToastOpensTheFilesAppAtTheDownloadsFolder() throws {
        let env = makeEnvironment()
        let window = BrowserViewController(environment: env, state: WindowState(spaceID: env.store.spaces[0].id, activeNodeID: nil))
        window.loadViewIfNeeded()
        var opened: [URL] = []
        window.opensLink = { url, done in opened.append(url); done(true) }

        window.noteDownload(finishedDownload(), .finished)
        let pill = try XCTUnwrap(toast(in: window))
        XCTAssertTrue(pill.isUserInteractionEnabled, "a saved file's toast can be tapped")
        XCTAssertTrue(pill.accessibilityLabel?.hasSuffix("Show in Files") ?? false, pill.accessibilityLabel ?? "")
        XCTAssertTrue(pill.accessibilityTraits.contains(.button))
        XCTAssertTrue(opened.isEmpty, "nothing opens until it is tapped")

        window.toastTapped()
        XCTAssertEqual(opened.count, 1)
        XCTAssertEqual(opened.first?.scheme, "shareddocuments")
        XCTAssertEqual(opened.first?.path, env.engine.downloads.directory.standardizedFileURL.path, "at the Downloads folder")
        XCTAssertNil(toast(in: window)?.superview, "the toast goes once it was used")
    }

    func testWhereTheFolderLinkDoesNotOpenTheFilesAppItselfIsOpened() throws {
        let env = makeEnvironment()
        let window = BrowserViewController(environment: env, state: WindowState(spaceID: env.store.spaces[0].id, activeNodeID: nil))
        window.loadViewIfNeeded()
        var opened: [URL] = []
        window.opensLink = { url, done in opened.append(url); done(false) }
        window.showDownloadsInFiles()
        XCTAssertEqual(opened.count, 2)
        XCTAssertEqual(opened.last, FilesApp.home, "the Files app's first screen is the fallback")
    }

    func testAToastWithNothingToDoLetsTheTapsThrough() throws {
        let env = makeEnvironment()
        let window = BrowserViewController(environment: env, state: WindowState(spaceID: env.store.spaces[0].id, activeNodeID: nil))
        window.loadViewIfNeeded()
        window.noteDownload(finishedDownload(), .started)
        XCTAssertFalse(try XCTUnwrap(toast(in: window)).isUserInteractionEnabled, "a toast that only says something does not take the page's taps")
    }

    // MARK: Which Space a tab is in

    func testATabSaysWhichSpaceItIsInOnlyWhenThereIsAnotherToTellItFrom() throws {
        let store = TabStore()
        let home = store.spaces[0]
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: home.id))
        XCTAssertNil(store.placeLabel(of: tab), "one Space: nothing to tell apart")
        XCTAssertNil(store.placeLabel(ofSpace: home))

        let second = try XCTUnwrap(store.addSpace(named: "Weekend", in: home.profileID))
        let other = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: second.id))
        XCTAssertEqual(store.placeLabel(of: other), "Weekend", "two Spaces of one Profile: the Space")
        XCTAssertEqual(store.placeLabel(of: tab), home.name)

        let work = store.addProfile(named: "Work")
        let office = try XCTUnwrap(store.spaces(in: work.id).first ?? store.addSpace(named: "Office", in: work.id))
        let signedIn = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: office.id))
        XCTAssertEqual(store.placeLabel(of: signedIn), "\(office.name) · Work", "several Profiles: the Profile too, so the same page in two Profiles is told apart")
        XCTAssertEqual(store.placeLabel(of: other), "Weekend · \(store.profile(home.profileID)?.name ?? "")")
    }

    func testAPinnedOrSpacelessNodeHasPlaceLabelOnlyFromItsSpace() throws {
        let store = TabStore()
        let home = store.spaces[0]
        _ = store.addSpace(named: "Weekend", in: home.profileID)
        let node = Node(id: UUID(), profileID: home.profileID, spaceID: nil, section: .favorite, kind: .page, parentID: nil, title: "Fav",
                        url: URL(string: "https://f.example/"), savedURL: nil, createdAt: Date(), lastActiveAt: Date())
        XCTAssertNil(store.placeLabel(of: node), "a Favorite belongs to its Profile, not to a Space")
    }
}
