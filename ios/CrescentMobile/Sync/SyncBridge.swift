import CrescentCore
import Foundation

/// Keeps the tab model and the synced tree in step (#65): what the desktop shares (Profiles, Spaces, folders, pins, Favorites) appears in the
/// tabs and Spaces, and what the person changes there is sent to the desktop.
///
/// It works by comparing trees, not by replaying events, so it needs no record of what the person did and heals itself after a crash:
///  1. what the tab model has now, against what the phone and the Hub last agreed on, gives the person's changes, which become commands
///     (`TreePlanner`) and enter the core's durable outbox;
///  2. the core's view (the Hub's state plus those pending commands) is then made the tab model's state for the synced part
///     (`TabStore.applySyncedTree`), which is how the desktop's changes arrive;
///  3. the result is the new agreement (the checkpoint). It is saved **inside the tab model's file**, so the tabs and the agreement are always
///     one generation, and it holds only what the core has accepted: a change that was refused or interrupted stays a difference to send.
/// Today tabs, splits and Archive are not synced (the desktop does not publish them) and are never touched.
/// What the bridge needs from the sync engine (a stand-in in tests).
@MainActor
protocol BridgeHost: AnyObject {
    var isPaired: Bool { get }
    var bridgeCore: SyncCore? { get }
    var bridgeVault: String? { get }
    /// The bridge put commands in the core's outbox: the count the screen shows is out of date.
    func bridgeQueued() async
    /// What the bridge could not do, or `nil` once it can.
    func bridgeReported(_ problem: String?)
}

extension BridgeHost {
    func bridgeQueued() async {}
    func bridgeReported(_ problem: String?) {}
}

extension SyncEngine: BridgeHost {
    var isPaired: Bool { state == .paired }
    var bridgeCore: SyncCore? { core }
    var bridgeVault: String? { vaultID }
}

@MainActor
final class SyncBridge {
    private let store: TabStore
    private let engine: BridgeHost
    /// Who caused a change that was not the person's (a script, an import), until its command is made.
    private var origins: [UUID: ChangeOrigin] = [:]
    private var active: Task<Void, Never>?
    private var rerun = false
    private var debounce: Task<Void, Never>?
    private var queuedThisPass = false
    /// Every id any attempt of this pass made a command for (the Hub has not acknowledged them).
    private var sentThisPass = Set<String>()
    private var heldRetries = 0
    /// Nodes whose change the core took and does not show, as they were when sent (see `TreePlanner.plan`). Lost when the app stops, which is
    /// one more try after a restart, never a loop.
    private var refusedChanges: [String: SyncedEntity] = [:]
    private var refusedDeletes = Set<String>()
    private var refusedAt: [String: Date] = [:]
    private var refusedDeleteAt: [String: Date] = [:]
    /// A refusal is tried again after this long (a full Hub may have room by then), never sooner: one repeat per node per interval.
    static let refusalRetryInterval: TimeInterval = 600
    private let now: () -> Date
    private var sessionToken: String?
    /// The last problem a pass met, for the Sync screen.
    private(set) var lastError: String?
    private(set) var passes = 0
    /// Writes the tab model (with its checkpoint) now; `false` if that failed.
    var persist: (() -> Bool)?
    /// The bridge made commands: they should be sent.
    var onQueued: (() -> Void)?
    /// Whether this phone keeps a copy of a snapshot (a snapshot from another Hub that it has no copy of is a plain pin again).
    var hasSnapshotCopy: ((SnapshotCapture) -> Bool)?

    init(store: TabStore, engine: BridgeHost, now: @escaping () -> Date = Date.init) {
        self.store = store
        self.engine = engine
        self.now = now
    }

    /// A change in the tab model. Our own application of the Hub's state (`.sync`) is not a change of the person's.
    func storeChanged(_ change: ChangeRecord) {
        if change.origin == .sync { return }
        for id in change.ids {
            if change.origin == .script || change.origin == .importer { origins[id] = change.origin } else { origins[id] = nil }
        }
        schedule(after: .milliseconds(400))
    }

    /// The core applied entries from the Hub (or was bootstrapped): bring the tabs up to date.
    func remoteChanged() { schedule(after: .zero) }

    private func schedule(after delay: Duration) {
        debounce?.cancel()
        debounce = Task { [weak self] in
            if delay > .zero { try? await Task.sleep(for: delay) }
            guard !Task.isCancelled else { return }
            await self?.run()
        }
    }

