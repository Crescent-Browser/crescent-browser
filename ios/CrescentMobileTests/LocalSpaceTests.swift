import XCTest
@testable import Crescent

/// The phone's own Space is named for the device, "This Phone" with a phone icon (owner, 2026-11-26), not "Home" with a house.
@MainActor
final class LocalSpaceTests: XCTestCase {
    func testAFreshPhoneIsBornWithAThisPhoneSpace() {
        let store = TabStore()
        XCTAssertEqual(store.spaces.count, 1)
        XCTAssertEqual(store.spaces[0].name, LocalDevice.spaceName)
        XCTAssertEqual(store.spaces[0].symbol, LocalDevice.spaceSymbol)
        if UIDevice.current.userInterfaceIdiom == .phone {
            XCTAssertEqual(store.spaces[0].name, "This Phone")
            XCTAssertEqual(store.spaces[0].symbol, "iphone")
        } else {
            XCTAssertEqual(store.spaces[0].name, "This iPad")
            XCTAssertEqual(store.spaces[0].symbol, "ipad")
        }
        XCTAssertTrue(TabStore.isStarterSpace(store.spaces[0]))
    }

    private func legacyStore(name: String = "Home", symbol: String = "house.fill", theme: String = "aurora", profile: String = "Personal") -> TabStore {
        let p = Profile(id: UUID(), name: profile)
        let space = Space(id: UUID(), profileID: p.id, name: name, themeID: theme, symbol: symbol)
        return TabStore(snapshot: ModelSnapshot(profiles: [p], spaces: [space], nodes: [], archive: [], lastSpaceID: space.id))
    }

    /// Nothing that already exists is renamed: a "Home" is the person's or the desktop's, and only a new phone is born with the new name.
    func testASpaceThatAlreadyExistsIsNeverRenamed() {
        XCTAssertEqual(legacyStore().spaces[0].name, "Home")
        XCTAssertEqual(legacyStore().spaces[0].symbol, "house.fill")
    }

    func testEveryFormOfTheStarterIsTheStarterForPairingAndNothingElseIs() {
        func space(_ name: String, _ symbol: String, _ theme: String = "aurora") -> Space { Space(id: UUID(), profileID: UUID(), name: name, themeID: theme, symbol: symbol) }
        XCTAssertTrue(TabStore.isStarterSpace(space("This Phone", "iphone")))
        XCTAssertTrue(TabStore.isStarterSpace(space("This iPad", "ipad")), "a backup moved from an iPad to an iPhone")
        XCTAssertTrue(TabStore.isStarterSpace(space("Home", "house.fill")), "what an earlier build was born with")
        XCTAssertFalse(TabStore.isStarterSpace(space("Home", "iphone")), "name and icon go together")
        XCTAssertFalse(TabStore.isStarterSpace(space("This Phone", "iphone", "ultraviolet")))
        XCTAssertFalse(TabStore.isStarterSpace(space("Studio", "paintbrush.fill")))
    }

    func testASpaceForAProfileThatHasNoneIsNotNamedForTheDevice() {
        let store = TabStore()
        let profile = store.addProfile(named: "Work")
        XCTAssertEqual(store.spaces(in: profile.id).first?.name, "Home", "it is not this device's")
        XCTAssertEqual(store.spaces(in: profile.id).first?.symbol, "house.fill")
    }
}

/// A phone from before, with the "Home" it was born with and nothing else, still takes the Hub's first Profile and Space when it pairs.
@MainActor
final class LegacyStarterPairingTests: XCTestCase {
    func testAPhoneBornWithHomeStillAdoptsTheHubsFirstSpace() async throws {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Studio", "icon": "🏠"]],
            ["op": "node.create", "id": "pin-1", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://a.example/", "title": "A"]]])
        let p = Profile(id: UUID(), name: "Personal")
        let space = Space(id: UUID(), profileID: p.id, name: "Home", themeID: "aurora", symbol: "house.fill")
        let store = TabStore(snapshot: ModelSnapshot(profiles: [p], spaces: [space], nodes: [], archive: [], lastSpaceID: space.id))
        let bridge = SyncBridge(store: store, engine: SyncBridgeSafetyTests.Host(core: env.phone, vault: env.vault))
        try await env.sync(env.phone)
        await bridge.run()
        XCTAssertEqual(store.spaces.map(\.name), ["Studio"], "the Hub's Space, not one next to it")
        XCTAssertEqual(store.profiles.count, 1)
        let status = try await env.phone.status()
        XCTAssertEqual(status["outbox"]?.int, 0, "and the phone sent nothing of its own")
    }
}
