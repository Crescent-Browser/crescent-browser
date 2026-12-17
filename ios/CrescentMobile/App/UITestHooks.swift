import CrescentCore
import CryptoKit
import Foundation
import Observation
import Security

/// Launch arguments that only exist in Debug builds, so UI tests start from a
/// known state. A Release build has none of this.
enum UITestHooks {
    #if DEBUG
    private static let arguments = ProcessInfo.processInfo.arguments

    static var cardReview: Bool { arguments.contains("-uitest-tab-card-actions") }
    static var addressReview: Bool { arguments.contains("-uitest-address-review") }

    static var countsSuggestions: Bool { arguments.contains("-uitest-count-suggestions") }
    @MainActor static let suggestionRequests = SuggestionRequests()

    static var suggestionClient: SuggestionClient? {
        guard arguments.contains(where: { $0.hasPrefix("-uitest-") }) ||
                ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil else { return nil }
        return SuggestionClient(transport: { request in
            if countsSuggestions { await MainActor.run { suggestionRequests.count += 1 } }
            let items = URLComponents(url: request.url!, resolvingAgainstBaseURL: false)?.queryItems
            let query = items?.first { ["q", "query"].contains($0.name) }?.value ?? ""
            let suggestions = query == "maps" ? ["maps routes", "maps offline"] : []
            return try JSONSerialization.data(withJSONObject: [query, suggestions])
        })
    }

    /// `-uitest-reset`: start with an empty container.
    static var reset: Bool { arguments.contains("-uitest-reset") }

    /// How long a toast stays: longer under UI tests, so a slow Simulator can still read it.
    static var toastSeconds: Double { reset ? 6 : 2.2 }

    /// `-uitest-seed N`: open N pages from the test server in the first Space.
    static var seedCount: Int {
        guard let index = arguments.firstIndex(of: "-uitest-seed"), arguments.indices.contains(index + 1) else { return 0 }
        return Int(arguments[index + 1]) ?? 0
    }

    static var base: String {
        guard let index = arguments.firstIndex(of: "-uitest-base"), arguments.indices.contains(index + 1) else { return "http://127.0.0.1:8765" }
        return arguments[index + 1]
    }

    /// `-uitest-store-demo`: a populated Studio/Personal/Work setup for App Store screenshots.
    static var storeDemo: Bool { arguments.contains("-uitest-store-demo") }

    /// `-uitest-short-actions`: the card of a row's actions is no taller than 150 pt, so it has to scroll to its last choice (as it does where the screen leaves it little room).
    static var shortActions: Bool { arguments.contains("-uitest-short-actions") }

    /// `-uitest-spaces-tip-due`: the Spaces tip is due (as if the person had gone the long way twice).
    static var spacesTipDue: Bool { arguments.contains("-uitest-spaces-tip-due") }

    /// `-uitest-many-spaces` (with the store demo): a dozen more Spaces, for lists that must scroll.
    static var manySpaces: Bool { arguments.contains("-uitest-many-spaces") }

    /// `-uitest-snooze-demo` (with the store demo): one pin snoozed for three hours and one already due, for the snooze screens.
    static var snoozeDemo: Bool { arguments.contains("-uitest-snooze-demo") }

    /// `-uitest-all-snoozed-demo` (with the store demo and the snooze demo): a pin in Studio's Reading list snoozed for a day and one in the Work Profile's Projects for two
    /// days, so the list of everything snoozed has pins in two Profiles, one in a folder.
    static var allSnoozedDemo: Bool { arguments.contains("-uitest-all-snoozed-demo") }

    /// `-uitest-wait-for-lists`: pages wait for the blocking lists as long as it takes (the real lists compile in seconds the first time), so a test that looks at what
    /// is blocked does not race the 2-second cap.
    static var waitForBlockLists: Bool { arguments.contains("-uitest-wait-for-lists") }

    /// `-uitest-pin-folders` (with the store demo): a subfolder in Studio's Reading list and folders in Weekend and Projects, for Pin to.
    static var pinFolders: Bool { arguments.contains("-uitest-pin-folders") }

    /// `-uitest-open-folders`: every folder is open on every launch (folders start closed: a test that looks inside one asks for it).
    static var openFolders: Bool { arguments.contains("-uitest-open-folders") }

    /// `-uitest-search-demo` (with the store demo): a dozen folders, one inside another, and some pins loose in Studio, for the Space's search box. The addresses are on example
    /// domains (nothing is loaded), with names that differ from the titles, so a search by address has something to find.
    static var searchDemo: Bool { arguments.contains("-uitest-search-demo") }

    /// `-uitest-snapshot-demo` (with the store demo): a Snapshot tab in Studio, "The quiet return of RSS", with a link, a `#` link and a picture.
    static var snapshotDemo: Bool { arguments.contains("-uitest-snapshot-demo") }

