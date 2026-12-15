import XCTest
@testable import Crescent

/// The per-site switch's list (docs/content-blocking.md): per Profile, by the exact host without `www.`, kept across launches, and private-tab changes that are never
/// written down.
@MainActor
final class SiteBlockingTests: XCTestCase {
    private func make() -> (SiteBlocking, UserDefaults, String) {
        let suite = "crescent-siteblocking-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        return (SiteBlocking(defaults: defaults), defaults, suite)
    }

    func testAHostIsOneSiteWithOrWithoutWwwAndInAnyCase() {
        let (blocking, _, _) = make()
        let profile = UUID()
        blocking.setOff(true, host: "WWW.Example.com", profile: profile, isPrivate: false)
        XCTAssertTrue(blocking.isOff(host: "example.com", profile: profile, isPrivate: false))
        XCTAssertTrue(blocking.isOff(host: "www.example.com", profile: profile, isPrivate: false))
        XCTAssertFalse(blocking.isOff(host: "shop.example.com", profile: profile, isPrivate: false), "a subdomain is its own site: the exact host")
        XCTAssertFalse(blocking.isOff(host: "other.github.io", profile: profile, isPrivate: false))
        XCTAssertEqual(blocking.sites[profile], ["example.com"])
    }

    func testItIsPerProfile() {
        let (blocking, _, _) = make()
        let work = UUID(), home = UUID()
        blocking.setOff(true, host: "example.com", profile: work, isPrivate: false)
        XCTAssertTrue(blocking.isOff(host: "example.com", profile: work, isPrivate: false))
        XCTAssertFalse(blocking.isOff(host: "example.com", profile: home, isPrivate: false))
        XCTAssertEqual(blocking.count, 1)
        blocking.setOff(true, host: "example.com", profile: home, isPrivate: false)
        XCTAssertEqual(blocking.count, 2)
        blocking.remove(host: "example.com", profile: work)
        XCTAssertFalse(blocking.isOff(host: "example.com", profile: work, isPrivate: false))
        XCTAssertTrue(blocking.isOff(host: "example.com", profile: home, isPrivate: false))
    }

    /// Settings lists the stored keys and removes the row it was given: removing `www.example.com` (stored for `www.www.example.com`) must not take `example.com` off instead.
    func testRemovingARowTakesOffExactlyThatStoredHost() {
        let (blocking, _, _) = make()
        let profile = UUID()
        blocking.setOff(true, host: "www.www.example.com", profile: profile, isPrivate: false)     // stored as www.example.com
        blocking.setOff(true, host: "example.com", profile: profile, isPrivate: false)
        XCTAssertEqual(blocking.sites[profile], ["example.com", "www.example.com"])
        blocking.remove(host: "www.example.com", profile: profile)
        XCTAssertEqual(blocking.sites[profile], ["example.com"], "the row that was removed, and not the other")
        blocking.remove(host: "not-there.example", profile: profile)
        XCTAssertEqual(blocking.sites[profile], ["example.com"], "a host that is not stored changes nothing")
    }

    func testItIsKeptAcrossLaunches() {
        let (blocking, defaults, _) = make()
        let profile = UUID()
        blocking.setOff(true, host: "b.example", profile: profile, isPrivate: false)
        blocking.setOff(true, host: "a.example", profile: profile, isPrivate: false)
        let again = SiteBlocking(defaults: defaults)
        XCTAssertEqual(again.sites[profile], ["a.example", "b.example"], "sorted, and still there")
        again.remove(host: "a.example", profile: profile)
        again.remove(host: "b.example", profile: profile)
        XCTAssertNil(defaults.object(forKey: "siteBlockingOff"), "nothing left, nothing written")
    }

    func testAChangeInAPrivateTabIsNeverWrittenDownAndEndsWithTheProfilesPrivateTabs() {
        let (blocking, defaults, _) = make()
        let profile = UUID(), other = UUID()
        blocking.setOff(true, host: "secret.example", profile: profile, isPrivate: true)
        XCTAssertTrue(blocking.isOff(host: "secret.example", profile: profile, isPrivate: true), "off in the private tab")
        XCTAssertFalse(blocking.isOff(host: "secret.example", profile: profile, isPrivate: false), "a normal tab is not touched")
        XCTAssertEqual(blocking.count, 0, "and it is not on the list")
        XCTAssertNil(defaults.object(forKey: "siteBlockingOff"), "never written down")

        // a site the Profile remembers: a private tab follows it, and turning it back on there lasts only for the private tabs
        blocking.setOff(true, host: "kept.example", profile: profile, isPrivate: false)
        XCTAssertTrue(blocking.isOff(host: "kept.example", profile: profile, isPrivate: true), "a private tab follows the remembered list")
        blocking.setOff(false, host: "kept.example", profile: profile, isPrivate: true)
        XCTAssertFalse(blocking.isOff(host: "kept.example", profile: profile, isPrivate: true))
        XCTAssertTrue(blocking.isOff(host: "kept.example", profile: profile, isPrivate: false), "the remembered list is as it was")

        blocking.endPrivateBrowsing(keeping: [other])           // this Profile's private tabs are all closed
        XCTAssertFalse(blocking.isOff(host: "secret.example", profile: profile, isPrivate: true), "forgotten")
        XCTAssertTrue(blocking.isOff(host: "kept.example", profile: profile, isPrivate: true), "back to following the list")
    }

    func testPrivateChangesOfAProfileThatStillHasPrivateTabsStay() {
        let (blocking, _, _) = make()
        let profile = UUID()
        blocking.setOff(true, host: "a.example", profile: profile, isPrivate: true)
        blocking.endPrivateBrowsing(keeping: [profile])
        XCTAssertTrue(blocking.isOff(host: "a.example", profile: profile, isPrivate: true))
    }

    func testClearingAProfileAndAProfileThatGoesTakeTheirSites() {
        let (blocking, defaults, _) = make()
        let a = UUID(), b = UUID(), gone = UUID()
        for profile in [a, b, gone] { blocking.setOff(true, host: "x.example", profile: profile, isPrivate: false) }
        blocking.removeAll(profiles: [a])
        XCTAssertNil(blocking.sites[a])
        XCTAssertEqual(blocking.count, 2)
        blocking.prune(keeping: [b])
        XCTAssertEqual(blocking.sites.keys.sorted { $0.uuidString < $1.uuidString }, [b])
        XCTAssertEqual(SiteBlocking(defaults: defaults).count, 1, "and it is written down")
    }

    func testNoHostIsNoSite() {
        let (blocking, _, _) = make()
        blocking.setOff(true, host: nil, profile: UUID(), isPrivate: false)
        blocking.setOff(true, host: "", profile: UUID(), isPrivate: false)
        XCTAssertEqual(blocking.count, 0)
        XCTAssertFalse(blocking.isOff(host: nil, profile: UUID(), isPrivate: false))
    }
}
