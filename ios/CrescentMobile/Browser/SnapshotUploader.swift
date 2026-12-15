import CryptoKit
import CrescentCore
import Foundation

/// Takes a snapshot the phone made to the computer (docs/page-snapshots-ios.md, section 2, step 6): seals the file, puts it on the Hub, and only then lets the
/// pin name it (SPEC 6.9: the file goes up first, the capture second, so no device finds a capture whose file is not there).
///
/// There is no separate outbox file. What waits is the snapshot's own state: a pinned page whose capture the synced tree does not carry yet (`TabStore.publishes`
/// is false), with its sealed file in the store. That is saved with the tab model, so it survives a relaunch, and deleting the tab deletes the wait: nothing of it
/// is ever sent. A retry puts the same sealed file under the same hash, so it cannot duplicate anything; the pin goes out when `onHub` flips, through the sync
/// bridge like every other change.
///
/// Off unless `SnapshotPublishing.isOn` (see there): then a snapshot stays on the phone, as in the first Take PR.
@MainActor
final class SnapshotUploader {
    /// What to tell about a snapshot that is not on the computer yet.
    enum Status: Equatable, Sendable {
        /// Waiting for the computer (not reachable, busy, asked to wait).
        case waiting
        /// The computer's room for snapshots is full: the snapshot stays on this phone, and is offered again later.
        case storageFull
        /// This file cannot go up (the computer will not take it); the others are not held behind it.
        case failed
    }

    /// Why the uploader is being woken.
    enum Nudge {
        /// Something new to send, or the app starting: nothing is waited out.
        case fresh
        /// A sync reached the computer, the network changed, the app came to the front: a wait that was for the computer being away is over; the others are not.
        case reachable
    }

    /// How long a full computer (or one that removed this phone) is left alone before the file is offered again.
    static let storageFullRetry: TimeInterval = 30 * 60

    private let store: TabStore
    private let files: SnapshotStore
    /// (replaceable, for the UI tests that put a stand-in computer behind the app)
    var world: SnapshotWorld
    private let crypto: CryptoProvider
    private let isOn: () -> Bool
    private let now: () -> Date
    private(set) var status: [UUID: Status] = [:]
    /// The words under a snapshot's bar changed.
    var onStatusChange: (() -> Void)?
    /// A file went up: its pin can be published now (the sync bridge runs, then a sync).
    var onUploaded: (() -> Void)?
    /// Saves the tab model now, and says whether it did. A reference's key lives nowhere else, so a page is never dropped before it is saved.
    var persist: () -> Bool = { true }
    private var running = false
    private var failures = 0
    /// After a failure that waiting mends (the computer is away, busy).
    private var backoffUntil = Date.distantPast
    /// Whether that failure was the computer being away: a sync that reaches it ends the wait.
    private var awayFailure = false
    /// After a full computer, or one that removed this phone: not woken by a sync, which says nothing about room.
    private var holdUntil = Date.distantPast
    /// Files the computer will not take (this launch): not offered again, and not holding the ones behind them.
    private var refused = Set<String>()

    init(store: TabStore, files: SnapshotStore, world: SnapshotWorld, crypto: CryptoProvider = CryptoProvider(), isOn: @escaping () -> Bool = { SnapshotPublishing.isOn },
         now: @escaping () -> Date = Date.init) {
        self.store = store; self.files = files; self.world = world; self.crypto = crypto; self.isOn = isOn; self.now = now
    }

    /// Whether a page's snapshot is waiting to go up (for the bar), and what to say about it.
    func waitingStatus(of node: Node) -> Status? {
        guard isOn(), world.syncState == .paired, let capture = node.capture, !store.publishes(capture), capture.remote != nil else { return nil }
        return status[node.id] ?? .waiting
    }

    /// Something changed that a wait may have been for: try now (see `Nudge`).
    func nudge(_ reason: Nudge = .reachable) async {
        switch reason {
        case .fresh:
            backoffUntil = .distantPast; holdUntil = .distantPast; failures = 0; awayFailure = false
        case .reachable:
            if awayFailure { backoffUntil = .distantPast; awayFailure = false }
        }
        await run()
    }