    /// `-uitest-snapshot-missing` (with the snapshot demo): the demo Snapshot's file is not on the phone.
    static var snapshotMissing: Bool { arguments.contains("-uitest-snapshot-missing") }

    /// `-uitest-publish-snapshots`: the phone publishes the snapshots it takes (off in every shipped build: `SnapshotPublishing`).
    static var publishSnapshots: Bool { arguments.contains("-uitest-publish-snapshots") }

    /// `-uitest-snapshot-from-hub <scenario>` (with the store demo): a Snapshot tab "From your computer" whose copy this phone does not have, and a stand-in computer that
    /// behaves as the scenario says: `ok` (arrives with progress), `later` (cannot be reached for a few seconds, then can), `offline`, `cellular`, `denied` (Local
    /// Network off), `notfound` (the computer is not there), `busy`, `slow`, `arriving`, `gone`, `damaged`, `revoked`, `update`.
    static var snapshotFromHub: String? {
        guard let index = arguments.firstIndex(of: "-uitest-snapshot-from-hub"), arguments.indices.contains(index + 1) else { return nil }
        return arguments[index + 1]
    }

    /// `-uitest-lock-private`: Locked Private Browsing is on, and its offer already shown (a UI test of the lock itself starts here).
    static var lockPrivate: Bool { arguments.contains("-uitest-lock-private") }

    /// `-uitest-lock-auth <answers>`: this simulator has no passcode, so the questions the lock asks are answered as the test says: `pass`, `fail` or `cancel`, comma
    /// separated (each question takes the next answer, the last one repeats). `-uitest-lock-method <faceid|touchid|passcode|none>` is what the phone can ask with
    /// (Face ID if not said).
    @MainActor static var authenticator: DeviceOwnerAuthenticating? {
        // `-uitest-real-auth`: the phone's own LocalAuthentication (the Simulator's Face ID, matched by hand), for the one check that the real thing answers.
        guard arguments.contains(where: { $0.hasPrefix("-uitest-") }), !arguments.contains("-uitest-real-auth") else { return nil }
        func value(_ key: String) -> String? {
            guard let at = arguments.firstIndex(of: key), arguments.indices.contains(at + 1) else { return nil }
            return arguments[at + 1]
        }
        // (a UI test that says nothing of the lock runs on a phone with no passcode, whatever this simulator has: the lock is not offered and the other tests stay as they were)
        let wantsLock = ["-uitest-lock-auth", "-uitest-lock-method", "-uitest-lock-private"].contains(where: arguments.contains)
        let method: UnlockMethod = switch value("-uitest-lock-method") {
        case "touchid": .touchID
        case "passcode": .passcode
        case "none": .none
        default: wantsLock ? .faceID : .none
        }
        return ScriptedAuthenticator(method: method, answers: (value("-uitest-lock-auth") ?? "pass").split(separator: ",").map(String.init))
    }

    /// `-accounts-origin <url>`: the dev or local accounts service instead of production (only those two, see `AccountRules.origin`).
    /// Outside tests a Debug build remembers it, so the phone stays on that service when it is next opened from the Home Screen or the app
    /// switcher, which pass no arguments; `-accounts-origin https://accounts.crescentbrowser.com` goes back to production.
    static var accountsOrigin: URL? {
        // Not "accounts-origin": a "-name value" launch argument is also read as that user default, and would shadow the remembered one.
        let key = "debugRememberedAccountsOrigin"
        let defaults = UserDefaults.standard
        guard let index = arguments.firstIndex(of: "-accounts-origin"), arguments.indices.contains(index + 1) else {
            return defaults.string(forKey: key).flatMap(AccountRules.origin)
        }
        let origin = AccountRules.origin(arguments[index + 1])
        let isTest = arguments.contains { $0.hasPrefix("-uitest-") } || ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil
        if !isTest {
            if let origin, origin != AccountRules.productionOrigin { defaults.set(origin.absoluteString, forKey: key) } else { defaults.removeObject(forKey: key) }
        }
        return origin
    }

    /// `-uitest-sync-scenario <name>`: a signed-in phone on its account's Hub (`hub`), the same one signed out (`hub-signed-out`), one its computer removed while signed in
    /// (`removed`: it is signed out, as the app does), or one paired without an account (`legacy`). `cloud-<state>` is a phone whose account keeps its library
    /// on Crescent Cloud, in that state (`cloud-end-<phase>`: with its plan ending). `hub-end-<phase>`, `hub-seeking` and `hub-moved` are a phone whose library
    /// is, or was, on a computer. No network is touched: the account is a stand-in.
    static var syncScenario: String? {
        guard let index = arguments.firstIndex(of: "-uitest-sync-scenario"), arguments.indices.contains(index + 1) else { return nil }
        return arguments[index + 1]
    }

