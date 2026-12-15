import Foundation
import WebKit
import XCTest
@testable import Crescent

/// A tab opened while offline used to stay blank for good: WebKit shows nothing for a page that never started, and a reload of it does
/// nothing. These tests drive a real web view at a port with no server, then bring the server up.
@MainActor
final class LoadFailureTests: XCTestCase {
    private func until(_ what: String, timeout: TimeInterval = 20, _ condition: () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(50))
        }
        XCTFail("Timed out waiting for \(what)")
    }

    /// A port nothing listens on: one a server just gave up.
    private func closedPort() async throws -> UInt16 {
        let server = try LocalServer()
        try await server.start()
        let port = server.port
        server.stop()
        try await Task.sleep(for: .milliseconds(200))
        return port
    }

    private func makeSession(_ env: AppEnvironment) throws -> (TabSession, Space) {
        let space = env.store.spaces[0]
        let tab = try XCTUnwrap(env.store.addTab(url: nil, in: space.id))
        return (try XCTUnwrap(env.engine.session(for: tab.id)), space)
    }

    func testAPageThatCouldNotLoadIsLoadedAgainByRetry() async throws {
        let env = makeEnvironment()
        let (session, space) = try makeSession(env)
        let port = try await closedPort()
        let address = URL(string: "http://127.0.0.1:\(port)/page")!

        session.load(address)
        try await until("the failure") { session.failure != nil }
        let failure = try XCTUnwrap(session.failure)
        XCTAssertEqual(failure.url, address)
        XCTAssertTrue(failure.isConnectivity, "a refused connection is the network's fault, so a retry when it is back is worth making")

        let server = try LocalServer(port: port)
        try await server.start()
        defer { server.stop() }
        XCTAssertTrue(session.retryFailedLoad())
        try await until("the page") { session.failure == nil && session.webView.title == "/page" }
        XCTAssertFalse(session.retryFailedLoad(), "there is nothing left to retry")
        await wipe(env, profile: space.profileID)
    }

    func testReloadOfAPageThatNeverLoadedLoadsItsAddress() async throws {
        let env = makeEnvironment()
        let (session, space) = try makeSession(env)
        let port = try await closedPort()
        session.load(URL(string: "http://127.0.0.1:\(port)/again")!)
        try await until("the failure") { session.failure != nil }

        // What WebKit does by itself with a page that never started: nothing.
        session.webView.reload()
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertNil(session.webView.title.flatMap { $0.isEmpty ? nil : $0 }, "a plain reload of a failed first load shows nothing (the bug)")

        let server = try LocalServer(port: port)
        try await server.start()
        defer { server.stop() }
        session.reload()
        try await until("the page") { session.failure == nil && session.webView.title == "/again" }
        await wipe(env, profile: space.profileID)
    }

    func testANavigationThatIsReplacedIsNotAFailure() async throws {
        let env = makeEnvironment()
        let (session, space) = try makeSession(env)
        let server = try LocalServer()
        try await server.start()
        defer { server.stop() }
        let port = try await closedPort()
        session.load(URL(string: "http://127.0.0.1:\(port)/slow")!)
        session.load(server.url("/second"))            // cancels the first: WebKit reports NSURLErrorCancelled for it
        try await until("the second page") { session.webView.title == "/second" }
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertNil(session.failure, "a navigation that another one replaced is not a failed page")
        await wipe(env, profile: space.profileID)
    }

    func testAFailureEndsWhenAnotherPageLoads() async throws {
        let env = makeEnvironment()
        let (session, space) = try makeSession(env)
        let server = try LocalServer()
        try await server.start()
        defer { server.stop() }
        let port = try await closedPort()
        session.load(URL(string: "http://127.0.0.1:\(port)/")!)
        try await until("the failure") { session.failure != nil }
        session.load(server.url("/ok"))
        XCTAssertNil(session.failure, "starting a load clears the old failure at once")
        try await until("the page") { session.webView.title == "/ok" }
        XCTAssertNil(session.failure)
        await wipe(env, profile: space.profileID)
    }

    func testWhichFailuresAreTheNetworks() {
        let url = URL(string: "https://example.com/a")!
        func error(_ domain: String, _ code: Int, url: URL? = url) -> NSError {
            NSError(domain: domain, code: code, userInfo: url.map { [NSURLErrorFailingURLErrorKey: $0, NSLocalizedDescriptionKey: "x"] } ?? [:])
        }
        let offline = TabSession.failure(for: error(NSURLErrorDomain, NSURLErrorNotConnectedToInternet), fallback: nil)
        XCTAssertEqual(offline?.url, url)
        XCTAssertEqual(offline?.isConnectivity, true)
        for code in [NSURLErrorCannotFindHost, NSURLErrorTimedOut, NSURLErrorNetworkConnectionLost, NSURLErrorCannotConnectToHost, NSURLErrorDNSLookupFailed] {
            XCTAssertEqual(TabSession.failure(for: error(NSURLErrorDomain, code), fallback: nil)?.isConnectivity, true, "\(code)")
        }
        // The page's own fault: a retry would give the same answer.
        let certificate = TabSession.failure(for: error(NSURLErrorDomain, NSURLErrorServerCertificateUntrusted), fallback: nil)
        XCTAssertNotNil(certificate)
        XCTAssertEqual(certificate?.isConnectivity, false)
        // Not failures of the page at all.
        XCTAssertNil(TabSession.failure(for: error(NSURLErrorDomain, NSURLErrorCancelled), fallback: nil))
        XCTAssertNil(TabSession.failure(for: error("WebKitErrorDomain", 102), fallback: nil), "the load was handed to a download or a policy decision")
        // No address in the error: the web view's own is used; with neither there is nothing to show.
        XCTAssertEqual(TabSession.failure(for: error(NSURLErrorDomain, NSURLErrorTimedOut, url: nil), fallback: url)?.url, url)
        XCTAssertNil(TabSession.failure(for: error(NSURLErrorDomain, NSURLErrorTimedOut, url: nil), fallback: nil))
    }
}
