import SwiftUI
import WebKit

/// The settings page, row for row as Arc's mobile Settings (#63; the owner's screenshots of 2026-11-25): Downloads and Archive on top,
/// then Global Site Settings; the default browser, the app icon and the Home Screen; search and languages; how tabs behave; the banner to
/// share Crescent; and contact, onboarding, privacy and licences, with the version at the foot. Crescent's own rows (the account, Sync with
/// Desktop, Extensions) sit in groups of their own. Pinch to Summarize is an AI feature and waits for the owner's AI designs.
struct SettingsView: View {
    let environment: AppEnvironment
    let onDone: () -> Void
    /// Opens a page in the window behind Settings (an archived tab brought back), closing Settings.
    var onOpenTab: (UUID) -> Void = { _ in }

    static let contactAddress = "support@crescentbrowser.com"
    static let privacyPolicy = URL(string: "https://crescentbrowser.com/privacy")!
    static let website = URL(string: "https://crescentbrowser.com")!

    @State private var sheet: SettingsSheet?
    @State private var showsOnboarding = false
    @State private var mailUnavailable = false
    @Environment(\.openURL) private var openURL

    private var settings: AppSettings { environment.settings }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: SettingsStyle.groupSpacing) {
                    SettingsGroup { AccountRow(environment: environment) }
                    HStack(spacing: 8) {
                        NavigationLink { DownloadsView(environment: environment) } label: { SettingsCapsule("Downloads", "folder") }
                            .accessibilityIdentifier("row-downloads")
                        NavigationLink { SettingsArchiveView(environment: environment, onOpen: onOpenTab) } label: { SettingsCapsule("Archive", "archivebox") }
                            .accessibilityIdentifier("row-archive")
                    }
                    .buttonStyle(.plain)
                    .padding(.top, -12)
                    SettingsGroup {
                        SettingsNavigationRow("Global Site Settings", "globe", Color.black, id: "row-globalSiteSettings") {
                            GlobalSiteSettingsView(environment: environment)
                        }
                    }
                    SettingsGroup {
                        SettingsNavigationRow("Set Crescent Browser as Default", "moon.stars.fill", Prism.accent, id: "row-defaultBrowser") {
                            DefaultBrowserView()
                        }
                        SettingsDivider()
                        SettingsButtonRow("Change App Icon", "app.badge", Color(hex: 0x2F6BFF), id: "row-appIcon") { sheet = .appIcon }
                        SettingsDivider()
                        SettingsButtonRow("Add to Home Screen", "apps.iphone", Color(hex: 0xC44FE0), id: "row-addToHomeScreen") { sheet = .homeScreen }
                    }
                    SettingsGroup {
                        SettingsNavigationRow("Search Engine", "magnifyingglass", Color(hex: 0x2F6BFF), value: settings.searchEngine.name,
                                              id: "row-searchEngine") { SearchEngineView(environment: environment) }
                        SettingsDivider()
                        SettingsNavigationRow("Languages", "character.bubble.fill", Color(hex: 0x2BB84F), id: "row-languages") {
                            LanguagesView(environment: environment)
                        }
                    }
                    behaviour
                    SettingsGroup {
                        SettingsNavigationRow(environment.syncsThroughCrescentCloud ? "Sync" : "Sync with Computer", "arrow.triangle.2.circlepath", nil, id: "row-sync") { SyncView(environment: environment) }
                        SettingsDivider()
                        ExtensionsRow(environment: environment)
                    }
                    ShareCrescentBanner(url: Self.website)
                    SettingsGroup {
                        SettingsButtonRow("Contact the Team", "envelope.fill", Color(hex: 0x8E8E93), id: "row-contact") { contact() }
                        SettingsDivider()
                        SettingsButtonRow("Show Onboarding", "hand.wave.fill", Color(hex: 0x8E8E93), id: "row-onboarding") { showsOnboarding = true }
                        SettingsDivider()
                        SettingsButtonRow("Privacy Policy", "doc.text.fill", Color(hex: 0x8E8E93), id: "row-privacy") { sheet = .page(Self.privacyPolicy) }
                        SettingsDivider()
                        SettingsNavigationRow("Open Source Licenses", "doc.text.fill", Color(hex: 0x8E8E93), id: "row-licenses") { LicensesView() }
                    }
                    Text("Crescent Browser \(Bundle.main.versionString)")
                        .font(.subheadline)
                        .foregroundStyle(SettingsStyle.secondary)
                        .padding(.top, -6)
                        .padding(.bottom, 24)
                        .accessibilityIdentifier("settingsVersion")
                }
                .padding(.horizontal, 20)
                .padding(.top, 12)
                .frame(maxWidth: 640)
                .frame(maxWidth: .infinity)
            }
            .background(SettingsStyle.background.ignoresSafeArea())
            .navigationTitle("Settings")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .topBarTrailing) { Button("Done", action: onDone).fontWeight(.semibold).accessibilityIdentifier("settingsDone") } }
            .toolbarBackground(SettingsStyle.background, for: .navigationBar)
            .toolbarColorScheme(.dark, for: .navigationBar)
        }
        .sheet(item: $sheet) { sheet in
            switch sheet {
            case .appIcon:
                AppIconSheet(environment: environment)
                    .presentationDetents([.height(390)])
                    .presentationBackground(SettingsStyle.sheet)
                    .presentationCornerRadius(38)
            case .homeScreen:
                NavigationStack { AddToHomeScreenView().toolbar { doneButton } }.presentationDetents([.medium, .large])
            case .clearData:
                NavigationStack { ClearDataView(environment: environment).toolbar { doneButton } }
            case .share(let file):
                ActivityView(items: [file]) { self.sheet = nil }.ignoresSafeArea().presentationDetents([.medium, .large])
            case .page(let url):
                SafariView(url: url).ignoresSafeArea()
            }
        }
        .fullScreenCover(isPresented: $showsOnboarding) {
            OnboardingView(environment: environment, onFinish: { showsOnboarding = false })
        }
        .alert("Email \(Self.contactAddress)", isPresented: $mailUnavailable) {
            Button("Copy Address") { UIPasteboard.general.string = Self.contactAddress }
            Button("OK", role: .cancel) {}
        } message: {
            Text("This iPhone has no mail app set up to send it from.")
        }
        .accessibilityIdentifier("settingsRoot")
    }

    /// How tabs behave: the keyboard, archiving, app links, clearing and exporting.
    private var behaviour: some View {
        @Bindable var settings = settings
        return SettingsGroup {
            SettingsToggleRow("Auto-Open Keyboard", "keyboard", Color(hex: 0xF5B400), isOn: $settings.autoOpenKeyboard, id: "toggle-autoOpenKeyboard")
            SettingsDivider()
            SettingsMenuRow("Tab Switcher", "square.grid.2x2.fill", Color(hex: 0x7B61FF), value: settings.tabSwitcherLayout.label, id: "row-tabSwitcherLayout") {
                Picker("Tab Switcher", selection: $settings.tabSwitcherLayout) {
                    ForEach(TabSwitcherLayout.allCases) { Text($0.label).tag($0) }
                }
            }
            SettingsDivider()
            SettingsMenuRow("Archive Inactive Tabs", "archivebox.fill", Color(hex: 0xE24FC4), value: settings.archiveInterval.label, id: "row-archiveInactive") {
                Picker("Archive Inactive Tabs", selection: $settings.archiveInterval) {
                    ForEach(ArchiveInterval.allCases) { Text($0.label).tag($0) }
                }
            }
            SettingsDivider()
            SettingsMenuRow("Open App Links in…", "arrow.up.forward.app", Color(hex: 0x2F6BFF), value: settings.appLinks.label, id: "row-appLinks") {
                Picker("Open App Links in…", selection: $settings.appLinks) {
                    ForEach(AppLinkBehavior.allCases) { Text($0.label).tag($0) }
                }
            }
            SettingsDivider()
            PrivateLockRow(lock: environment.privateLock, settings: settings)
            SettingsDivider()
            SettingsButtonRow("Clear Browsing Data…", "eraser.fill", Color(hex: 0xFF3D4E), id: "row-clearData") { sheet = .clearData }
            SettingsDivider()
            SettingsButtonRow("Export Open Tabs…", "square.and.arrow.up", Color(hex: 0x2F6BFF), id: "row-exportData") {
                if let file = TabExport.openTabsFile(from: environment.store) { sheet = .share(file) }
            }
        }
    }

    private var doneButton: some ToolbarContent {
        ToolbarItem(placement: .topBarTrailing) { Button("Done") { sheet = nil }.fontWeight(.semibold) }
    }

    /// An email to the team, with the app and iOS versions in the subject (the person sees and can change everything before sending).
    private func contact() {
        var components = URLComponents()
        components.scheme = "mailto"
        components.path = Self.contactAddress
        components.queryItems = [URLQueryItem(name: "subject", value: "Crescent Browser for iOS \(Bundle.main.versionString), iOS \(UIDevice.current.systemVersion)")]
        guard let url = components.url else { return }
        openURL(url) { accepted in if !accepted { mailUnavailable = true } }
    }
}

