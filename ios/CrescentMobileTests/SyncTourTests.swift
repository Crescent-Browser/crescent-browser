import XCTest
@testable import Crescent

/// The welcome's three ways of syncing (owner, 2026-12-01): who is in each diagram, that every device is on its own line to the Hub, and the timing.
final class SyncTourTests: XCTestCase {
    func testThereAreThreeWaysFromTheLeftToTheRightAndRoundAgain() {
        XCTAssertEqual(SyncRoute.allCases, [.wifi, .vpn, .cloud])
        XCTAssertEqual(SyncRoute.wifi.next, .vpn)
        XCTAssertEqual(SyncRoute.vpn.next, .cloud)
        XCTAssertEqual(SyncRoute.cloud.next, .wifi, "after the last, the first")
        XCTAssertEqual(Set(SyncRoute.allCases.map(\.tabTitle)).count, 3, "three different toggles")
        XCTAssertEqual(Set(SyncRoute.allCases.map(\.key)).count, 3)
    }

    func testOnTheWifiAndThroughAVpnTheHubIsTheDesktopWithALaptopAPhoneAndATablet() {
        for route in [SyncRoute.wifi, .vpn] {
            let diagram = SyncDiagram.of(route)
            XCTAssertEqual(diagram.hub, .desktop)
            XCTAssertEqual(diagram.spokes, [.laptop, .phone, .tablet])
        }
    }

    func testInTheCloudTheHubIsTheCloudAndTheDesktopIsOneOfFourDevices() {
        let diagram = SyncDiagram.of(.cloud)
        XCTAssertEqual(diagram.hub, .cloud)
        XCTAssertEqual(diagram.spokes, [.desktop, .laptop, .phone, .tablet])
    }

    func testEveryDeviceIsOnItsOwnLineStraightToTheHub() {
        for route in SyncRoute.allCases {
            let diagram = SyncDiagram.of(route)
            XCTAssertEqual(diagram.lines.count, diagram.spokes.count, "\(route): one line for each device")
            XCTAssertEqual(diagram.lines.map(\.from), diagram.spokes)
            XCTAssertTrue(diagram.lines.allSatisfy { $0.to == diagram.hub }, "\(route): every line ends at the Hub, not at another device")
            XCTAssertFalse(diagram.spokes.contains(diagram.hub), "the Hub is not also one of its own devices")
        }
    }

    func testThePlacesAreInsideTheDiagramAndNoTwoDevicesShareOne() {
        for route in SyncRoute.allCases {
            let diagram = SyncDiagram.of(route)
            let all = [diagram.hub] + diagram.spokes
            let points = all.map(diagram.position(of:))
            for point in points { XCTAssertTrue((0.0...1.0).contains(Double(point.x)) && (0.0...1.0).contains(Double(point.y)), "\(route): \(point)") }
            XCTAssertEqual(Set(points.map { "\($0.x),\($0.y)" }).count, points.count, "\(route): no two on the same place")
            XCTAssertEqual(diagram.position(of: diagram.hub).x, 0.5, "the Hub is in the middle")
        }
    }

    func testEachWayIsSaidInItsOwnWords() {
        XCTAssertTrue(SyncRoute.wifi.text.contains("Wi‑Fi"))
        XCTAssertTrue(SyncRoute.vpn.text.contains("Tailscale"))
        XCTAssertTrue(SyncRoute.cloud.tag.contains("We host it"), "the cloud is the one we run")
        // (App Store: the app names no price and asks nobody to buy anything, and Crescent Cloud is open)
        for route in SyncRoute.allCases {
            for words in [route.tag, route.text, route.spoken] {
                for never in ["Paid", "coming soon", "Buy", "Subscribe", "price", "$", "€", "£"] {
                    XCTAssertFalse(words.localizedCaseInsensitiveContains(never), "\(route): \(words)")
                }
            }
        }
        XCTAssertTrue(SyncRoute.vpn.isTunnel)
        XCTAssertFalse(SyncRoute.wifi.isTunnel || SyncRoute.cloud.isTunnel)
        for route in SyncRoute.allCases { XCTAssertFalse(route.spoken.isEmpty) }
    }

    func testEachDiagramStaysForTheSameShortTimeAndTheBarFillsBetweenZeroAndOne() {
        XCTAssertGreaterThanOrEqual(SyncTour.seconds, 3)
        XCTAssertLessThanOrEqual(SyncTour.seconds, 8, "a few seconds")
        XCTAssertEqual(SyncTour.progress(elapsed: 0), 0)
        XCTAssertEqual(SyncTour.progress(elapsed: SyncTour.seconds / 2), 0.5, accuracy: 0.0001)
        XCTAssertEqual(SyncTour.progress(elapsed: SyncTour.seconds), 1)
        XCTAssertEqual(SyncTour.progress(elapsed: 999), 1, "never past the end")
        XCTAssertEqual(SyncTour.progress(elapsed: -3), 0, "never before the start")
    }

    /// The welcome moon is still with Reduce Motion, in Low Power Mode and in the background, and floats or tilts otherwise. It was read from `scenePhase`, which is
    /// not kept up to date in the UIKit-hosted screens, so it never moved (owner, 2026-12-01).
    func testTheMoonIsStillOnlyForTheseThreeReasons() {
        XCTAssertFalse(PrismMark.isStill(reduceMotion: false, lowPower: false, inBackground: false))
        XCTAssertTrue(PrismMark.isStill(reduceMotion: true, lowPower: false, inBackground: false))
        XCTAssertTrue(PrismMark.isStill(reduceMotion: false, lowPower: true, inBackground: false))
        XCTAssertTrue(PrismMark.isStill(reduceMotion: false, lowPower: false, inBackground: true))
    }
}
