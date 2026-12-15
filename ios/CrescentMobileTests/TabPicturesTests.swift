import UIKit
import XCTest
@testable import Crescent

/// Where the tab switcher's pictures live. They were in Caches, which an update may empty and iOS empties when the phone is short of room: the owner's
/// private tabs lost every picture when the app was installed over itself (2026-12-01), while their addresses (in Application Support) were still there.
@MainActor
final class TabPicturesTests: XCTestCase {
    private let picture = UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { _ in }.jpegData(compressionQuality: 0.5)!

    func testThePicturesAreKeptWhereAnUpdateAndLowStorageLeaveThemAlone() throws {
        let path = try XCTUnwrap(TabSnapshots.defaultDirectory).path
        XCTAssertTrue(path.contains("/Library/Application Support/"), "not in Caches: \(path)")
        XCTAssertFalse(path.contains("/Caches/"), path)
    }

    func testThePicturesAreLeftOutOfBackups() throws {
        let directory = makeTempDirectory().appendingPathComponent("pictures")
        let snapshots = TabSnapshots(directory: directory)
        XCTAssertEqual(try directory.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
        snapshots.removeAll()          // (Clear Browsing Data makes the folder again)
        XCTAssertEqual(try directory.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
    }

    func testPicturesAnEarlierVersionLeftInCachesComeOverAndTheOldFolderGoes() throws {
        let root = makeTempDirectory()
        let legacy = root.appendingPathComponent("Caches/TabSnapshots")
        let directory = root.appendingPathComponent("Application Support/TabSnapshots")
        try FileManager.default.createDirectory(at: legacy, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let old = UUID(), both = UUID()
        let newer = UIGraphicsImageRenderer(size: CGSize(width: 9, height: 9)).image { _ in }.jpegData(compressionQuality: 0.5)!
        try picture.write(to: legacy.appendingPathComponent("\(old.uuidString).jpg"))
        try picture.write(to: legacy.appendingPathComponent("\(both.uuidString).jpg"))
        try newer.write(to: directory.appendingPathComponent("\(both.uuidString).jpg"))
        try Data("other".utf8).write(to: legacy.appendingPathComponent("notes.txt"))

        let snapshots = TabSnapshots(directory: directory, legacyDirectory: legacy)

        XCTAssertNotNil(snapshots.image(for: old), "the picture from Caches is there")
        XCTAssertEqual(try Data(contentsOf: directory.appendingPathComponent("\(both.uuidString).jpg")), newer, "a picture already here is newer and stays")
        XCTAssertFalse(FileManager.default.fileExists(atPath: legacy.path), "the old folder is gone")
    }

    func testAFreshPhoneHasNoOldFolderToTakeOver() throws {
        let root = makeTempDirectory()
        let directory = root.appendingPathComponent("TabSnapshots")
        let snapshots = TabSnapshots(directory: directory, legacyDirectory: root.appendingPathComponent("nothing-here"))
        XCTAssertNil(snapshots.image(for: UUID()))
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: directory.path), [])
    }
}