    /// Passes, now. They never overlap: a request that arrives during one makes another run right after it, and its caller waits for that too.
    func run() async {
        if let active { rerun = true; await active.value; return }
        let task = Task { @MainActor [self] in
            repeat {
                rerun = false
                await pass()
            } while rerun
            active = nil
        }
        active = task
        await task.value
    }

    private enum Outcome { case finished, stale }

    private func pass() async {
        guard engine.isPaired, let core = engine.bridgeCore, let vault = engine.bridgeVault else { return }
        queuedThisPass = false
        sentThisPass = []
        do {
            // A phone that has paired and not yet fetched the Hub's state has an empty view: publishing its starter tree now would put it next to
            // the desktop's. Nothing happens until the bootstrap is in.
            let status = try await core.status()
            guard status["needsBootstrap"]?.bool != true else { return }
            try await openSession(core, vault)
            var outcome = Outcome.stale
            let outbox = Int(status["outbox"]?.int ?? 0)
            for _ in 0..<3 where outcome == .stale { outcome = try await attempt(core, vault, outbox: outbox) }
            if outcome == .finished { passes += 1 } else { schedule(after: .seconds(1)) }    // still being edited: look again in a moment
        } catch {
            lastError = "Sync of tabs failed: \(error)"
        }
        engine.bridgeReported(lastError)
        if queuedThisPass {
            await engine.bridgeQueued()
            onQueued?()
        }
    }

    /// The agreement belongs to one core database. A different one (this phone disconnected and paired again, maybe to another desktop) starts
    /// it over, so nothing the old Hub knew is taken for something this one deleted.
    private func openSession(_ core: SyncCore, _ vault: String) async throws {
        let token: String
        if let data = try await core.appValue("bridge.session"), let text = String(data: data, encoding: .utf8), !text.isEmpty {
            token = text
        } else {
            token = UUID().uuidString
            try await core.setAppValue(Data(token.utf8), for: "bridge.session")
        }
        let current = store.syncCheckpoint
        if current.session != token || current.vault != vault { store.resetSyncCheckpoint(session: token, vault: vault, hasCopy: hasSnapshotCopy ?? { _ in true }) }
        // another core database (or vault) is another Hub's story: what an earlier one refused says nothing about this one
        if sessionToken != token { refusedChanges = [:]; refusedDeletes = []; refusedAt = [:]; refusedDeleteAt = [:]; sessionToken = token }
    }

    /// The first time this phone meets a Hub with a tree, and has nothing of its own but the Profile and Space it was born with (untouched, and
    /// no pins): it becomes the Hub's first Profile and Space instead of sitting next to them. Open Today tabs and the Archive do not count against
    /// it: they stay, in that Profile and Space.
    private var isPristine: Bool {
        guard store.profiles.count == 1, store.spaces.count == 1, let profile = store.profiles.first, let space = store.spaces.first else { return false }
        return profile.name == TabStore.starterProfileName && TabStore.isStarterSpace(space) && !store.nodes.contains { $0.section != .today }
    }

