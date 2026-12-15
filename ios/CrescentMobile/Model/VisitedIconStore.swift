// Copyright 2026 Crescent Authors. MIT License.
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

actor VisitedIconStore {
    private struct Entry: Codable {
        let png: Data
        let recorded: Date
    }
    private struct ProfileIndex: Codable {
        let salt: UUID
        var entries: [String: Entry] = [:]
    }

    private static let lifespan: TimeInterval = 30 * 86_400
    private let dataSetID: URL
    private let directory: URL
    private let deletion: LocalIndexDeletion
    private var generations: [UUID: Int] = [:]

    init(dataSetID: URL, removeFile: @escaping LocalIndexDeletion.RemoveFile = { try FileManager.default.removeItem(at: $0) }) {
        self.dataSetID = dataSetID
        directory = dataSetID.deletingLastPathComponent()
            .appendingPathComponent(dataSetID.lastPathComponent + ".visited-icons", isDirectory: true)
        deletion = LocalIndexDeletion(directory: directory, removeFile: removeFile)
    }

    func cachedIcon(for page: URL, context: EntryContext, now: Date, generation: Int? = nil) -> Data? {
        if let generation, generation != generations[context.profileID, default: 0] { return nil }
        guard !context.isPrivate, context.dataSetID == dataSetID, let canonical = VisitedIconCapture.canonicalPage(page),
              let index = load(context.profileID, now: now), let entry = index.entries[digest(canonical, salt: index.salt)] else { return nil }
        return entry.png
    }

    func record(page: URL, icon: Data, context: EntryContext, at now: Date, generation: Int) {
        let profile = context.profileID
        guard !context.isPrivate, context.dataSetID == dataSetID, generation == generations[profile, default: 0],
              !deletion.isPending(profile), let canonical = VisitedIconCapture.canonicalPage(page), let png = downsample(icon) else { return }
        var index = load(profile, now: now) ?? ProfileIndex(salt: UUID())
        guard !deletion.isPending(profile) else { return }
        index.entries[digest(canonical, salt: index.salt)] = Entry(png: png, recorded: now)
        let fresh = index.entries.sorted { $0.value.recorded == $1.value.recorded ? $0.key < $1.key : $0.value.recorded > $1.value.recorded }
        index.entries = Dictionary(uniqueKeysWithValues: fresh.prefix(256).map { ($0.key, $0.value) })
        save(index, profile: profile)
    }

    @discardableResult
    func clear(profile: UUID, generation: Int) -> Bool {
        guard generation >= generations[profile, default: 0] else { return false }
        generations[profile] = generation
        return deletion.delete(profile)
    }

    func pruneExpired(now: Date) {
        deletion.retry()
        guard let files = try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil) else { return }
        for file in files where file.pathExtension == "json" {
            guard let profile = UUID(uuidString: file.deletingPathExtension().lastPathComponent) else { continue }
            _ = load(profile, now: now)
        }
    }

    private func digest(_ page: String, salt: UUID) -> String {
        SHA256.hash(data: Data((salt.uuidString + page).utf8)).map { String(format: "%02x", $0) }.joined()
    }

    private func load(_ profile: UUID, now: Date) -> ProfileIndex? {
        guard !deletion.isPending(profile) else { return nil }
        let url = deletion.file(profile)
        guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= 4_194_304,
              let data = try? Data(contentsOf: url), var decoded = try? JSONDecoder().decode(ProfileIndex.self, from: data),
              decoded.entries.count <= 256 else { return nil }
        let live = decoded.entries.filter {
            let age = now.timeIntervalSince($0.value.recorded)
            // A sweep can carry a clock sample from before the actor recorded this icon.
            return age < Self.lifespan
        }
        if live.count != decoded.entries.count {
            guard !live.isEmpty else {
                deletion.delete(profile)
                return nil
            }
            decoded.entries = live
            save(decoded, profile: profile)
        }
        return decoded
    }

    private func save(_ index: ProfileIndex, profile: UUID) {
        var folder = directory
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            var protection = URLResourceValues()
            protection.isExcludedFromBackup = true
            try folder.setResourceValues(protection)
            try JSONEncoder().encode(index).write(to: deletion.file(profile), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        } catch { /* Visited icons are optional. */ }
    }

    private func downsample(_ icon: Data) -> Data? {
        guard icon.count <= 64 * 1024, let source = CGImageSourceCreateWithData(icon as CFData, nil),
              let type = CGImageSourceGetType(source) as String?, [UTType.png.identifier, "com.microsoft.ico"].contains(type),
              CGImageSourceGetCount(source) <= 32,
              let info = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
              let width = info[kCGImagePropertyPixelWidth] as? Int, let height = info[kCGImagePropertyPixelHeight] as? Int,
              (1...512).contains(width), (1...512).contains(height),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: 32
              ] as CFDictionary) else { return nil }
        let output = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(output, UTType.png.identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(destination, image, nil)
        return CGImageDestinationFinalize(destination) ? output as Data : nil
    }
}