    /// The `user.planEnd` of a scenario with a plan that ends, as the accounts service sends it.
    static func planEndJSON(_ scenario: String) -> String? {
        let studio = #"{"id":"1","name":"Studio Mac"}"#
        // (15 January 2027)
        let ends = "1800000000000"
        switch scenario {
        case "cloud-end-planned": return #"{"phase":"planned","endsAt":\#(ends),"target":\#(studio)}"#
        case "cloud-end-no-target": return #"{"phase":"planned","endsAt":\#(ends),"target":null}"#
        case "cloud-end-moving": return #"{"phase":"planned","endsAt":\#(ends),"target":\#(studio),"moving":true}"#
        case "cloud-end-short":
            return #"{"phase":"planned","endsAt":\#(ends),"target":\#(studio),"problem":{"reason":"insufficient_space","computer":"Studio Mac"}}"#
        case "cloud-end-ended": return #"{"phase":"ended","endsAt":\#(ends),"target":\#(studio)}"#
        case "cloud-end-deleted": return #"{"phase":"deleted"}"#
        case "hub-end-moved", "hub-seeking": return #"{"phase":"moved","movedTo":\#(studio)}"#
        case "hub-end-returning": return #"{"phase":"returning","movedTo":\#(studio)}"#
        default: return nil
        }
    }

    /// UI and unit tests start in the browser, not in onboarding; `-uitest-onboarding` is the test that wants it.
    static var skipsOnboarding: Bool {
        if arguments.contains("-uitest-onboarding") { return false }
        return arguments.contains { $0.hasPrefix("-uitest-") } || ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil
    }

    /// `-uitest-layout-badge`: a small readout on the browser (size, size classes, safe areas, hinge) so a screenshot says which layout it shows.
    static var layoutBadge: Bool { arguments.contains("-uitest-layout-badge") }

    /// `-uitest-orientation <portrait|landscapeLeft|landscapeRight>`: the window asks for this orientation once it is up (the layout audit; XCUIDevice.orientation does
    /// not turn the iPhone Duo).
    static var forcedOrientation: String? {
        guard let index = arguments.firstIndex(of: "-uitest-orientation"), arguments.indices.contains(index + 1) else { return nil }
        return arguments[index + 1]
    }

    /// `-uitest-split`: join the first two seeded tabs into a split (iPad layout).
    static var splitFirstTwo: Bool { arguments.contains("-uitest-split") }

    /// `-uitest-stub-crx <file>`: serve this CRX as the Web Store's answer for its ID.
    static var stubCRX: URL? {
        guard let index = arguments.firstIndex(of: "-uitest-stub-crx"), arguments.indices.contains(index + 1) else { return nil }
        return URL(fileURLWithPath: arguments[index + 1])
    }