    /// One attempt: plan what the person changed, make the commands, and bring the tab model to the core's view. If the person edited the tabs
    /// while this was waiting on the core, the view is older than the model: nothing is applied and nothing is checkpointed, and it is `stale`.
    private func attempt(_ core: SyncCore, _ vault: String, outbox: Int) async throws -> Outcome {
        let revision = store.revision
        let checkpoint = store.syncCheckpoint
        let baseline = checkpoint.baseline
        var map = checkpoint.map
        var view = try await core.viewJSON()
        var remote = SyncedTree(view: view, bound: Set(map.toLocal.keys))
        var hub = HubIndex(view: view)
        var projection = store.syncedProjection(map: &map)
        // addresses are kept in the wire's own spelling, so that parsing one is not a change
        projection.tree.restoreWireText(from: [baseline, remote])
        // Profiles and Spaces the Hub removed that are kept here for what the person has in them (until the Hub has them again): what is inside them
        // is the phone's own. It is not planned, and nothing of it is applied, trashed or revived.
        var orphanIDs = checkpoint.orphans.filter { remote.entities[$0] == nil }
        let planLocal = projection.tree.removing(containers: orphanIDs)
        let setAside = Set(projection.tree.entities.keys).subtracting(planLocal.entities.keys)
        let keptToday = todayPagesInKeptSpaces(map: map, baseline: baseline, orphans: orphanIDs)
        let retained = projection.retained.union(setAside).union(keptToday)
        let local = projection.tree
        var failed: String?
        var held = false
        var sent = Set<String>()                  // what the core took commands for, to see afterwards whether its view shows it

        if baseline.isEmpty, isPristine, let hubProfile = remote.children(of: "root").first {
            // the born-with Profile and Space are the Hub's first ones from now on: same tabs, the Hub's names, and nothing of ours is sent
            map.bind(local: store.profiles[0].id, sync: hubProfile.id)
            if let hubSpace = remote.children(of: hubProfile.id).first(where: { $0.kind == .space }) { map.bind(local: store.spaces[0].id, sync: hubSpace.id) }
            // A Profile the Hub has with no Space (its last one was deleted on the desktop) stays with none there: the born-with Space is only a place on this phone to open pages in, never sent until the person makes it theirs
            else { store.markStandIn(store.spaces[0].id) }
        } else {
            let unpinned = todayContainers(map: map, baseline: baseline, orphans: orphanIDs)
            let wireOrigins = Dictionary(origins.map { (map.knownSync(for: $0.key) ?? $0.key.uuidString, $0.value) }, uniquingKeysWith: { first, _ in first })
            let current = now()
            let activeRefused = refusedChanges.filter { current.timeIntervalSince(refusedAt[$0.key] ?? .distantPast) < Self.refusalRetryInterval }
            let activeRefusedDeletes = refusedDeletes.filter { current.timeIntervalSince(refusedDeleteAt[$0] ?? .distantPast) < Self.refusalRetryInterval }
            func makePlan() -> TreePlanner.Plan {
                TreePlanner.plan(local: planLocal, baseline: baseline, remote: remote, positions: Self.positions(view), shareCreated: checkpoint.shareIDs,
                                 unpinned: unpinned, hub: hub, retained: retained, origins: wireOrigins,
                                 refused: activeRefused, refusedDeletes: activeRefusedDeletes)
            }
            var plan = makePlan()
            held = plan.held
            if !plan.exhausted.isEmpty {
                // no room between two keys: spread that parent's children evenly first (SPEC 5), then plan again
                for parent in plan.exhausted {
                    let reindex = try await core.reindexCommands(parent: parent)
                    for ops in reindex["commands"]?.array ?? [] {
                        let made = try await core.command(["actor": ["type": "sync"], "cause": .string(UUID().uuidString), "ops": ops])
                        if made.isOK { queuedThisPass = true; for op in ops.array ?? [] { if let id = op["id"]?.string { sentThisPass.insert(id) } } }
                    }
                }
                view = try await core.viewJSON(); remote = SyncedTree(view: view, bound: Set(map.toLocal.keys)); hub = HubIndex(view: view)
                guard store.revision == revision else { return .stale }
                plan = makePlan()
                held = plan.held
                // what still has no room is left for later; everything else goes on
                if !plan.exhausted.isEmpty { failed = "Some pins could not be put in order on the desktop yet." }
            }
            for command in plan.commands {
                let made = try await core.command(command)
                if made.isOK {
                    queuedThisPass = true
                    for op in command["ops"]?.array ?? [] { if let id = op["id"]?.string { sent.insert(id); sentThisPass.insert(id) } }
                    if let shareID = command["id"]?.string { store.updateSyncCheckpoint { $0.shareIDs.remove(shareID) } }
                } else {
                    failed = failed ?? made["message"]?.string ?? made.errorCode ?? "a change could not be queued"
                }
            }
        }

        // `confirmed` is the agreement with the Hub's own state, without the commands of ours it has not acknowledged (see `SyncCheckpoint.confirmed`).
        var confirmed = checkpoint.confirmed

        view = try await core.viewJSON(); remote = SyncedTree(view: view, bound: Set(map.toLocal.keys)); hub = HubIndex(view: view)
        // (the revision is checked last, with nothing to wait for between it and the apply)
        guard engine.bridgeCore === core, engine.isPaired, store.revision == revision else { return .stale }

        // What the Hub no longer has anywhere the phone shows (gone, in the Trash or Archive, unpinned): deleted here. A page the Hub keeps where
        // the phone shows nothing (inside one of its splits) is not.
        let removed = Set(baseline.entities.keys.filter { id in
            guard remote.entities[id] == nil else { return false }
            switch hub.place(of: id) {
            case .missing, .trashed, .archived, .today: return true
            case .inSplit, .shown: return false
            }
        })
        // What the person deleted here and the Hub still has (the command was refused, or taken and not applied): not brought back meanwhile, and
        // still to send.
        let unconfirmed = Set(baseline.entities.keys.filter { planLocal.entities[$0] == nil && !retained.contains($0) && remote.entities[$0] != nil })
        // What the phone made and has not sent: kept even if what holds it is gone.
        let unsent = Set(local.entities.keys).subtracting(baseline.entities.keys).subtracting(remote.entities.keys)

        // The Hub's tree with what the person changed here and the view does not show put back, field by field, and what the two now agree on.
        var target = remote
        var agreedByID: [String: SyncedEntity] = [:]
        for (id, theirs) in remote.entities {
            guard let mine = local.entities[id], let base = baseline.entities[id] else { agreedByID[id] = theirs; continue }
            if setAside.contains(id) { target.remove(id); agreedByID[id] = base; continue }      // it lives in something kept only here: left where it is
            let merged = SyncedEntity.merge(base: base, mine: mine, theirs: theirs)
            target.entities[id] = merged.applied
            agreedByID[id] = merged.agreed
        }
        // A command the core accepted and the view does not show (a full Hub state accepts a command and drops what it cannot hold): sent again it
        // would only be dropped again, and every pass would queue it and ask for a sync. It is left alone until the node changes, or a while passes.
        func reflected(_ id: String) -> Bool {
            guard let mine = planLocal.entities[id] else { return false }
            if let theirs = remote.entities[id] {
                if let base = baseline.entities[id] { return !SyncedEntity.merge(base: base, mine: mine, theirs: theirs).held }
                return theirs.sameShown(as: mine)
            }
            return hub.entries[id] != nil && hub.place(of: id) == .inSplit         // kept by the Hub inside one of its splits, where the phone shows nothing
        }
        for id in sent {
            guard planLocal.entities[id] != nil else {
                if unconfirmed.contains(id) { refusedDeletes.insert(id); refusedDeleteAt[id] = now() }
                continue
            }
            if reflected(id) { refusedChanges[id] = nil; refusedAt[id] = nil } else { refusedChanges[id] = planLocal.entities[id]; refusedAt[id] = now() }
        }
        // a refusal ends when the node changes, or when the Hub shows what the person wants after all (the desktop made room, or did it itself)
        for id in Array(refusedChanges.keys) where planLocal.entities[id] != refusedChanges[id] || reflected(id) { refusedChanges[id] = nil; refusedAt[id] = nil }
        refusedDeletes = refusedDeletes.filter { unconfirmed.contains($0) }
        refusedDeleteAt = refusedDeleteAt.filter { refusedDeletes.contains($0.key) }
        if (!refusedChanges.isEmpty || !refusedDeletes.isEmpty), failed == nil {
            failed = "Your desktop did not take some changes (its tab storage may be full). They are kept on this phone."
        }

        store.applySyncedTree(target, map: &map, vault: vault, removed: removed, suppress: unconfirmed, adopt: unsent, orphans: Set(orphanIDs),
                              captureCutoff: HubIndex.snapshotCutoff(view: view))
        var after = store.syncedProjection(map: &map)
        after.tree.restoreWireText(from: [baseline, remote])
        // Profiles and Spaces the Hub removed and the phone kept (for the pages and pins in them)
        orphanIDs = Set(removed.filter { id in after.tree.entities[id].map { $0.kind == .profile || $0.kind == .space } ?? false })
            .union(orphanIDs.filter { after.tree.entities[$0] != nil })
        // What the phone and the Hub agree on is what the core shows AND this tab model has. A field the person changed and the core does not show
        // keeps its old agreed value, so the difference is still there to send; a page in a split, one deleted here, and what lives in something kept
        // only here keep their old agreement (the Hub's values are applied when they are back in the tree).
        var agreed: [String: SyncedEntity] = [:]
        for (id, entity) in agreedByID {
            guard after.tree.entities[id] != nil || after.retained.contains(id) || unconfirmed.contains(id) else { continue }
            if after.retained.contains(id) || unconfirmed.contains(id) { agreed[id] = baseline.entities[id] ?? entity } else { agreed[id] = entity }
        }
        // a Profile or Space the Hub removed and the phone keeps keeps its old entry, so that if the desktop restores it, what the desktop changed
        // since is the desktop's and not overwritten by the phone's old copy
        for id in orphanIDs { if let old = baseline.entities[id] ?? checkpoint.baseline.entities[id], after.tree.entities[id] != nil { agreed[id] = old } }
        var agreedTree = SyncedTree()
        var added = Set<String>()
        for (_, ids) in after.tree.order.sorted(by: { $0.key < $1.key }) {
            for id in ids { if let entity = agreed[id], added.insert(id).inserted { agreedTree.add(entity) } }
        }
        for (id, entity) in agreed.sorted(by: { $0.key < $1.key }) where added.insert(id).inserted { agreedTree.add(entity) }
        // The model, the id map and the agreement change together, with no suspension between: any file written from here on holds all three.
        // A pass that started with the core's outbox empty began with the view being the Hub's own state, so what is agreed at its end is confirmed too,
        // except what this pass's own commands touched (in any attempt): those keep what was agreed before them (nothing for a create), because the Hub
        // has not acknowledged them and the view already shows them.
        if outbox == 0 {
            var kept = agreed
            for id in sentThisPass { kept[id] = checkpoint.baseline.entities[id] }
            var tree = SyncedTree(); var seen = Set<String>()
            for (_, ids) in after.tree.order.sorted(by: { $0.key < $1.key }) {
                for id in ids where !sentThisPass.contains(id) { if let entity = kept[id], seen.insert(id).inserted { tree.add(entity) } }
            }
            for (id, entity) in kept.sorted(by: { $0.key < $1.key }) where seen.insert(id).inserted { tree.add(entity) }
            confirmed = tree
        }
        let stillOnPhone = Set(store.nodes.map { $0.id.uuidString })
        let orphansNow = orphanIDs
        store.updateSyncCheckpoint { checkpoint in
            checkpoint.map = map
            checkpoint.baseline = agreedTree
            checkpoint.vault = vault
            checkpoint.orphans = orphansNow
            checkpoint.shareIDs = checkpoint.shareIDs.filter { stillOnPhone.contains($0) && hub.entries[$0] == nil }       // gone from here, or the core has it: no longer waiting
            checkpoint.confirmed = confirmed
        }
        if failed == nil { origins.removeAll() }
        let saved = persist?() ?? true
        lastError = failed ?? (saved ? nil : "Your tabs could not be saved on this phone.")
        // Something could not be placed because what holds it was gone; the Hub's tree has now moved it up to what is left: send it.
        if held, heldRetries < 3 { heldRetries += 1; rerun = true } else if !held { heldRetries = 0 }
        return .finished
    }

