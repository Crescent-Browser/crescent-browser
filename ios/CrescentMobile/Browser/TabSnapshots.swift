import Observation
import UIKit
import WebKit

/// Pictures of the phone's tabs for the tab switcher. One is taken when the person leaves a page and when the switcher opens, scaled down,
/// and written to Application Support so the cards survive a relaunch, an update and a reinstall over the app (they were in Caches, which Apple says an
/// update may empty and iOS empties when the phone is short of room: the owner's private tabs lost every picture when the app was installed over itself,
/// 2026-12-01; a card without a picture shows the site's tile).
/// They are pictures of pages the person had open, so Clear Browsing Data and closing a tab remove them. A private tab's is kept like the others (on the
/// phone only: the folder is left out of backups), for as long as the tab is open, so its card still shows the page after the app is closed and opened
/// again (owner, 2026-11-27): closing the tab, Clear Browsing Data, and the clean-up at launch (a tab that is gone) remove it.
@MainActor
@Observable
final class TabSnapshots {
    static let width: CGFloat = 320
    static var defaultDirectory: URL? {
        (try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true))?
            .appendingPathComponent("TabSnapshots", isDirectory: true)
    }
    /// Where the pictures were kept before 1.0 (Caches).
    static var legacyDirectory: URL? {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first?.appendingPathComponent("TabSnapshots", isDirectory: true)
    }

    /// Bumped when a picture changes, so a switcher that is open redraws.
    private(set) var revision = 0
    @ObservationIgnored private var images: [UUID: UIImage] = [:]
    @ObservationIgnored private var recent: [UUID] = []
    /// Tabs known to have no picture on disk, so a switcher redrawing on every frame of a drag does not look again each time.
    @ObservationIgnored private var missing: Set<UUID> = []
    /// The capture under way for each tab: one that finishes after its tab closed (or after a newer capture) is thrown away.
    @ObservationIgnored private var pending: [UUID: UUID] = [:]
    @ObservationIgnored private let writer = DispatchQueue(label: "com.crescentbrowser.ios.tab-snapshots", qos: .utility)
    @ObservationIgnored private let directory: URL?
    @ObservationIgnored private let memoryLimit = 12

    init(directory: URL? = TabSnapshots.defaultDirectory, legacyDirectory: URL? = nil) {
        self.directory = directory
        if let directory {
            Self.prepare(directory)
            // (the app's own folder only: a test's folder has no earlier place)
            let legacy = legacyDirectory ?? (directory == Self.defaultDirectory ? Self.legacyDirectory : nil)
            if let legacy { Self.moveLegacy(from: legacy, to: directory) }
        }
    }

    /// The folder exists and is left out of backups (pictures of pages the person had open stay on the phone).
    private static func prepare(_ directory: URL) {
        var folder = directory
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        var keep = URLResourceValues()
        keep.isExcludedFromBackup = true
        try? folder.setResourceValues(keep)
    }

    /// Takes the pictures an earlier version left in Caches over (a picture already here is newer and stays), then removes that folder.
    static func moveLegacy(from legacy: URL, to directory: URL) {
        let fm = FileManager.default
        guard let names = try? fm.contentsOfDirectory(atPath: legacy.path) else { return }
        for name in names where name.hasSuffix(".jpg") {
            let target = directory.appendingPathComponent(name)
            if !fm.fileExists(atPath: target.path) { try? fm.moveItem(at: legacy.appendingPathComponent(name), to: target) }
        }
        try? fm.removeItem(at: legacy)
    }

    func image(for id: UUID) -> UIImage? {
        _ = revision
        if let image = images[id] { return image }
        if missing.contains(id) { return nil }
        guard let url = file(id), let data = try? Data(contentsOf: url), let image = UIImage(data: data) else {
            missing.insert(id)
            return nil
        }
        keep(image, id)
        return image
    }

    /// Takes a picture of a page on screen. Nothing for a page that has not loaded or failed (its card shows the site's tile instead).
    func capture(_ session: TabSession, then done: (() -> Void)? = nil) {
        let webView = session.webView
        guard webView.window != nil, webView.bounds.width > 0, session.hasContent, session.failure == nil else { done?(); return }
        let configuration = WKSnapshotConfiguration()
        configuration.snapshotWidth = NSNumber(value: Double(Self.width))
        configuration.afterScreenUpdates = false
        let id = session.nodeID
        let token = UUID()
        pending[id] = token
        // A page with no background of its own is see-through (the web view is not opaque): it is drawn on the colour the browser shows
        // behind pages.
        let ground = Self.pageGround.resolvedColor(with: webView.traitCollection)
        webView.takeSnapshot(with: configuration) { [weak self] image, _ in
            MainActor.assumeIsolated {
                if let self, let image, self.pending[id] == token {
                    self.pending[id] = nil
                    let small = Self.shrink(image, on: ground)
                    self.revision += 1
                    self.keep(small, id)
                    if let url = self.file(id) {
                        self.writer.async {
                            guard let data = small.jpegData(compressionQuality: 0.7) else { return }
                            try? data.write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
                        }
                    }
                }
                done?()
            }
        }
    }

    func remove(_ id: UUID) {
        images[id] = nil
        recent.removeAll { $0 == id }
        pending[id] = nil
        missing.insert(id)
        if let url = file(id) { writer.async { try? FileManager.default.removeItem(at: url) } }
        revision += 1
    }

    func removeAll() {
        images.removeAll()
        recent.removeAll()
        pending.removeAll()
        missing.removeAll()
        if let directory {
            writer.sync {                            // after any write still queued
                try? FileManager.default.removeItem(at: directory)
                Self.prepare(directory)
            }
        }
        revision += 1
    }

    /// Deletes the pictures of everything that is not an open tab any more (closed, archived, pinned, in a deleted Space, or removed by
    /// another window or by sync), on disk too.
    func prune(keeping ids: Set<UUID>) {
        for id in Array(images.keys) where !ids.contains(id) { images[id] = nil }
        recent.removeAll { !ids.contains($0) }
        for id in Array(pending.keys) where !ids.contains(id) { pending[id] = nil }
        guard let directory else { return }
        writer.sync {
            guard let files = try? FileManager.default.contentsOfDirectory(atPath: directory.path) else { return }
            for name in files where name.hasSuffix(".jpg") {
                if let id = UUID(uuidString: String(name.dropLast(4))), ids.contains(id) { continue }
                try? FileManager.default.removeItem(at: directory.appendingPathComponent(name))
            }
        }
    }

    private func file(_ id: UUID) -> URL? { directory?.appendingPathComponent("\(id.uuidString).jpg") }

    var directoryForTests: URL? { directory }

    private func keep(_ image: UIImage, _ id: UUID) {
        missing.remove(id)
        images[id] = image
        recent.removeAll { $0 == id }
        recent.append(id)
        while recent.count > memoryLimit { images[recent.removeFirst()] = nil }
    }

    /// What the browser shows behind a page (BrowserViewController's background).
    static let pageGround = UIColor { $0.userInterfaceStyle == .dark ? UIColor(hex: 0x0B0D14) : UIColor(hex: 0xF4F3EF) }

    private static func shrink(_ image: UIImage, on ground: UIColor) -> UIImage {
        let scale = min(1, width / max(image.size.width, 1))
        let size = CGSize(width: image.size.width * scale, height: image.size.height * scale)
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1.5
        format.opaque = true
        return UIGraphicsImageRenderer(size: size, format: format).image { context in
            ground.setFill()
            context.fill(CGRect(origin: .zero, size: size))
            image.draw(in: CGRect(origin: .zero, size: size))
        }
    }
}