    /// Wipes the shared container before anything reads it.
    static func prepare() {
        guard reset else { return }
        let fm = FileManager.default
        let root = AppGroup.containerURL
        for name in ["state", "tab-state", "outbox", "ContentBlocking"] {
            try? fm.removeItem(at: root.appendingPathComponent(name))
        }
        for location in DownloadCenter.standardLocations + SnapshotStore.standardLocations { try? fm.removeItem(at: location) }     // no downloads from an earlier run
        try? fm.removeItem(at: PrivateTabsFile.standard.url)          // no private tabs from an earlier run
        // A phone that never paired: no sync database, no device key, no seal key.
        for configuration in FreshInstall.syncConfigurations {
            for suffix in ["", "-wal", "-shm", ".lock"] { try? fm.removeItem(atPath: configuration.directory.appendingPathComponent("core.sqlite").path + suffix) }
            DeviceKeyStore(service: configuration.keyService, allowSecureEnclave: configuration.allowSecureEnclave).delete()
            SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: configuration.sealService, kSecAttrAccount: "store-seal-key"] as CFDictionary)
        }
        AccountStore.deleteAll()          // signed out
        if let domain = Bundle.main.bundleIdentifier { UserDefaults.standard.removePersistentDomain(forName: domain) }
        UserDefaults(suiteName: AppGroup.identifier)?.removePersistentDomain(forName: AppGroup.identifier)
    }

    @MainActor
    static func seed(_ store: TabStore) {
        defer {
            if openFolders { for node in store.nodes where node.kind == .folder { store.setFolderOpen(node.id, true) } }
        }
        // the stand-in computer is there on every launch (a relaunch finds the same file), the tab only on the first
        if let scenario = snapshotFromHub { hubSnapshot = ScriptedHubWorld.make(scenario) }
        if storeDemo { seedStoreDemo(store); return }
        guard seedCount > 0, store.nodes.isEmpty, let space = store.spaces.first else { return }
        for n in 0..<seedCount {
            store.addTab(url: URL(string: "\(base)/page/\(n + 1)"), title: "Page \(n + 1)", in: space.id)
        }
        if splitFirstTwo {
            // Newest first: the last two seeded tabs sit at the top of Today.
            let top = store.today(in: space.id).prefix(2).map(\.id)
            if top.count == 2 { store.makeSplit(Array(top)) }
        }
    }

    @MainActor
    private static func seedStoreDemo(_ store: TabStore) {
        guard store.nodes.isEmpty, let home = store.spaces.first else { return }
        func demo(_ slug: String) -> URL { URL(string: "\(base)/demo/\(slug)")! }
        store.renameProfile(home.profileID, to: "Personal")
        store.updateSpace(home.id, name: "Studio", themeID: "ultraviolet", symbol: "paintbrush.fill")
        store.addPin(url: demo("design-notes"), title: "Notes on a calmer interface", in: home.id)
        store.addPin(url: demo("slow-reading"), title: "The case for slow reading", in: home.id)
        if let folder = store.createFolder(named: "Reading list", in: home.id) {
            store.addPin(url: demo("field-guide"), title: "A field guide to small birds", in: home.id, parentID: folder.id)
            store.addPin(url: demo("pasta"), title: "Brown butter and sage, no hurry", in: home.id, parentID: folder.id)
        }
        store.addTab(url: demo("trail-map"), title: "A weekend on the coast path", in: home.id)
        store.addTab(url: demo("pasta"), title: "Brown butter and sage, no hurry", in: home.id)
        store.addSpace(named: "Weekend", in: home.profileID, themeID: "solar-flare", symbol: "sun.max.fill")
        let work = store.addProfile(named: "Work")
        if let space = store.spaces(in: work.id).first {
            store.updateSpace(space.id, name: cardReview ? "Weekend" : "Projects", themeID: "tidepool", symbol: "briefcase.fill")
        }
        if cardReview {
            store.addPrivateTab(url: demo("field-guide"), title: "Private test page", profileID: home.profileID)
        }
        if splitFirstTwo {
            let top = store.today(in: home.id).prefix(2).map(\.id)
            if top.count == 2 { store.makeSplit(Array(top)) }
        }
        if manySpaces {
            let emoji = ["📚", "🎨", "🎵", "🧪", "☕️", "🌿", "✈️", "🎮", "💰", "🛒", "🎓", "⚡️"]
            for (n, symbol) in emoji.enumerated() { store.addSpace(named: "Space \(n + 1)", in: home.profileID, symbol: symbol) }
        }
        if pinFolders {
            if let reading = store.pinned(in: home.id).first(where: { $0.kind == .folder }) {
                store.createFolder(named: "Birds", in: home.id, parentID: reading.id)
            }
            if let weekend = store.spaces.first(where: { $0.name == "Weekend" }) {
                store.createFolder(named: "Trips", in: weekend.id)
                for n in 1...10 { store.createFolder(named: "Trip \(n)", in: weekend.id) }     // more folders than the list shows
            }
            if let projects = store.spaces.first(where: { $0.name == "Projects" }) { store.createFolder(named: "Clients", in: projects.id) }
        }
        if searchDemo { seedSearchDemo(store, in: home.id) }
        if snapshotDemo { seedSnapshotDemo(store, in: home.id) }
        hubSnapshot?.addTab(to: store, in: home.id)
        if snoozeDemo {
            let pins = store.pinned(in: home.id).filter(\.isPage)
            if let first = pins.first { store.setSnooze(first.id, until: Date().addingTimeInterval(3 * 3600 + 60)) }
            if pins.count > 1 { store.setSnooze(pins[1].id, until: Date().addingTimeInterval(-600)) }     // already due
        }
        if allSnoozedDemo {
            if let guide = store.nodes.first(where: { $0.isPage && $0.section == .pinned && $0.title == "A field guide to small birds" }) {
                store.setSnooze(guide.id, until: Date().addingTimeInterval(26 * 3600))
            }
            if let projects = store.spaces.first(where: { $0.name == "Projects" }),
               let pin = store.addPin(url: demo("trail-map"), title: "Quarterly planning notes", in: projects.id) {
                store.setSnooze(pin.id, until: Date().addingTimeInterval(2 * 86_400 + 600))
            }
        }
    }
    /// The folders and pins of `searchDemo`: made up, none of them anyone's.
    @MainActor
    private static func seedSearchDemo(_ store: TabStore, in spaceID: UUID) {
        func link(_ host: String, _ path: String) -> URL { URL(string: "https://\(host).example.com/\(path)")! }
        store.addPin(url: link("garden", "beds/raised-planters"), title: "Raised planters, a plan", in: spaceID)
        let folders: [(String, [(String, URL)])] = [
            ("Recipes", [("Brown butter gnocchi", link("cooking", "recipes/gnocchi")), ("Café au lait cake", link("bakery", "cakes/cafe-au-lait")),
                         ("Sourdough starter notes", link("bakery", "bread/starter"))]),
            ("Travel", [("Lisbon in three days", link("travel", "lisbon/itinerary")), ("Night trains across Europe", link("rail", "routes/night"))]),
            ("Design", [("Type scales that breathe", link("type", "scales")), ("Colour systems", link("colour", "systems"))]),
            ("Garden", [("Companion planting chart", link("garden", "beds/companions")), ("Seed library", link("garden", "seeds"))]),
            ("Music", [("A short history of jazz", link("music", "jazz/history")), ("Practice log", link("music", "practice"))]),
            ("Money", [("Budget sheet template", link("money", "sheets/budget")), ("Tax calendar", link("money", "calendar"))]),
            ("Fitness", [("Couch to 10k", link("run", "plans/10k")), ("Mobility routine", link("run", "mobility"))]),
            ("Home", [("Paint colours for a north room", link("home", "paint/north")), ("Bookshelf build", link("home", "build/bookshelf"))]),
            ("Work notes", [("Quarterly planning template", link("notes", "planning")), ("Meeting agenda", link("notes", "agenda"))]),
            ("Films", [("Ten slow films", link("films", "lists/slow")), ("Festival schedule", link("films", "festival"))]),
        ]
        for (name, pins) in folders {
            guard let folder = store.createFolder(named: name, in: spaceID) else { continue }
            for (title, url) in pins { store.addPin(url: url, title: title, in: spaceID, parentID: folder.id) }
            if name == "Travel", let coast = store.createFolder(named: "Coast path", in: spaceID, parentID: folder.id) {
                store.addPin(url: link("trails", "coast/path"), title: "A weekend on the coast", in: spaceID, parentID: coast.id)
                store.addPin(url: link("trails", "coast/tides"), title: "Tide tables", in: spaceID, parentID: coast.id)
            }
        }
    }

    /// A Snapshot tab with a real copy: the shared writer's output for a short article with a link, a `#` link and a picture.
    @MainActor
    private static func seedSnapshotDemo(_ store: TabStore, in spaceID: UUID) {
        let url = URL(string: "\(base)/demo/slow-reading")!
        var pixels = Data(count: 120 * 80 * 4)
        pixels.withUnsafeMutableBytes { raw in
            let p = raw.bindMemory(to: UInt8.self)
            for y in 0..<80 { for x in 0..<120 {
                let i = (y * 120 + x) * 4
                p[i] = UInt8(80 + x); p[i + 1] = UInt8(60 + y); p[i + 2] = 210; p[i + 3] = 255
            } }
        }
        let filler = (1...12).map { #"{"t":"p","c":["Paragraph \#($0): the copy goes on for a while, so the page has something to scroll."]}"# }.joined(separator: ",")
        let json = """
        {"v":1,"mode":"page","url":"\(url.absoluteString)","title":"The quiet return of RSS","site":"127.0.0.1","byline":"Sam Lee","published":"2026-11-20",
         "capturedAt":\(Int64(Date().timeIntervalSince1970 * 1000)),"blocks":[
         {"t":"p","c":["Feeds never went away. ",{"t":"a","href":"https://example.com/feeds","c":["A new wave"]}," of readers is bringing them back."]},
         {"t":"p","c":[{"t":"a","href":"#end","c":["Jump to the end"]}]},
         {"t":"figure","c":[{"t":"img","src":"i1","alt":"A feed reader"},{"t":"figcaption","c":["The reader in 2026"]}]},
         \(filler),
         {"t":"p","id":"end","c":["The end of the copy."]}]}
        """
        guard let written = try? SnapshotCore.write(extract: Data(json.utf8), images: [SnapshotImage(id: "i1", kind: .graphic, width: 120, height: 80, rgba: pixels)]) else { return }
        let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: written.bytes, site: "127.0.0.1")
        if !snapshotMissing { try? SnapshotStore().write(written.html, id: capture.id) }
        store.addSnapshot(of: nil, url: url, title: "The quiet return of RSS", capture: capture, in: spaceID)
    }

    /// The stand-in computer of `-uitest-snapshot-from-hub` (set while seeding, handed to the engine by the environment).
    @MainActor static var hubSnapshot: ScriptedHubWorld?

    /// The account of a sync scenario: a stand-in service that knows one session (`ana@example.com`), so nothing here reaches the network.
    @MainActor static func scenarioAccount(origin: URL) -> AccountModel? {
        guard let scenario = syncScenario else { return nil }
        return AccountModel(origin: origin, transport: ScenarioAccountTransport(scenario: scenario), store: AccountStore(origin: origin))
    }

    /// Puts the engine where the scenario says (the phone has no real Hub here).
    @MainActor static func applySyncScenario(_ environment: AppEnvironment) {
        guard let scenario = syncScenario else { return }
        // (after the fresh-install clean-up, which would have taken the session out of the Keychain)
        let store = AccountStore(origin: environment.account.origin)
        let planEnd = planEndJSON(scenario).flatMap { PlanEnd(try? JSONSerialization.jsonObject(with: Data($0.utf8))) }
        if scenario.hasPrefix("cloud-") {
            store.save(.init(token: "uitest-session", account: AccountInfo(name: "Ana Silva", email: "ana@example.com", plan: .cloud, id: "uitest-ana",
                                                                          planEnd: planEnd)))
        } else if ["hub", "removed", "hub-end-moved", "hub-end-returning", "hub-seeking", "hub-moved"].contains(scenario) {
            store.save(.init(token: "uitest-session", account: AccountInfo(name: "Ana Silva", email: "ana@example.com", planEnd: planEnd)))
        } else { store.delete() }
        environment.account.load()
        let ana = HostedOwner(account: "uitest-ana", realm: .production)
        func onCloud(_ owner: HostedOwner = ana, state: SyncEngine.State = .paired, moved: SyncEngine.MovedBy? = nil, problem: SyncEngine.CloudProblem? = nil) {
            environment.sync.forceForUITest(cloud: owner, state: state, moved: moved, problem: problem)
        }
        switch scenario {
        case "hub": environment.sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        case "hub-signed-out": environment.sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        case "removed": environment.sync.forceForUITest(state: .revoked, hubAccount: nil)
        case "legacy": environment.sync.forceForUITest(state: .paired, hubAccount: nil)
        // what only the sync service could bring about is set on the screen
        case "cloud-joining": environment.cloudJoin.forceForUITest(.joining)
        case "cloud-unverified": environment.cloudJoin.forceForUITest(.unverified)
        case "cloud-device-limit": environment.cloudJoin.forceForUITest(.deviceLimit)
        case "cloud-synced": onCloud()
        case "cloud-offline": onCloud(problem: .offline)
        case "cloud-plan-ended": onCloud(problem: .planEnded)
        case "cloud-storage-full": onCloud(problem: .storageFull)
        case "cloud-moving": onCloud(problem: .moving)
        case "cloud-moved": onCloud(moved: .service)
        case "cloud-removed": onCloud(state: .revoked)
        case "cloud-other-account": onCloud(HostedOwner(account: "uitest-bo", realm: .production))
        case "cloud-held":
            environment.sync.forceForUITest(state: .paired, hubAccount: nil)
            environment.sync.forceForUITest(hold: .init(account: "ana@example.com", onCloud: true))
        case "cloud-end-planned", "cloud-end-no-target", "cloud-end-moving", "cloud-end-short", "cloud-end-deleted": onCloud()
        case "cloud-end-ended": onCloud(problem: .planEnded)
        case "hub-end-moved", "hub-end-returning": environment.sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        case "hub-seeking":
            environment.sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
            environment.sync.forceForUITest(seeking: true)
        case "hub-moved":
            environment.sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
            environment.sync.forceForUITest(cloud: nil, state: .paired, moved: .service)
        default: break          // (cloud-waiting, -expired, -closed, -busy, -unreachable: the stand-in service says so)
        }
    }

    #else
    @MainActor static func scenarioAccount(origin: URL) -> AccountModel? { nil }
    @MainActor static func applySyncScenario(_ environment: AppEnvironment) {}
    static var suggestionClient: SuggestionClient? { nil }
    static var toastSeconds: Double { 2.2 }
    static var accountsOrigin: URL? { nil }
    static var skipsOnboarding: Bool { false }
    static var shortActions: Bool { false }
    static var stubCRX: URL? { nil }
    static var lockPrivate: Bool { false }
    static var layoutBadge: Bool { false }
    static var forcedOrientation: String? { nil }
    static var waitForBlockLists: Bool { false }
    static var openFolders: Bool { false }
    @MainActor static var authenticator: DeviceOwnerAuthenticating? { nil }
    static func prepare() {}
    @MainActor static func seed(_ store: TabStore) {}
    #endif
}