/// What Settings shows over itself.
enum SettingsSheet: Identifiable {
    case appIcon, homeScreen, clearData
    case share(URL)
    case page(URL)
    var id: String {
        switch self {
        case .appIcon: "appIcon"
        case .homeScreen: "homeScreen"
        case .clearData: "clearData"
        case .share(let url): "share-\(url.path)"
        case .page(let url): "page-\(url.absoluteString)"
        }
    }
}

extension Bundle {
    var versionString: String {
        let short = infoDictionary?["CFBundleShortVersionString"] as? String ?? "0"
        let build = infoDictionary?["CFBundleVersion"] as? String ?? "0"
        return "\(short) (\(build))"
    }
}

// MARK: - Global Site Settings

struct GlobalSiteSettingsView: View {
    let environment: AppEnvironment

    var body: some View {
        @Bindable var settings = environment.settings
        Form {
            Section {
                Toggle("Block Ads", isOn: $settings.blockAds).accessibilityIdentifier("toggle-blockAds")
                Toggle("Block Cookie Banners", isOn: $settings.blockCookieBanners).accessibilityIdentifier("toggle-blockCookieBanners")
                Toggle("Block Trackers", isOn: $settings.blockTrackers).accessibilityIdentifier("toggle-blockTrackers")
                NavigationLink {
                    SitesWithBlockingOffView(environment: environment)
                } label: {
                    LabeledContent("Sites With Blocking Off", value: "\(environment.siteBlocking.count)")
                }
                .accessibilityIdentifier("row-sitesBlockingOff")
            } footer: {
                Text("Applies to every site in every Profile on this phone. To turn blocking off for one site, open the page menu on that site.")
            }
            Section {
                Toggle("Collapse Bottom Bar", isOn: $settings.collapseBottomBar).accessibilityIdentifier("toggle-collapseBottomBar")
                Toggle("Swipe to Navigate", isOn: $settings.swipeToNavigate).accessibilityIdentifier("toggle-swipeToNavigate")
            }
        }
        .navigationTitle("Global Site Settings")
        .navigationBarTitleDisplayMode(.inline)
        .onChange(of: settings.blockAds) { environment.engine.applySettings() }
        .onChange(of: settings.blockTrackers) { environment.engine.applySettings() }
        .onChange(of: settings.blockCookieBanners) { environment.engine.applySettings() }
        .onChange(of: settings.swipeToNavigate) { environment.engine.applySettings() }
        .onChange(of: settings.collapseBottomBar) { if !settings.collapseBottomBar { environment.expandBars() } }
    }
}

