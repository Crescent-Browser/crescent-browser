// Copyright 2026 Crescent Authors. MIT License.
import Foundation

/// A pending erase survives a process restart and blocks readers and writers
/// even when the index directory is inaccessible. The marker holds only IDs.
struct LocalIndexDeletion {
    typealias RemoveFile = @Sendable (URL) throws -> Void

    private let directory: URL
    private let preferenceKey: String
    private let removeFile: RemoveFile

    init(directory: URL, removeFile: @escaping RemoveFile) {
        self.directory = directory
        self.removeFile = removeFile
        preferenceKey = "pendingIndexRemoval:" + directory.standardizedFileURL.path
    }

    func file(_ profile: UUID) -> URL { directory.appendingPathComponent(profile.uuidString + ".json") }

    private var pending: Set<String> {
        Set(UserDefaults.standard.stringArray(forKey: preferenceKey) ?? [])
    }

    func isPending(_ profile: UUID) -> Bool { pending.contains(profile.uuidString) }

    @discardableResult
    func delete(_ profile: UUID) -> Bool {
        let id = profile.uuidString
        setPending(pending.union([id]))
        do {
            try removeFile(file(profile))
        } catch let error as CocoaError where error.code == .fileNoSuchFile || error.code == .fileReadNoSuchFile {
            // The intended state already holds.
        } catch {
            return false
        }
        setPending(pending.subtracting([id]))
        return true
    }

    func retry() {
        for profile in pending.compactMap(UUID.init(uuidString:)) { delete(profile) }
    }

    private func setPending(_ ids: Set<String>) {
        if ids.isEmpty { UserDefaults.standard.removeObject(forKey: preferenceKey) }
        else { UserDefaults.standard.set(ids.sorted(), forKey: preferenceKey) }
    }
}

actor LocalSearchHistory {
    private struct Record: Codable {
        var engine: String
        var terms: String
        var key: String
        var uses: Int
        var lastUse: Date
    }

    private let dataSetID: URL
    private let directory: URL
    private let deletion: LocalIndexDeletion
    private var generations: [UUID: Int] = [:]

    init(dataSetID: URL, removeFile: @escaping LocalIndexDeletion.RemoveFile = { try FileManager.default.removeItem(at: $0) }) {
        self.dataSetID = dataSetID
        directory = dataSetID.deletingLastPathComponent()
            .appendingPathComponent(dataSetID.lastPathComponent + ".earlier-searches", isDirectory: true)
        deletion = LocalIndexDeletion(directory: directory, removeFile: removeFile)
    }

    func recordSubmitted(_ terms: String, context: EntryContext, at time: Date, generation: Int = 0) {
        guard !context.isPrivate, context.dataSetID == dataSetID, SearchTerms.safe(terms), time.timeIntervalSince1970.isFinite else { return }
        let profile = context.profileID
        guard generation == generations[profile, default: 0], !deletion.isPending(profile) else { return }
        var records = load(profile)
        let key = SearchTerms.key(terms)
        if let index = records.firstIndex(where: { $0.engine == context.engine.id && $0.key == key }) {
            let count = min(records[index].uses, Int.max - 1) + 1
            let newer = time >= records[index].lastUse
            records[index].uses = count
            if newer {
                records[index].terms = terms
                records[index].lastUse = time
            }
        } else {
            records.append(Record(engine: context.engine.id, terms: terms, key: key, uses: 1, lastUse: time))
        }
        records.sort {
            if $0.lastUse != $1.lastUse { return $0.lastUse > $1.lastUse }
            if $0.key != $1.key { return $0.key < $1.key }
            return $0.engine < $1.engine
        }
        save(Array(records.prefix(200)), profile: profile)
    }

    func matches(_ query: String, context: EntryContext, limit: Int, generation: Int? = nil) -> [String] {
        guard !context.isPrivate, context.dataSetID == dataSetID, limit > 0, SearchTerms.safe(query) else { return [] }
        if let generation, generation != generations[context.profileID, default: 0] { return [] }
        let prefix = SearchTerms.key(query)
        return load(context.profileID).filter {
            $0.engine == context.engine.id && $0.key != prefix && SearchTerms.match(query, in: $0.terms) != nil
        }.sorted {
            let firstPrefix = $0.key.hasPrefix(prefix)
            let secondPrefix = $1.key.hasPrefix(prefix)
            if firstPrefix != secondPrefix { return firstPrefix }
            if $0.uses != $1.uses { return $0.uses > $1.uses }
            if $0.lastUse != $1.lastUse { return $0.lastUse > $1.lastUse }
            return $0.key < $1.key
        }.prefix(limit).map(\.terms)
    }

    @discardableResult
    func clear(profile: UUID, interval: DateInterval? = nil, generation: Int) -> Bool {
        guard generation >= generations[profile, default: 0] else { return false }
        generations[profile] = generation
        if let interval {
            guard !deletion.isPending(profile) else { return false }
            return save(load(profile).filter { !interval.contains($0.lastUse) }, profile: profile)
        }
        return deletion.delete(profile)
    }

    func retryPendingDeletions() { deletion.retry() }

    private func load(_ profile: UUID) -> [Record] {
        guard !deletion.isPending(profile) else { return [] }
        let url = deletion.file(profile)
        guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= 1_048_576,
              let data = try? Data(contentsOf: url), let records = try? JSONDecoder().decode([Record].self, from: data),
              records.count <= 200 else { return [] }
        var seen = Set<[String]>()
        return records.filter {
            $0.uses > 0 && $0.key == SearchTerms.key($0.terms) && SearchTerms.safe($0.terms) &&
                seen.insert([$0.engine, $0.key]).inserted
        }
    }

    @discardableResult
    private func save(_ records: [Record], profile: UUID) -> Bool {
        var folder = directory
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            var protection = URLResourceValues()
            protection.isExcludedFromBackup = true
            try folder.setResourceValues(protection)
            let data = try JSONEncoder().encode(records)
            try data.write(to: deletion.file(profile), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            return true
        } catch { return false }
    }
}