#if DEBUG
@Observable
@MainActor
final class SuggestionRequests {
    var count = 0
}
#endif

#if DEBUG
/// The lock's questions answered as a UI test says (DEBUG only): see `UITestHooks.authenticator`.
@MainActor
final class ScriptedAuthenticator: DeviceOwnerAuthenticating {
    let method: UnlockMethod
    private var answers: [String]

    init(method: UnlockMethod, answers: [String]) {
        self.method = method
        self.answers = answers.isEmpty ? ["pass"] : answers
    }

    func authenticate(reason: String) async -> UnlockOutcome {
        let answer = answers.count > 1 ? answers.removeFirst() : answers[0]
        try? await Task.sleep(for: .milliseconds(150))          // (the system's sheet takes a moment)
        switch answer {
        case "fail": return .failed
        case "cancel": return .cancelled
        default: return method == .none ? .unavailable : .unlocked
        }
    }
}

/// A computer that is not there, or is, as a UI test says (DEBUG only): what `-uitest-snapshot-from-hub` puts behind a Snapshot tab whose copy this phone lacks.
@MainActor
final class ScriptedHubWorld: SnapshotWorld {
    let scenario: String
    private let started = Date()
    private let sealed: SealedFile
    private let vault = "AAAAAAAAAAAAAAAAAAAAAA"
    var syncState: SyncEngine.State { scenario == "revoked" ? .revoked : scenario == "update" ? .needsUpdate : .paired }
    var lastReached: Date? { Date().addingTimeInterval(-7 * 60) }
    var network: NetworkKind { scenario == "offline" ? .offline : scenario == "cellular" ? .cellularOnly : .local }
    var networkEpoch = 0
    func hashesNamedByTree() async -> Set<String>? { nil }
    var vaultID: String? { scenario.hasPrefix("upload") ? "AAAAAAAAAAAAAAAAAAAAAA" : nil }
    func localNetworkAccess() async -> LocalNetworkAccess { scenario == "denied" ? .denied : .granted }

