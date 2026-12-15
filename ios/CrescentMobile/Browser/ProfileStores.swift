import WebKit

/// One isolated website data store per Profile.
///
/// `WKWebsiteDataStore(forIdentifier:)` (iOS 17) keeps cookies, storage and
/// caches apart. Two store objects made for the same identifier get separate web
/// processes, so exactly one object is cached per Profile UUID (#63).
@MainActor
final class ProfileStores {
    private var cache: [UUID: WKWebsiteDataStore] = [:]
    /// Private tabs: one store in memory per Profile (a Profile's private tabs share cookies, and never another Profile's), never written to disk. Let go
    /// of when the last private tab closes, which is what wipes it.
    private var ephemeral: [UUID: WKWebsiteDataStore] = [:]

    /// What erases a Profile's store, and what lists the stores WebKit has: WebKit's own, unless a test stands in for it (WebKit refuses to erase a store the
    /// network process still holds, which a test cannot make happen on purpose).
    var removeStore: @MainActor (UUID) async throws -> Void = { try await WKWebsiteDataStore.remove(forIdentifier: $0) }
    var storeIdentifiers: @MainActor () async -> [UUID] = { await WKWebsiteDataStore.allDataStoreIdentifiers }

    func store(for profileID: UUID) -> WKWebsiteDataStore {
        if let existing = cache[profileID] { return existing }
        let store = WKWebsiteDataStore(forIdentifier: profileID)
        cache[profileID] = store
        return store
    }

    func privateStore(for profileID: UUID) -> WKWebsiteDataStore {
        if let existing = ephemeral[profileID] { return existing }
        let store = WKWebsiteDataStore.nonPersistent()
        ephemeral[profileID] = store
        return store
    }

    /// A Profile's last private tab closed: its cookies, storage and caches go with its store (its next private tab starts from nothing), whatever other Profiles still have
    /// private tabs open. `keeping` are the Profiles that still have one.
    func endPrivateBrowsing(keeping profilesWithPrivateTabs: Set<UUID> = []) {
        for id in Array(ephemeral.keys) where !profilesWithPrivateTabs.contains(id) { ephemeral[id] = nil }
    }

    var privateStoreCount: Int { ephemeral.count }

    /// Number of distinct store objects currently held (for tests).
    var cachedCount: Int { cache.count }

    /// Erases a Profile's website data for good, when the Profile is deleted. Close every web view
    /// of the Profile first: WebKit keeps the store open while any is alive. Returns whether the data is gone (a Profile that never
    /// browsed has none, and that is gone too).
    @discardableResult
    func destroy(profileID: UUID, stillGone: () -> Bool = { true }) async -> Bool {
        cache[profileID] = nil
        ephemeral[profileID] = nil          // (a Profile that is deleted and made again with the same id starts with no private cookies either)
        guard await storeIdentifiers().contains(profileID) else { return true }
        // (the Profile may have come back while WebKit was asked which stores there are: its cookies are not to go)
        guard stillGone() else { return false }
        do { try await removeStore(profileID); return true } catch {
            NSLog("Crescent: a deleted Profile's website data could not be erased yet: %@", String(describing: error))
            return false
        }
    }

    /// "Clear Browsing Data": wipes everything in one Profile, or in all of them.
    func clearData(profileIDs: [UUID], since date: Date = .distantPast) async {
        let types = WKWebsiteDataStore.allWebsiteDataTypes()
        for id in profileIDs {
            await store(for: id).removeData(ofTypes: types, modifiedSince: date)
            ephemeral[id] = nil          // its private tabs are closed by now: their cookies go too, not just when the last private tab of any Profile does
        }
    }

    /// How many sites hold cookies, site data or cache for a Profile (what "Clear Browsing Data" would wipe).
    func siteCount(profileID: UUID) async -> Int {
        await store(for: profileID).dataRecords(ofTypes: WKWebsiteDataStore.allWebsiteDataTypes()).count
    }

    /// Every identifier WebKit has a persistent store for (test and recovery use).
    static func existingIdentifiers() async -> [UUID] {
        await WKWebsiteDataStore.allDataStoreIdentifiers
    }
}