// MARK: - Pickers

struct SearchEngineView: View {
    let environment: AppEnvironment
    @State private var clearing = false

    var body: some View {
        @Bindable var settings = environment.settings
        List {
            Section("Search Engine") {
                ForEach(SearchEngine.all) { engine in
                    Button {
                        settings.searchEngineID = engine.id
                    } label: {
                        HStack {
                            Text(engine.name).foregroundStyle(.primary)
                            Spacer()
                            if engine.id == settings.searchEngineID {
                                Image(systemName: "checkmark").foregroundStyle(.tint).accessibilityHidden(true)
                            }
                        }
                    }
                    .accessibilityAddTraits(engine.id == settings.searchEngineID ? .isSelected : [])
                    .accessibilityIdentifier("engine-\(engine.id)")
                }
            }
            Section {
                Toggle("Search suggestions", isOn: $settings.searchSuggestions)
                    .accessibilityIdentifier("searchSuggestions")
                Toggle("Also in Private Browsing", isOn: $settings.privateSearchSuggestions)
                    .disabled(!settings.searchSuggestions)
                    .accessibilityIdentifier("privateSearchSuggestions")
            } footer: {
                if settings.searchEngineID != settings.searchEngine.id ||
                    SuggestionProviders.endpoint(for: settings.searchEngine) == nil {
                    Text("Earlier searches only for this engine.")
                } else {
                    Text("Send eligible search terms to \(settings.searchEngine.name) as you type.")
                }
            }
            Section {
                Button("Clear Earlier Searches…") { clearing = true }
                    .accessibilityIdentifier("clearEarlierSearches")
            }
        }
        .confirmationDialog("Clear Earlier Searches", isPresented: $clearing, titleVisibility: .visible) {
            ForEach(environment.store.profiles) { profile in
                Button(profile.name, role: .destructive) { environment.clearEarlierSearches(in: [profile.id]) }
            }
            Button("All Profiles", role: .destructive) {
                environment.clearEarlierSearches(in: Set(environment.store.profiles.map(\.id)))
            }
        }
        .navigationTitle("Search Engine")
        .navigationBarTitleDisplayMode(.inline)
    }
}