    private let reference: SnapshotCapture.Remote
    private let url: URL

    private init(scenario: String, sealed: SealedFile, url: URL) {
        self.scenario = scenario; self.sealed = sealed; self.url = url
        reference = SnapshotCapture.Remote(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, vault: "AAAAAAAAAAAAAAAAAAAAAA", capturedAtMS: 0, onHub: true)
    }

    /// Where the one copy this stand-in computer keeps is saved, so that a relaunch finds the same file (its key is in the tab).
    private static var keptFile: URL {
        let support = (try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true)) ?? FileManager.default.temporaryDirectory
        return support.appendingPathComponent("uitest-hub-copy.json")
    }

    /// The stand-in computer, with the sealed copy of a short article (the shared writer's output, sealed as the Hub would keep it).
    static func make(_ scenario: String) -> ScriptedHubWorld? {
        let url = URL(string: "\(UITestHooks.base)/demo/slow-reading")!
        if let data = try? Data(contentsOf: keptFile), let json = try? JSON(parsing: data), let key = json["key"]?.string, let hash = json["hash"]?.string,
           let sealed = json["sealed"]?.string.flatMap({ Data(base64Encoded: $0) }) {
            return ScriptedHubWorld(scenario: scenario, sealed: SealedFile(sealed: sealed, hash: hash, bytes: sealed.count, key: key), url: url)
        }
        let filler = (1...30).map { #"{"t":"p","c":["Paragraph \#($0): a copy that came from the computer, with enough text to need scrolling."]}"# }.joined(separator: ",")
        let json = """
        {"v":1,"mode":"reader","url":"\(url.absoluteString)","title":"From your computer","site":"The Daily Example","byline":"Ana Silva","published":"2026-11-21",
         "capturedAt":\(Int64(Date().timeIntervalSince1970 * 1000)),"blocks":[{"t":"p","c":["This copy was taken on another device and fetched from your computer."]},\(filler)]}
        """
        guard let written = try? SnapshotCore.write(extract: Data(json.utf8), images: []),
              let sealed = try? SnapshotSeal.seal(written.html, vault: "AAAAAAAAAAAAAAAAAAAAAA", crypto: CryptoProvider()) else { return nil }
        let kept: JSON = ["key": .string(sealed.key), "hash": .string(sealed.hash), "sealed": .string(sealed.sealed.base64EncodedString())]
        try? kept.serialized().write(to: keptFile)
        return ScriptedHubWorld(scenario: scenario, sealed: sealed, url: url)
    }

    /// The Snapshot tab "From your computer", whose copy this phone does not have.
    func addTab(to store: TabStore, in spaceID: UUID) {
        if scenario.hasPrefix("upload") { addLocalTab(to: store, in: spaceID); return }
        let taken = Date().addingTimeInterval(scenario == "arriving" ? -60 : -3 * 3600)
        var remote = reference
        remote.capturedAtMS = TabStore.milliseconds(taken)
        let capture = SnapshotCapture(id: UUID(), capturedAt: taken, mode: .reader, bytes: sealed.bytes, site: "dailyexample.com", remote: remote)
        store.addSnapshot(of: nil, url: url, title: "From your computer", capture: capture, in: spaceID)
    }

    /// A snapshot taken on this phone (the page as the writer made it), for the scenarios where it goes up: `uploadwait` (the computer is not there) and
    /// `uploadfull` (its room for snapshots is full).
    private func addLocalTab(to store: TabStore, in spaceID: UUID) {
        let json = """
        {"v":1,"mode":"page","url":"\(url.absoluteString)","title":"Taken here","site":"Example","capturedAt":\(Int64(Date().timeIntervalSince1970 * 1000)),
         "blocks":[{"t":"p","c":["This copy was taken on this iPhone."]}]}
        """
        guard let written = try? SnapshotCore.write(extract: Data(json.utf8), images: []) else { return }
        let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: written.bytes, site: "example.com")
        try? SnapshotStore().write(written.html, id: capture.id)
        store.addSnapshot(of: nil, url: url, title: "Taken here", capture: capture, in: spaceID)
    }

    func connect(refresh: Bool) async -> SnapshotHubConnection? { scenario == "uploadwait" ? nil : ScriptedConnection(world: self) }

    final class ScriptedConnection: SnapshotHubConnection {
        let vault = "AAAAAAAAAAAAAAAAAAAAAA"
        private let world: ScriptedHubWorld
        init(world: ScriptedHubWorld) { self.world = world }
        func listFiles() async -> Result<[FileEntry], FileFailureError> { .success([]) }
        func putFile(hash: String, sealed: Data) async -> FilePut { world.scenario == "uploadfull" ? .failed(.storageFull) : .stored(true) }

        func fetch(hash: String, progress: @escaping @Sendable (Int64, Int64?) -> Void) async -> FileFetch {
            let bytes = world.sealed.sealed
            switch world.scenario {
            case "ok":
                // three pieces, slowly enough for a test to see them (UI tests take seconds to get to the screen)
                let step = bytes.count / 3
                for part in 1...3 { try? await Task.sleep(for: .milliseconds(3500)); progress(Int64(part == 3 ? bytes.count : step * part), Int64(bytes.count)) }
                return .bytes(bytes)
            case "later":
                if Date().timeIntervalSince(world.started) < 5 { return .failed(.unreachable(.connection)) }
                return .bytes(bytes)
            case "offline": return .failed(.unreachable(.offline))
            case "cellular", "denied", "notfound": return .failed(.unreachable(.connection))
            case "busy": return .failed(.busy)
            case "slow": progress(1000, Int64(bytes.count)); return .failed(.unreachable(.timedOut))
            case "arriving", "gone": return .failed(.notFound)
            case "damaged": return .bytes(Data(count: bytes.count))
            default: return .failed(.unreachable(.connection))
            }
        }
    }
}
#endif