    /// Seals what is not sealed and puts what is not up. Does nothing when publishing is off or the phone has no computer.
    func run() async {
        guard !running, isOn(), world.syncState == .paired, let vault = world.vaultID, now() >= backoffUntil, now() >= holdUntil else { return }
        running = true
        defer { running = false }
        seal(for: vault)
        guard !store.unpublishedSnapshots().filter({ $0.capture?.remote != nil }).isEmpty else { return }
        let stale = world.lastReached.map { now().timeIntervalSince($0) > SnapshotLoader.freshContact } ?? true
        guard let connection = await world.connect(refresh: stale) else {
            fail(away: true)
            return
        }
        var uploaded = false
        defer { if uploaded { onUploaded?() } }
        for node in store.unpublishedSnapshots() {
            // (looked at again for each: the person may have deleted it while the one before was going up, and then nothing of it is sent)
            guard let current = store.node(node.id), let capture = current.capture, !store.publishes(capture), let remote = capture.remote, remote.vault == vault,
                  !refused.contains(remote.hash), let sealed = files.readSealed(capture.id) else { continue }
            switch await connection.putFile(hash: remote.hash, sealed: sealed) {
            case .stored:
                // (the phone may have moved to another vault while it went up: then it is not on this phone's Hub)
                let named = store.updateCapture(node.id) { held in
                    guard held.remote?.hash == remote.hash, held.remote?.vault == remote.vault, self.world.vaultID == remote.vault else { return }
                    held.remote?.onHub = true
                }
                if named { uploaded = true }
                setStatus(nil, for: node.id)
                failures = 0
            case .failed(.storageFull):
                // the same computer would say the same to the files behind this one: stop, and wait
                for waiting in store.unpublishedSnapshots() where waiting.capture?.remote != nil { setStatus(.storageFull, for: waiting.id) }
                holdUntil = now().addingTimeInterval(Self.storageFullRetry)
                return
            case .failed(.revoked):
                setStatus(.waiting, for: node.id)
                holdUntil = now().addingTimeInterval(Self.storageFullRetry)
                return
            case .failed(.unreachable):
                setStatus(.waiting, for: node.id)
                fail(away: true)
                return
            case .failed(.busy), .failed(.rejected):
                setStatus(.waiting, for: node.id)
                fail(away: false)
                return
            case .failed(.mismatch), .failed(.tooLarge), .failed(.refused):
                // this file will not go up, whatever is tried: it does not hold the others behind it
                refused.insert(remote.hash)
                setStatus(.failed, for: node.id)
            case .failed(.notFound):
                setStatus(.waiting, for: node.id)
                fail(away: false)
                return
            }
        }
    }

    private func fail(away: Bool) {
        failures += 1
        backoffUntil = now().addingTimeInterval(SyncEngine.backoff(afterFailures: failures))
        awayFailure = away
    }

    // MARK: Sealing

    /// Seals every snapshot that is only a page on this phone (or was sealed for another vault). The order keeps a stop harmless: the sealed file is saved first, then
    /// the reference to it (the key is nowhere else), then the model is saved, and only then is the page it replaces dropped.
    private func seal(for vault: String) {
        for node in store.unpublishedSnapshots() {
            guard let capture = node.capture else { continue }
            if let remote = capture.remote {
                promotePending(of: capture, remote)
                if remote.vault == vault {
                    // a stop left both the page and its sealed copy: the sealed one is the copy once the model that names it is saved
                    if files.read(capture.id) != nil, files.readSealed(capture.id) != nil, persist() { files.removeWritten(capture.id) }
                    continue
                }
                // sealed for a vault this phone is no longer in: opened with what it was sealed with, sealed again for this one beside the old file
                guard let sealed = files.readSealed(capture.id),
                      let page = try? SnapshotSeal.open(sealed, vault: remote.vault, reference: SnapshotLoader.reference(of: capture, remote), crypto: crypto),
                      let again = try? SnapshotSeal.seal(page, vault: vault, crypto: crypto), (try? files.writePendingSealed(again.sealed, id: capture.id)) != nil else { continue }
                let reference = SnapshotCapture.Remote(hash: again.hash, bytes: again.bytes, key: again.key, vault: vault, capturedAtMS: remote.capturedAtMS, onHub: false)
                if store.updateCapture(node.id, { $0.remote = reference; $0.bytes = again.bytes }), persist() { files.promotePendingSealed(capture.id) }
            } else {
                guard let page = files.read(capture.id), let sealed = try? SnapshotSeal.seal(page, vault: vault, crypto: crypto),
                      (try? files.writeSealed(sealed.sealed, id: capture.id)) != nil else { continue }
                let reference = SnapshotCapture.Remote(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, vault: vault, capturedAtMS: TabStore.milliseconds(capture.capturedAt), onHub: false)
                if store.updateCapture(node.id, { $0.remote = reference; $0.bytes = sealed.bytes }), persist() { files.removeWritten(capture.id) }
            }
        }
    }

    /// A stop between "the model naming a new sealed file is saved" and "that file is put in place" left it waiting beside the old one: it is put in place if it is
    /// the file the saved reference names, and dropped if it is not (the model was not saved).
    private func promotePending(of capture: SnapshotCapture, _ remote: SnapshotCapture.Remote) {
        guard let pending = files.readPendingSealed(capture.id) else { return }
        let hash = SHA256.hash(data: pending).map { String(format: "%02x", $0) }.joined()
        if hash == remote.hash { if persist() { files.promotePendingSealed(capture.id) } } else { files.removePendingSealed(capture.id) }
    }

    private func setStatus(_ value: Status?, for id: UUID) {
        guard status[id] != value else { return }
        status[id] = value
        onStatusChange?()
    }
}