struct LanguagesView: View {
    let environment: AppEnvironment
    private static let choices = ["en", "es", "fr", "de", "it", "pt", "nl", "ja", "ko", "zh-Hans", "zh-Hant", "ru", "ar", "hi", "tr", "pl"]

    var body: some View {
        @Bindable var settings = environment.settings
        List {
            Section {
                ForEach(Self.choices, id: \.self) { code in
                    Button {
                        if let index = settings.languages.firstIndex(of: code) {
                            if settings.languages.count > 1 { settings.languages.remove(at: index) }
                        } else {
                            settings.languages.append(code)
                        }
                    } label: {
                        HStack {
                            Text(Locale.current.localizedString(forIdentifier: code) ?? code).foregroundStyle(.primary)
                            Spacer()
                            if settings.languages.contains(code) { Image(systemName: "checkmark").foregroundStyle(.tint) }
                        }
                    }
                }
            } footer: {
                Text("Sent to sites when you open an address, first one preferred. Links you tap use your device's language.")
            }
        }
        .navigationTitle("Languages")
        .navigationBarTitleDisplayMode(.inline)
    }
}

// MARK: - Actions

struct DefaultBrowserView: View {
    var body: some View {
        Form {
            Section {
                Text("Open Crescent Browser’s page in the Settings app (iOS lists it as Crescent), choose Default Browser App and pick Crescent.")
            } footer: {
                Text("iOS shows this choice once Crescent Browser is approved as a browser by Apple.")
            }
            Button("Open Settings") {
                if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
            }
            .accessibilityIdentifier("openSystemSettings")
        }
        .navigationTitle("Default Browser")
        .navigationBarTitleDisplayMode(.inline)
    }
}

struct AddToHomeScreenView: View {
    var body: some View {
        Form {
            Section("Add a page to your Home Screen") {
                Label("Open the page, then tap ⋯ and Share.", systemImage: "1.circle")
                Label("Choose Add to Home Screen.", systemImage: "2.circle")
                Label("Tap Add.", systemImage: "3.circle")
            }
            Section { Text("iOS does not let an app add icons itself, so this goes through the Share sheet.") }
                .font(.footnote)
        }
        .navigationTitle("Add to Home Screen")
        .navigationBarTitleDisplayMode(.inline)
    }
}