/// Serves one CRX file for whatever ID is asked (DEBUG UI tests only).
struct FileSource: ExtensionPackageSource {
    let file: URL
    func fetch(id: String) async throws -> Data { try Data(contentsOf: file) }
}

#if DEBUG
/// The accounts service as `-uitest-sync-scenario` needs it: one session is valid and signing out works; for `cloud-<state>` it also says where the library
/// is and answers a request to join. Nothing else is known.
struct ScenarioAccountTransport: AccountTransport {
    var scenario = ""
    private static let hubKey = P256.Signing.PrivateKey().publicKey.x963Representation.base64EncodedString()
    private static let requestID = "3f2504e0-4f89-41d3-9a0c-0305e82c3301"

    private func onCrescentCloud(_ request: AccountRequest) -> AccountResponse? {
        func answer(_ status: Int, _ body: String) -> AccountResponse { AccountResponse(status: status, body: Data(body.utf8)) }
        switch request.path {
        case "get-session":
            let planEnd = UITestHooks.planEndJSON(scenario).map { #","planEnd":\#($0)"# } ?? ""
            return answer(200, #"{"session":{"token":"uitest-session"},"user":{"id":"uitest-ana","name":"Ana Silva","email":"ana@example.com","plan":"cloud"\#(planEnd)}}"#)
        case AccountRules.hostedPath:
            return scenario == "cloud-unreachable" ? AccountResponse.none
                : answer(200, #"{"vault":"AAAAAAAAAAAAAAAAAAAAAA","hubPublicKey":"\#(Self.hubKey)"}"#)
        case AccountRules.enrollmentPath:
            if scenario == "cloud-closed" { return answer(403, #"{"error":"enrollment_closed"}"#) }
            if scenario == "cloud-busy" { return answer(429, #"{"error":"too_many_requests"}"#) }
            return answer(200, #"{"id":"\#(Self.requestID)"}"#)
        case AccountRules.enrollmentPath + "/" + Self.requestID:
            return scenario == "cloud-expired" ? answer(404, #"{"error":"not_found"}"#) : answer(200, #"{"state":"pending","expiresAt":9999999999999}"#)
        default: return nil
        }
    }

    func send(_ request: AccountRequest) async -> AccountResponse {
        if scenario.hasPrefix("cloud-"), let answer = onCrescentCloud(request) { return answer }
        switch request.path {
        case "get-session":
            let planEnd = UITestHooks.planEndJSON(scenario).map { #","planEnd":\#($0)"# } ?? ""
            let body = #"{"session":{"token":"uitest-session"},"user":{"name":"Ana Silva","email":"ana@example.com"\#(planEnd)}}"#
            return AccountResponse(status: 200, body: Data(body.utf8))
        case "sign-out": return AccountResponse(status: 200, body: Data(#"{"success":true}"#.utf8))
        default: return AccountResponse(status: 404, body: Data("{}".utf8))
        }
    }
}
#endif