    /// Pins the Hub knows that this phone has as Today tabs in a Space kept only here (the person moved them there and unpinned them): they are the
    /// phone's own now, and the Hub keeps them where they are.
    private func todayPagesInKeptSpaces(map: SyncIDMap, baseline: SyncedTree, orphans: Set<String>) -> Set<String> {
        var result = Set<String>()
        for node in store.nodes where node.section == .today && node.kind == .page {
            guard let id = map.knownSync(for: node.id), baseline.entities[id] != nil, let space = node.spaceID, let spaceSync = map.knownSync(for: space), orphans.contains(spaceSync) else { continue }
            result.insert(id)
        }
        return result
    }

    /// Pages this phone has as Today tabs that the Hub knows as pins (the person unpinned them): where each belongs on the Hub.
    private func todayContainers(map: SyncIDMap, baseline: SyncedTree, orphans: Set<String>) -> [String: String] {
        var result: [String: String] = [:]
        for node in store.nodes where node.section == .today && node.kind == .page {
            guard let id = map.knownSync(for: node.id), baseline.entities[id] != nil, let space = node.spaceID, let spaceSync = map.knownSync(for: space), !orphans.contains(spaceSync) else { continue }
            result[id] = "today:\(spaceSync)"
        }
        return result
    }

    private static func positions(_ view: JSON) -> [String: String] {
        var result: [String: String] = [:]
        for node in view["state"]?["nodes"]?.array ?? [] { if let id = node["id"]?.string, let pos = node["pos"]?.string { result[id] = pos } }
        return result
    }
}