/// The phone's pages for Export Open Tabs… (a text file) and as JSON: titles and addresses only, never cookies or site data.
enum TabExport {
    struct Entry: Codable, Equatable {
        var profile: String
        var space: String
        var section: String
        var folder: String?
        var title: String
        var url: String
    }

    @MainActor
    static func entries(from store: TabStore) -> [Entry] {
        store.nodes.compactMap { node in
            guard node.isPage, let url = node.savedURL ?? node.url else { return nil }
            let space = node.spaceID.flatMap(store.space)
            let profile = store.profile(node.profileID)
            let folder = store.ancestors(of: node.id).first { $0.kind == .folder }?.title
            return Entry(profile: profile?.name ?? "", space: space?.name ?? "Favorites",
                         section: node.section.rawValue, folder: folder, title: node.displayTitle, url: url.absoluteString)
        }
    }

    /// The phone's open tabs, newest first: the title, the address, then a blank line. Written to a new file each time, and returned only
    /// if it was really written, so a failed write never shares an older export.
    @MainActor
    static func openTabsText(from store: TabStore) -> String {
        store.phoneTabs().reversed().compactMap { node in
            guard let url = node.savedURL ?? node.url else { return nil }
            return "\(node.displayTitle)\n\(url.absoluteString)\n"
        }.joined(separator: "\n")
    }

    @MainActor
    static func openTabsFile(from store: TabStore) -> URL? {
        let stamp = Date().formatted(.iso8601.year().month().day())
        // a folder of its own each time: the file keeps a readable name, and each export is a new sheet
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("export-\(UUID().uuidString)", isDirectory: true)
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let url = folder.appendingPathComponent("Crescent Browser Open Tabs \(stamp).txt")
        do { try Data(openTabsText(from: store).utf8).write(to: url, options: .atomic); return url } catch { return nil }
    }

    @MainActor
    static func json(from store: TabStore) -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        return (try? encoder.encode(entries(from: store))) ?? Data("[]".utf8)
    }
}

// MARK: - Sync and extensions

/// Settings › Sync with Computer. The phone connects only through the Crescent account (`AccountLink`): the status says what it is waiting for and
/// offers the one thing to do next (`SyncStatus`); there is no pairing screen, no QR code and no typed code (owner, 2026-12-02).
struct SyncView: View {
    let environment: AppEnvironment
    @State private var confirmingDisconnect = false
    @State private var confirmingRemove = false
    @State private var signingIn = false
    @State private var backup: BackupDocument?
    @State private var backupError: String?
    /// What is in the Device name field (not trimmed while it is typed: a space between two words must stay); the stored name is the trimmed one.
    @State private var deviceNameDraft = ""

    /// Under the status. That changes are sent later is only said of a phone that will send them.
    private var statusFooter: String? {
        let engine = environment.sync
        // (a plan that stopped sync: nothing waits for Crescent Cloud to be reached, and the status says what happens instead)
        if engine.isHosted, environment.planNotice?.blocking == true { return nil }
        if engine.isHosted, engine.state == .paired, !engine.isSuspended, engine.moved == nil, engine.cloudProblem == nil || engine.cloudProblem == .offline {
            return "What you change while offline waits here and is sent when Crescent Cloud can be reached. Your iPhone keeps working either way."
        }
        // (a computer the library has left is not one that is merely switched off: what waits is not said to go to it)
        if environment.syncsThroughCrescentCloud || engine.isHeld || engine.seekingComputer || engine.moved != nil { return nil }
        return "Pins you make while your computer is unreachable wait here and send when it is. Your phone keeps working either way. "
            + SyncSummary.text(plan: environment.account.plan, state: engine.state, connectedOver: engine.connectedOver)
    }

