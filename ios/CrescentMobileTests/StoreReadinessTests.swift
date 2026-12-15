import UIKit
import XCTest
@testable import Crescent

/// Facts App Review and Apple's default-browser entitlement form check, read from the built app.
final class StoreReadinessTests: XCTestCase {
    private var info: [String: Any] { Bundle(for: AppEnvironment.self).infoDictionary ?? [:] }

    /// "Change App Icon" lists every icon in branding/app-icons/icons.json; each must exist, or the rows are dead.
    func testEveryIconOfferedInSettingsIsDeclared() {
        let icons = info["CFBundleIcons"] as? [String: Any]
        let alternates = (icons?["CFBundleAlternateIcons"] as? [String: Any]) ?? [:]
        for choice in AppIconSheet.icons {
            XCTAssertNotNil(UIImage(named: choice.preview, in: Bundle(for: AppEnvironment.self), with: nil), "\(choice.label) has a picture on the shelf")
            guard let name = choice.name else { continue }
            XCTAssertNotNil(alternates[name], "Alternate icon \(name) is not in Info.plist")
        }
    }

    /// The shelf is generated from the shared list: the main icon first, no name or alternate twice, and project.yml declares each alternate.
    func testTheShelfHasTheMainIconFirstAndNoRepeats() {
        let icons = AppIconSheet.icons
        XCTAssertNil(icons.first?.name, "the main icon comes first")
        XCTAssertEqual(icons.first?.label, "Prism")
        XCTAssertEqual(Set(icons.map(\.label)).count, icons.count, "no name twice")
        XCTAssertEqual(Set(icons.map(\.preview)).count, icons.count, "no picture twice")
        XCTAssertEqual(icons.compactMap(\.name).count, icons.count - 1, "every other icon is an alternate")
        XCTAssertTrue(icons.allSatisfy { !$0.meaning.isEmpty }, "each icon says what it stands for")
    }

    /// Apple's Default Browser Entitlement form: none of these keys may be present.
    func testNoUsageKeysThatTheDefaultBrowserFormForbids() {
        let forbidden = ["NSPhotoLibraryUsageDescription", "NSLocationAlwaysUsageDescription",
                         "NSLocationAlwaysAndWhenInUseUsageDescription", "NSHomeKitUsageDescription",
                         "NSBluetoothAlwaysUsageDescription", "NSHealthShareUsageDescription", "NSHealthUpdateUsageDescription"]
        for key in forbidden { XCTAssertNil(info[key], "\(key) must not be in Info.plist") }
    }

    /// Associated domains are an entitlement, not an Info.plist key: the entitlements of the app and of the Share extension are what is read.
    func testNoAssociatedDomainsAreDeclaredForUniversalLinks() throws {
        let ios = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
        for path in ["CrescentMobile/Resources/CrescentMobile.entitlements", "ShareExtension/CrescentShare.entitlements"] {
            let entitlements = try XCTUnwrap(NSDictionary(contentsOf: ios.appendingPathComponent(path)) as? [String: Any], "\(path) is readable")
            XCTAssertNil(entitlements["com.apple.developer.associated-domains"], "\(path) declares no Universal Link domains")
            XCTAssertEqual(entitlements["com.apple.security.application-groups"] as? [String], ["group.com.crescentbrowser.ios"], "(control) \(path) was read, and shares the App Group")
        }
        XCTAssertNil(info["com.apple.developer.associated-domains"], "and the key is not in Info.plist either")
    }

    func testBackgroundTaskAndBonjourDeclarationsMatchTheCode() {
        XCTAssertEqual(info["BGTaskSchedulerPermittedIdentifiers"] as? [String], [BackgroundSync.identifier])
        XCTAssertEqual(info["NSBonjourServices"] as? [String], ["_crescent-hub._tcp"])
        XCTAssertNotNil(info["NSLocalNetworkUsageDescription"])
    }

    /// Every required-reason API the app calls is declared (App Store validation): the carry gesture reads `ProcessInfo.systemUptime` (system boot time, to measure the
    /// time between two events in the app).
    func testPrivacyManifestDeclaresTheRequiredReasonAPIsTheAppUses() throws {
        let url = try XCTUnwrap(Bundle(for: AppEnvironment.self).url(forResource: "PrivacyInfo", withExtension: "xcprivacy"))
        let manifest = try XCTUnwrap(NSDictionary(contentsOf: url) as? [String: Any])
        let accessed = try XCTUnwrap(manifest["NSPrivacyAccessedAPITypes"] as? [[String: Any]])
        var reasons: [String: Set<String>] = [:]
        for entry in accessed { reasons[entry["NSPrivacyAccessedAPIType"] as? String ?? ""] = Set(entry["NSPrivacyAccessedAPITypeReasons"] as? [String] ?? []) }
        XCTAssertEqual(reasons["NSPrivacyAccessedAPICategoryUserDefaults"], ["CA92.1", "1C8F.1"])
        XCTAssertEqual(reasons["NSPrivacyAccessedAPICategorySystemBootTime"], ["35F9.1"], "systemUptime is read by the sidebar's carry gesture")
        XCTAssertEqual(reasons.count, 2, "and nothing else is declared that the app does not use")
    }

    func testPrivacyManifestIsBundledAndDeclaresNoTracking() throws {
        let url = try XCTUnwrap(Bundle(for: AppEnvironment.self).url(forResource: "PrivacyInfo", withExtension: "xcprivacy"))
        let manifest = try XCTUnwrap(NSDictionary(contentsOf: url) as? [String: Any])
        XCTAssertEqual(manifest["NSPrivacyTracking"] as? Bool, false)
        XCTAssertEqual((manifest["NSPrivacyTrackingDomains"] as? [Any])?.count, 0)
        // The Crescent account (sign-in, Settings › Crescent Account): name, email and user ID, linked, for App Functionality only.
        let collected = try XCTUnwrap(manifest["NSPrivacyCollectedDataTypes"] as? [[String: Any]])
        XCTAssertEqual(Set(collected.compactMap { $0["NSPrivacyCollectedDataType"] as? String }),
                       ["NSPrivacyCollectedDataTypeName", "NSPrivacyCollectedDataTypeEmailAddress", "NSPrivacyCollectedDataTypeUserID"])
        for entry in collected {
            XCTAssertEqual(entry["NSPrivacyCollectedDataTypeLinked"] as? Bool, true)
            XCTAssertEqual(entry["NSPrivacyCollectedDataTypeTracking"] as? Bool, false)
            XCTAssertEqual(entry["NSPrivacyCollectedDataTypePurposes"] as? [String], ["NSPrivacyCollectedDataTypePurposeAppFunctionality"])
        }
    }
}
