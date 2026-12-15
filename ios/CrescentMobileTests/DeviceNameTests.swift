import XCTest
@testable import Crescent

/// The name this phone gives the Hub: the model by default, what the person typed when they renamed it.
@MainActor
final class DeviceNameTests: XCTestCase {
    private func freshDefaults() -> UserDefaults { UserDefaults(suiteName: "device-name-\(UUID().uuidString)")! }

    // MARK: identifier -> marketing name

    func testHardwareIdentifiersMapToTheirMarketingNames() {
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone13,4"), "iPhone 12 Pro Max")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone11,8"), "iPhone XR")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone11,2"), "iPhone XS")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone14,6"), "iPhone SE (3rd generation)")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone17,1"), "iPhone 16 Pro")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPhone18,4"), "iPhone Air")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPad13,18"), "iPad (10th generation)")
        XCTAssertEqual(DeviceName.marketingName(forIdentifier: "iPad16,3"), "iPad Pro 11-inch (M4)")
        XCTAssertNil(DeviceName.marketingName(forIdentifier: "iPhone99,9"))
        XCTAssertNil(DeviceName.marketingName(forIdentifier: ""))
        XCTAssertNil(DeviceName.marketingName(forIdentifier: "arm64"))
    }

    func testEveryNameInTheTableIsPlainAndFitsTheLimit() {
        for identifier in ["iPhone11,2", "iPhone12,8", "iPad7,1", "iPad14,10", "iPad16,6"] {
            let name = DeviceName.marketingName(forIdentifier: identifier)
            XCTAssertNotNil(name, identifier)
            XCTAssertEqual(DeviceName.clean(name ?? ""), name, "\(identifier): kept whole by the cleaning that Settings applies")
        }
    }

    func testTheSimulatorSaysWhichModelItPretendsToBe() {
        XCTAssertEqual(DeviceName.hardwareIdentifier(environment: ["SIMULATOR_MODEL_IDENTIFIER": "iPhone13,4"]), "iPhone13,4")
        // (no simulator variable: the machine's own identifier, never empty on a Mac or an iPhone)
        XCTAssertFalse(DeviceName.hardwareIdentifier(environment: [:]).isEmpty)
    }

    // MARK: default and fallback

    func testTheDefaultIsTheModelWhenTheSystemNameIsOnlyTheModelWord() {
        XCTAssertEqual(DeviceName.defaultName(systemName: "iPhone", identifier: "iPhone13,4", model: "iPhone", localizedModel: "iPhone"), "iPhone 12 Pro Max")
        XCTAssertEqual(DeviceName.defaultName(systemName: " iphone ", identifier: "iPhone13,4", model: "iPhone", localizedModel: "iPhone"), "iPhone 12 Pro Max")
        XCTAssertEqual(DeviceName.defaultName(systemName: "iPad", identifier: "iPad13,18", model: "iPad", localizedModel: "iPad"), "iPad (10th generation)")
        XCTAssertEqual(DeviceName.defaultName(systemName: "", identifier: "iPhone12,1", model: "iPhone", localizedModel: "iPhone"), "iPhone 11")
        // a localized model word is just as generic
        XCTAssertEqual(DeviceName.defaultName(systemName: "iPhone", identifier: "iPhone12,1", model: "iPhone", localizedModel: "iPhone"), "iPhone 11")
        XCTAssertTrue(DeviceName.isGeneric("Téléphone", model: "iPhone", localizedModel: "téléphone"))
    }

    func testAnUnknownModelFallsBackToTheModelWord() {
        XCTAssertEqual(DeviceName.defaultName(systemName: "iPhone", identifier: "iPhone99,9", model: "iPhone", localizedModel: "iPhone"), "iPhone")
        XCTAssertEqual(DeviceName.defaultName(systemName: "iPad", identifier: "", model: "iPad", localizedModel: "iPad"), "iPad")
        XCTAssertEqual(DeviceName.defaultName(systemName: "", identifier: "x86_64", model: "", localizedModel: ""), "iPhone")
    }

    func testANameTheSystemGivesIsPreferredOnceAppleGrantsTheEntitlement() {
        // (with the managed entitlement `UIDevice.current.name` is the name the person gave the phone)
        XCTAssertEqual(DeviceName.defaultName(systemName: "Ana’s iPhone", identifier: "iPhone13,4", model: "iPhone", localizedModel: "iPhone"), "Ana’s iPhone")
        XCTAssertFalse(DeviceName.isGeneric("Ana’s iPhone", model: "iPhone", localizedModel: "iPhone"))
        // and it is cut like any name
        let long = String(repeating: "a", count: 90)
        XCTAssertEqual(DeviceName.defaultName(systemName: long, identifier: "iPhone13,4", model: "iPhone", localizedModel: "iPhone").count, DeviceName.maxLength)
    }

    // MARK: renaming

    func testARenameIsTrimmedAndCapped() {
        XCTAssertEqual(DeviceName.clean("  Ana’s phone \n"), "Ana’s phone")
        XCTAssertEqual(DeviceName.clean(String(repeating: "x", count: 41))?.count, 40)
        XCTAssertEqual(DeviceName.clean(String(repeating: "é", count: 100))?.count, 32, "40 characters, but 2 bytes each: 64 bytes is 32 of them")
        // a cut that ends on a space leaves no space at the end
        XCTAssertEqual(DeviceName.clean(String(repeating: "x", count: 39) + " tail"), String(repeating: "x", count: 39))
        XCTAssertNil(DeviceName.clean(""))
        XCTAssertNil(DeviceName.clean("   \n\t "))
    }

    func testTheRenameIsStoredOnThePhoneAndEmptyRestoresTheDefault() {
        let defaults = freshDefaults()
        let settings = AppSettings(defaults: defaults)
        XCTAssertNil(settings.customDeviceName)
        XCTAssertEqual(settings.deviceName, DeviceName.currentDefault(), "no rename: the default")
        settings.setDeviceName("  Kitchen iPad  ")
        XCTAssertEqual(settings.customDeviceName, "Kitchen iPad")
        XCTAssertEqual(settings.deviceName, "Kitchen iPad")
        XCTAssertEqual(AppSettings(defaults: defaults).customDeviceName, "Kitchen iPad", "kept across launches")
        settings.setDeviceName(String(repeating: "y", count: 80))
        XCTAssertEqual(settings.customDeviceName?.count, 40)
        settings.setDeviceName("   ")
        XCTAssertNil(settings.customDeviceName)
        XCTAssertEqual(settings.deviceName, DeviceName.currentDefault())
        XCTAssertNil(AppSettings(defaults: defaults).customDeviceName)
        XCTAssertNil(defaults.object(forKey: "deviceName"), "nothing is left behind")
    }

    // MARK: what the Hub is told

    func testThePairingNameTheHubGetsIsTheModelOrTheRename() throws {
        let env = makeEnvironment()
        XCTAssertEqual(env.sync.deviceName(), DeviceName.currentDefault())
        env.settings.setDeviceName("Studio iPhone")
        XCTAssertEqual(env.sync.deviceName(), "Studio iPhone", "the pairing request (sync engine)")
        XCTAssertNotEqual(DeviceName.currentDefault(), "", "never an empty name")
    }

    // MARK: what the account service is told

    /// The account service only ever gets the model: a name typed in Settings (or, if Apple grants the entitlement, the name the person gave the phone) goes
    /// to the person's own computer in the pairing request, and nowhere else.
    func testTheAccountRequestNeverContainsACustomName() throws {
        let env = makeEnvironment()
        func body() throws -> [String: String] {
            let data = try XCTUnwrap(env.accountLink.requestBody())
            XCTAssertNil(String(data: data, encoding: .utf8)?.range(of: "Studio"), "nothing of the typed name in the request")
            return try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: String])
        }
        let model = DeviceName.currentModel()
        XCTAssertEqual(try body(), ["name": model, "platform": "ios"])
        env.settings.setDeviceName("Studio iPhone")
        XCTAssertEqual(env.sync.deviceName(), "Studio iPhone", "the Hub still gets the custom name")
        XCTAssertEqual(try body(), ["name": model, "platform": "ios"], "the account service gets the model, not the rename")
        env.settings.setDeviceName("")
        XCTAssertEqual(try body(), ["name": model, "platform": "ios"])
        XCTAssertFalse(model.isEmpty)
    }

    func testTheModelIsTheMarketingNameNeverASystemName() {
        XCTAssertEqual(DeviceName.modelName(identifier: "iPhone13,4", model: "iPhone"), "iPhone 12 Pro Max")
        XCTAssertEqual(DeviceName.modelName(identifier: "iPad16,3", model: "iPad"), "iPad Pro 11-inch (M4)")
        XCTAssertEqual(DeviceName.modelName(identifier: "iPhone99,9", model: "iPhone"), "iPhone")
        XCTAssertEqual(DeviceName.modelName(identifier: "iPad99,9", model: "iPad"), "iPad", "a newer model is the model word")
        XCTAssertEqual(DeviceName.modelName(identifier: "", model: ""), "iPhone")
    }

    func testTheAccountRequestIsCutLikeAnyName() throws {
        let long = String(repeating: "你", count: 30)
        let link = AccountLink(account: AccountModel(), hooks: AccountLink.Hooks(
            isActive: { true }, syncState: { .unpaired }, pairingError: { nil }, startPairing: { _ in true }, cancelPairing: {}, deviceModel: { long }))
        let body = try XCTUnwrap(link.requestBody())
        let name = try XCTUnwrap((try JSONSerialization.jsonObject(with: body) as? [String: String])?["name"])
        XCTAssertLessThanOrEqual(name.utf8.count, 64)
        XCTAssertEqual(name, String(repeating: "你", count: 21))
    }

    // MARK: the sync core takes at most 64 UTF-8 bytes

    private func assertFits(_ result: String?, characters: Int, bytes: Int, _ message: String, line: UInt = #line) {
        guard let result else { return XCTFail("\(message): nothing", line: line) }
        XCTAssertEqual(result.count, characters, "\(message): characters", line: line)
        XCTAssertEqual(result.utf8.count, bytes, "\(message): bytes", line: line)
        XCTAssertLessThanOrEqual(result.count, DeviceName.maxLength, message, line: line)
        XCTAssertLessThanOrEqual(result.utf8.count, DeviceName.maxBytes, message, line: line)
    }

    func testANameIsCutToSixtyFourBytesOnWholeCharacters() {
        // 40 ASCII characters: 40 bytes, kept whole; the character cap still applies first
        assertFits(DeviceName.clean(String(repeating: "x", count: 40)), characters: 40, bytes: 40, "ASCII at the limit")
        assertFits(DeviceName.clean(String(repeating: "x", count: 70)), characters: 40, bytes: 40, "ASCII past the limit")
        // CJK: 3 bytes each, 21 fit (63 bytes); the 22nd would make 66
        assertFits(DeviceName.clean(String(repeating: "你", count: 21)), characters: 21, bytes: 63, "21 CJK")
        assertFits(DeviceName.clean(String(repeating: "你", count: 22)), characters: 21, bytes: 63, "22 CJK")
        assertFits(DeviceName.clean(String(repeating: "你", count: 40)), characters: 21, bytes: 63, "40 CJK")
        // emoji: 4 bytes each, 16 fit exactly (64 bytes)
        assertFits(DeviceName.clean(String(repeating: "😀", count: 16)), characters: 16, bytes: 64, "16 emoji")
        assertFits(DeviceName.clean(String(repeating: "😀", count: 17)), characters: 16, bytes: 64, "17 emoji")
        // a family emoji is one character of 25 bytes: two fit (50 bytes), a third would make 75 and is dropped whole, not split
        let family = "👨\u{200D}👩\u{200D}👧\u{200D}👦"
        XCTAssertEqual(family.count, 1)
        XCTAssertEqual(family.utf8.count, 25)
        assertFits(DeviceName.clean(family + family), characters: 2, bytes: 50, "two families")
        assertFits(DeviceName.clean(family + family + family), characters: 2, bytes: 50, "three families: the third is dropped whole")
        // accents: precomposed "é" is 2 bytes (32 fit), "e" + combining accent is one character of 3 bytes (21 fit)
        assertFits(DeviceName.clean(String(repeating: "é", count: 40)), characters: 32, bytes: 64, "precomposed accents")
        assertFits(DeviceName.clean(String(repeating: "e\u{301}", count: 40)), characters: 21, bytes: 63, "combining accents")
        // mixed, cut where the next character would pass 64 bytes (and the 40 characters came first): 26 + 12 * 3 = 62, a 13th would make 65
        assertFits(DeviceName.clean(String(repeating: "x", count: 26) + String(repeating: "你", count: 14)), characters: 38, bytes: 62, "ASCII then CJK")
        // the character cap can come first: 30 + 10 * 3 = 60 bytes in 40 characters
        assertFits(DeviceName.clean(String(repeating: "x", count: 30) + String(repeating: "你", count: 12)), characters: 40, bytes: 60, "ASCII then CJK, 40 characters")
    }

    func testACutNeverSplitsACharacterOrLeavesASpaceAtTheEnd() {
        // 21 CJK (63 bytes) + a space (64) + a CJK (67): the last is dropped and the space it leaves at the end is trimmed
        let name = String(repeating: "你", count: 21) + " 你"
        XCTAssertEqual(DeviceName.clean(name), String(repeating: "你", count: 21))
        // the result is always a whole prefix of what was typed
        for text in [String(repeating: "😀", count: 30), String(repeating: "你好", count: 20), "Ana’s " + String(repeating: "👨\u{200D}👩\u{200D}👧\u{200D}👦", count: 4)] {
            let cleaned = DeviceName.clean(text) ?? ""
            XCTAssertTrue(text.hasPrefix(cleaned), text)
            XCTAssertLessThanOrEqual(cleaned.utf8.count, 64)
        }
        XCTAssertNil(DeviceName.clean("   "))
    }

    func testTheDefaultAndTheRenameAreCutToTheSameLimits() {
        let long = String(repeating: "你", count: 30)
        let fromSystem = DeviceName.defaultName(systemName: long, identifier: "iPhone13,4", model: "iPhone", localizedModel: "iPhone")
        XCTAssertEqual(fromSystem.utf8.count, 63, "a system name (with the entitlement) is cut by bytes too")
        XCTAssertEqual(DeviceName.forSending(long).utf8.count, 63)
        XCTAssertEqual(DeviceName.forSending(""), "iPhone")
        XCTAssertEqual(DeviceName.forSending("  Ana  "), "Ana")
        let settings = AppSettings(defaults: freshDefaults())
        settings.setDeviceName(String(repeating: "😀", count: 30))
        XCTAssertEqual(settings.customDeviceName?.utf8.count, 64)
        XCTAssertEqual(settings.deviceName.utf8.count, 64)
        // limit() is what the Settings field applies as it is typed: no trimming
        XCTAssertEqual(DeviceName.limit("ab "), "ab ")
        XCTAssertEqual(DeviceName.limit(String(repeating: "你", count: 25)).count, 21)
    }
}