    var body: some View {
        let engine = environment.sync
        let defaultDeviceName = DeviceName.currentDefault()
        let _ = environment.store.revision          // the count of Share pins still waiting is part of the tab model: redraw when it changes
        // (the name goes to the computer a phone pairs with; a library on Crescent Cloud is joined by a code, and takes none)
        let onCloud = environment.syncsThroughCrescentCloud
        Form {
            // (on a library that stopped, the status below says it already)
            if let notice = environment.planNotice, !(notice.blocking && engine.isHosted) {
                Section { PlanBanner(notice: notice) }
            }
            if !onCloud {
            Section {
                HStack(spacing: 12) {
                    Text("Device name")
                    TextField(defaultDeviceName, text: $deviceNameDraft)
                        .multilineTextAlignment(.trailing)
                        .submitLabel(.done)
                        .autocorrectionDisabled()
                        .accessibilityIdentifier("deviceNameField")
                        .onChange(of: deviceNameDraft) { _, text in
                            // cut at the limit as it is typed; the stored name is trimmed
                            let limited = DeviceName.limit(text)
                            if limited != text { deviceNameDraft = limited }
                            environment.settings.setDeviceName(deviceNameDraft)
                        }
                        .onSubmit { deviceNameDraft = environment.settings.customDeviceName ?? "" }
                }
            } footer: {
                Text("Your computer shows the new name the next time this phone connects to it. Leave it empty for “\(defaultDeviceName)”.")
            }
            }
            Section {
                SyncStatusView(environment: environment, signIn: { signingIn = true }).padding(.vertical, 4)
                LabeledContent("Waiting to send", value: "\(engine.queued + environment.store.syncCheckpoint.shareIDs.count)")
                    .accessibilityIdentifier("outboxCount")
                if let last = engine.lastSynced { LabeledContent("Last synced") { Text(last, style: .relative) } }
                if engine.state == .paired, !engine.isSuspended, let over = engine.connectedOver {
                    LabeledContent("Connected over") { Text(over.label).accessibilityIdentifier("syncRoute") }
                }
                if let message = engine.lastError, !engine.cleanupFailed { Text(message).font(.footnote).foregroundStyle(.orange).accessibilityIdentifier("syncError") }
                if let message = engine.bridgeProblem { Text(message).font(.footnote).foregroundStyle(.orange).accessibilityIdentifier("tabSyncError") }
                if engine.state == .paired, !engine.isSuspended, engine.moved == nil {
                    Button {
                        Task { await environment.deliver(reason: .userAsked) }
                    } label: {
                        if engine.isSyncing { HStack { ProgressView(); Text("Syncing…") } } else { Label("Sync now", systemImage: "arrow.triangle.2.circlepath") }
                    }
                    .disabled(engine.isSyncing)
                    .accessibilityIdentifier("syncNow")
                }
            } footer: {
                if let statusFooter { Text(statusFooter).accessibilityIdentifier("syncFooter") }
            }
            if engine.state == .paired {
                Section {
                    Button {
                        Task {
                            do { backup = BackupDocument(data: try await engine.makeBackup()) }
                            catch SyncBackup.Failure.notCurrent {
                                // (not the last backup made, which may lack what this phone has confirmed since)
                                backupError = "A current backup file can’t be made right now. Sync once, then try again. If it keeps failing, check Sync for a problem and update Crescent."
                            } catch { backupError = "A backup file could not be made yet. Sync once, then try again." }
                        }
                    } label: { Label("Save a backup file…", systemImage: "square.and.arrow.down") }
                        .accessibilityIdentifier("saveBackup")
                    if let backupError { Text(backupError).font(.footnote).foregroundStyle(.orange) }
                } footer: {
                    Text("The file holds your synced tabs, sealed. It restores your vault only together with the Recovery Kit your computer made. Keep both, in different places.")
                }
            }
            // A phone paired without an account (an older version's code) that is not signed in may disconnect, and so may one whose pairing cannot go on: held, or
            // waiting for a computer the library moved to. Otherwise a phone signed in to an account is on that account's Hub (owner, 2026-12-06).
            if engine.mayDisconnect {
                Section {
                    Button("Disconnect from this computer", role: .destructive) { confirmingDisconnect = true }
                        .accessibilityIdentifier("disconnect")
                }
            }
            if engine.mayRemoveLibrary {
                Section {
                    Button("Remove this library from this iPhone", role: .destructive) { confirmingRemove = true }
                        .accessibilityIdentifier("removeLibrary")
                }
            }
        }
        .navigationTitle(onCloud ? "Sync" : "Sync with Computer")
        .navigationBarTitleDisplayMode(.inline)
        .navigationDestination(isPresented: $signingIn) { AccountView(environment: environment) }
        .fileExporter(isPresented: Binding(get: { backup != nil }, set: { if !$0 { backup = nil } }), document: backup ?? BackupDocument(data: Data()),
                      contentType: .json, defaultFilename: SyncBackup.filename) { result in
            if case .failure = result { backupError = "The backup file could not be saved." } else { backupError = nil }
        }
        // (alerts, not popovers: what stays and what is lost has to be readable with large text)
        .alert("Disconnect from this computer?", isPresented: $confirmingDisconnect) {
            Button("Cancel", role: .cancel) {}
            Button("Disconnect", role: .destructive) {
                // (signed in, the phone is not left without a Hub: it sets sync up again for the account it is signed in to)
                Task { if environment.account.isSignedIn { await environment.reconnectAsNewPhone() } else { await environment.disconnectFromComputer() } }
            }
            .accessibilityIdentifier("disconnectConfirm")
        } message: {
            Text(SyncRemoval.disconnect(signedIn: environment.account.isSignedIn))
        }
        .alert("Remove this library from this iPhone?", isPresented: $confirmingRemove) {
            Button("Cancel", role: .cancel) {}
            Button("Remove", role: .destructive) { Task { await environment.removeLibrary() } }
                .accessibilityIdentifier("removeLibraryConfirm")
        } message: {
            Text(SyncRemoval.library(signedIn: environment.account.isSignedIn, anotherAccount: engine.isForAnotherAccount))
        }
        .onAppear {
            deviceNameDraft = environment.settings.customDeviceName ?? ""
            Task { await environment.sync.start() }
        }
        .onDisappear { deviceNameDraft = environment.settings.customDeviceName ?? "" }
    }
}

