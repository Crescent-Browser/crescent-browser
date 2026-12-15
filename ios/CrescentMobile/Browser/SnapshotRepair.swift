import CrescentCore
import Foundation

/// Puts back a file the computer lost (docs/page-snapshots-ios.md, section 4: "File gone from the computer"). The Hub keeps files outside every backup and the Recovery
/// Kit, so a computer restored from its kit has the snapshots' pins and none of their files. A phone that still keeps a sealed copy (the file as it was uploaded
/// or fetched, whose hash is the snapshot's reference) sends it again, so every snapshot is on the computer again and every other device can open it.
///
/// It lists the Hub's files, and sends only what is missing. It asks at most once in a while, and only when the computer has just answered.
@MainActor
final class SnapshotRepair {
    private let store: TabStore
    private let files: SnapshotStore
    var world: SnapshotWorld
    /// How long to leave the computer alone after looking (a restored computer needs one look, not one every fifteen seconds).
    var interval: TimeInterval
    private var lastLook: Date?
    private var running = false

    init(store: TabStore, files: SnapshotStore, world: SnapshotWorld, interval: TimeInterval = 30 * 60) {
        self.store = store; self.files = files; self.world = world; self.interval = interval
    }

    /// Looks at the computer's files and puts back what it lacks. Returns the hashes sent. Does nothing unless a look is due and this phone is paired.
    @discardableResult
    func runIfDue(now: Date = Date()) async -> [String] {
        guard !running, world.syncState == .paired else { return [] }
        if let lastLook, now.timeIntervalSince(lastLook) < interval { return [] }
        // what this phone keeps a sealed copy of, among the snapshots the Hub should have
        var held: [String: UUID] = [:]
        let captures = store.nodes.compactMap(\.capture) + store.archive.compactMap(\.capture)
        for capture in captures {
            guard let remote = capture.remote, remote.onHub, files.readSealed(capture.id) != nil else { continue }
            held[remote.hash] = capture.id
        }
        guard !held.isEmpty else { return [] }
        running = true
        defer { running = false }
        // Only what the synced tree still names goes back: a snapshot the computer deleted on purpose (Delete all, a purged pin) must not return, and the
        // tree, not this phone's own list, is what the computer holds.
        guard let named = await world.hashesNamedByTree() else { return [] }
        held = held.filter { named.contains($0.key) }
        guard !held.isEmpty else { lastLook = now; return [] }          // nothing this phone keeps is named: not looked into again at every sync
        guard let connection = await world.connect(refresh: false) else { return [] }
        lastLook = now
        let listing = await connection.listFiles()
        guard case .success(let listed) = listing else {
            // not reached: look again soon; reached and refused (an older desktop that has no such route): leave it alone for a while
            if case .failure(let error) = listing, case .unreachable = error.failure { lastLook = nil }
            return []
        }
        let there = Set(listed.map(\.hash))
        var sent: [String] = []
        for (hash, id) in held.sorted(by: { $0.key < $1.key }) where !there.contains(hash) {
            guard let sealed = files.readSealed(id) else { continue }
            switch await connection.putFile(hash: hash, sealed: sealed) {
            case .stored: sent.append(hash)
            case .failed(.storageFull), .failed(.revoked), .failed(.unreachable): return sent      // nothing more to do now
            case .failed: continue
            }
        }
        return sent
    }
}
