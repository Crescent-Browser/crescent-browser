import CrescentCore
import XCTest
@testable import Crescent

/// Which address a sync pass tries first. The owner's iPhone (2026-11-26) took about 20 seconds to reach its computer after airplane mode and about 30
/// after the computer came back, because the pass started at the last address it had *tried* (the tailnet address, with Tailscale off, which does not
/// answer) instead of the one that last *answered*.
final class SyncRouteOrderTests: XCTestCase {
    private let lan = HubEndpoint(host: "192.168.18.73", port: 8788)
    private let tailnet = HubEndpoint(host: "100.101.200.7", port: 8787)
    private let other = HubEndpoint(host: "10.0.0.4", port: 7443)

    func testTheAddressThatLastAnsweredComesFirstWhateverWasTriedLast() {
        XCTAssertEqual(SyncEngine.routes(verified: lan, current: tailnet, saved: [tailnet]), [lan, tailnet], "the dead one was the last tried, and is now last")
    }

    func testWithoutOneThatAnsweredTheOneInUseComesFirstAsBefore() {
        XCTAssertEqual(SyncEngine.routes(verified: nil, current: tailnet, saved: [other, tailnet]), [tailnet, other])
        XCTAssertEqual(SyncEngine.routes(verified: nil, current: nil, saved: [other]), [other])
        XCTAssertEqual(SyncEngine.routes(verified: nil, current: nil, saved: []), [])
    }

    func testNoAddressIsTriedTwiceAndAllAreKept() {
        XCTAssertEqual(SyncEngine.routes(verified: lan, current: lan, saved: [lan, tailnet, other]), [lan, tailnet, other])
        XCTAssertEqual(SyncEngine.routes(verified: lan, current: other, saved: [tailnet]), [lan, other, tailnet])
    }

    /// After a pass the client goes back to where the Hub last answered, unless the pass reached it, or the phone was disconnected meanwhile.
    func testAfterAPassThatReachedNothingTheClientGoesBackToWhereTheHubLastAnswered() {
        XCTAssertEqual(SyncEngine.endpointAfterPass(reached: false, verified: lan, sameGeneration: true), lan, "a failed or a cancelled pass")
        XCTAssertNil(SyncEngine.endpointAfterPass(reached: true, verified: lan, sameGeneration: true), "it reached the Hub: it is where it should be")
        XCTAssertNil(SyncEngine.endpointAfterPass(reached: false, verified: lan, sameGeneration: false), "disconnected meanwhile: not undone")
        XCTAssertNil(SyncEngine.endpointAfterPass(reached: false, verified: nil, sameGeneration: true), "nowhere has answered yet")
    }
}