/// What the confirmations say before this iPhone lets go of a computer or of a library.
enum SyncRemoval {
    static func disconnect(signedIn: Bool) -> String {
        signedIn
            ? "This iPhone forgets the computer and sets up sync again for the account you’re signed in to. Your tabs, Spaces and pins stay on this iPhone. "
                + "Changes not sent to that computer won’t reach it."
            : "This phone forgets the computer and its sync data, and stays disconnected until you sign in to your Crescent account, which connects it again "
                + "as a new phone. Your tabs on this phone stay."
    }

    static func library(signedIn: Bool, anotherAccount: Bool) -> String {
        let forgets = anotherAccount ? "This iPhone forgets the other account’s library and sets up sync for this account."
            : signedIn ? "This iPhone signs out and forgets this library." : "This iPhone forgets this library."
        let next = anotherAccount ? "this account’s library" : "the library you sync with next"
        return forgets + " Your tabs, Spaces and pins stay on this iPhone, and are added to \(next). Changes not sent yet won’t reach the library you remove. "
            + "Nothing is deleted on Crescent Cloud."
    }
}

struct ExtensionsRow: View {
    let environment: AppEnvironment

    var body: some View {
        if #available(iOS 18.4, *) {
            SettingsNavigationRow("Extensions", "puzzlepiece.extension.fill", Color(hex: 0xFF8A3D), id: "row-extensions") {
                ExtensionsView(environment: environment)
            }
        } else {
            SettingsRowLabel("Extensions", "puzzlepiece.extension.fill", Color(hex: 0xFF8A3D), value: "iOS 18.4 or later")
                .accessibilityElement(children: .combine)
                .accessibilityIdentifier("row-extensions-unavailable")
        }
    }
}
