import XCTest
@testable import Crescent

final class URLResolverTests: XCTestCase {
    private let google = SearchEngine.engine("google")

    private struct Fixture: Decodable {
        let input: String
        let kind: AddressIntent.Kind
        let addedScheme: String?
        let target: String?
        let lookup: Bool
        let exactSearch: Bool
        let safe: Bool?

        enum CodingKeys: String, CodingKey { case input, kind, addedScheme, target, lookup, exactSearch, safe }

        init(from decoder: Decoder) throws {
            let fields = try decoder.container(keyedBy: CodingKeys.self)
            input = try fields.decode(String.self, forKey: .input)
            kind = try fields.decode(AddressIntent.Kind.self, forKey: .kind)
            addedScheme = try fields.decode(String?.self, forKey: .addedScheme)
            target = try fields.decode(String?.self, forKey: .target)
            lookup = try fields.decode(Bool.self, forKey: .lookup)
            exactSearch = try fields.decode(Bool.self, forKey: .exactSearch)
            safe = try fields.decodeIfPresent(Bool.self, forKey: .safe)
        }
    }

    func testProductionClassifierMatchesSharedAddressFixture() throws {
        let file = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "address-intent", withExtension: "json"))
        let cases = try JSONDecoder().decode([Fixture].self, from: Data(contentsOf: file))
        XCTAssertGreaterThanOrEqual(cases.count, 60)
        XCTAssertEqual(Set(cases.map(\.input)).count, cases.count)
        for fixture in cases {
            let value = AddressIntent.classify(fixture.input)
            let label = String(reflecting: fixture.input)
            XCTAssertEqual(value.kind, fixture.kind, label)
            XCTAssertEqual(value.addedScheme, fixture.addedScheme, label)
            XCTAssertEqual(value.target, fixture.target, label)
            XCTAssertEqual(value.lookup, fixture.lookup, label)
            XCTAssertEqual(value.exactSearch, fixture.exactSearch, label)
            if let safe = fixture.safe { XCTAssertEqual(AddressIntent.isSafeSearchText(fixture.input), safe, label) }
            let resolved = URLResolver.resolve(fixture.input, searchEngine: google)
            switch fixture.kind {
            case .url:
                XCTAssertEqual(resolved?.absoluteString, fixture.target?.hasPrefix("chrome:") == true ? nil : fixture.target, label)
            case .search:
                XCTAssertEqual(URLComponents(url: try XCTUnwrap(resolved), resolvingAgainstBaseURL: false)?
                    .queryItems?.first?.value, fixture.target, label)
            case .empty, .blocked:
                XCTAssertNil(resolved, label)
            }
        }
    }

    func testAddressesBecomeURLs() {
        XCTAssertEqual(URLResolver.resolve("example.com", searchEngine: google)?.absoluteString, "https://example.com/")
        XCTAssertEqual(URLResolver.resolve("  https://a.example/x?y=1 ", searchEngine: google)?.absoluteString, "https://a.example/x?y=1")
        XCTAssertEqual(URLResolver.resolve("localhost:3000/app", searchEngine: google)?.absoluteString, "https://localhost:3000/app")
        XCTAssertEqual(URLResolver.resolve("192.168.1.2:8080", searchEngine: google)?.host, "192.168.1.2")
        XCTAssertEqual(URLResolver.resolve("sub.domain.co.uk/path", searchEngine: google)?.host, "sub.domain.co.uk")
    }

    func testTextBecomesASearchWithTheChosenEngine() throws {
        let url = try XCTUnwrap(URLResolver.resolve("best pizza & wine", searchEngine: SearchEngine.engine("duckduckgo")))
        XCTAssertEqual(url.host, "duckduckgo.com")
        XCTAssertEqual(URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems?.first?.value, "best pizza & wine")
        XCTAssertNotNil(URLResolver.resolve("swift", searchEngine: google), "A single word is a search, not a host")
        XCTAssertNotNil(URLResolver.resolve("what is 1.5 times 2", searchEngine: google)?.host?.contains("google"))
        XCTAssertNil(URLResolver.resolve("   ", searchEngine: google))
    }

    func testVersionNumbersAreNotHosts() {
        XCTAssertEqual(URLResolver.resolve("1.2.3", searchEngine: google)?.host, "www.google.com")
        XCTAssertEqual(URLResolver.resolve("file.txt", searchEngine: google)?.host, "file.txt", "A dotted name with letters is treated as a host")
    }

    func testDisplayHostDropsWWW() {
        XCTAssertEqual(URLResolver.displayHost(URL(string: "https://www.example.com/a")), "example.com")
        XCTAssertEqual(URLResolver.displayHost(nil), "")
    }
}
