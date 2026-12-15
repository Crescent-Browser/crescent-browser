import XCTest
@testable import Crescent

final class ZipArchiveTests: XCTestCase {
    func testStoredAndDeflatedEntriesRoundTrip() throws {
        let big = Data(String(repeating: "crescent ", count: 500).utf8)
        let zip = Fixtures.zip([
            .init(name: "manifest.json", data: Data("{}".utf8)),
            .init(name: "js/content.js", data: big, deflate: true),
            .init(name: "empty.txt", data: Data()),
        ])
        let archive = try ZipArchive(data: zip)
        XCTAssertEqual(archive.entries.map(\.name), ["manifest.json", "js/content.js", "empty.txt"])
        XCTAssertEqual(try archive.data(named: "js/content.js"), big)
        XCTAssertEqual(try archive.data(named: "manifest.json"), Data("{}".utf8))
        let dir = makeTempDirectory()
        try archive.extract(to: dir)
        XCTAssertEqual(try Data(contentsOf: dir.appendingPathComponent("js/content.js")), big)
    }

    func testPathsThatEscapeAreRefused() {
        for name in ["../evil.js", "a/../../evil.js", "/etc/passwd", "a\\b.js", "./x.js", "a//b.js"] {
            let zip = Fixtures.zip([.init(name: name, data: Data("x".utf8))])
            XCTAssertThrowsError(try ZipArchive(data: zip), name) { error in
                XCTAssertEqual(error as? ZipArchive.ZipError, .unsafePath(name))
            }
        }
    }

    func testSymbolicLinksAreRefused() {
        let zip = Fixtures.zip([.init(name: "link", data: Data("/etc/passwd".utf8), unixMode: 0o120777)])
        XCTAssertThrowsError(try ZipArchive(data: zip))
    }

    func testCorruptedDataFailsTheChecksum() throws {
        var zip = Fixtures.zip([.init(name: "a.txt", data: Data("hello world".utf8))])
        let at = zip.range(of: Data("hello world".utf8))!.lowerBound
        zip[at] ^= 0xFF
        let archive = try ZipArchive(data: zip)
        XCTAssertThrowsError(try archive.contents(of: archive.entries[0]))
    }

    func testGarbageIsNotAnArchive() {
        XCTAssertThrowsError(try ZipArchive(data: Data("not a zip at all, just text".utf8)))
        XCTAssertThrowsError(try ZipArchive(data: Data()))
    }

    func testDeclaredSizeBeyondTheLimitIsRefusedBeforeInflating() {
        var zip = Fixtures.zip([.init(name: "big.bin", data: Data(repeating: 1, count: 16))])
        // Rewrite the uncompressed size in the central directory to 1 GB.
        let eocd = zip.range(of: Data([0x50, 0x4b, 0x05, 0x06]), options: .backwards)!.lowerBound
        let directoryOffset = Int(zip[eocd + 16]) | Int(zip[eocd + 17]) << 8 | Int(zip[eocd + 18]) << 16
        let sizeField = directoryOffset + 24
        zip.replaceSubrange(sizeField..<(sizeField + 4), with: [0x00, 0x00, 0x00, 0x40])
        XCTAssertThrowsError(try ZipArchive(data: zip)) { XCTAssertEqual($0 as? ZipArchive.ZipError, .tooLarge) }
    }
}

final class CRXPackageTests: XCTestCase {
    private let manifest = Data(#"{"manifest_version":3,"name":"T","version":"1.0"}"#.utf8)
    private lazy var zip = Fixtures.zip([.init(name: "manifest.json", data: manifest, deflate: true)])

    func testAValidRSASignedPackageOpensUnderItsID() throws {
        let keys = Fixtures.rsaKeys()
        let crx = Fixtures.crx3(zip: zip, signer: keys)
        let package = try CRXPackage(data: crx, expectedID: keys.id)
        XCTAssertEqual(package.extensionID, keys.id)
        XCTAssertEqual(try package.archive.data(named: "manifest.json"), manifest)
        XCTAssertTrue(CRXPackage.isValidID(keys.id))
    }

    func testAValidECDSASignedPackageOpens() throws {
        let keys = Fixtures.ecKeys()
        let crx = Fixtures.crx3(zip: zip, signer: keys, ecdsa: true)
        XCTAssertEqual(try CRXPackage(data: crx, expectedID: keys.id).extensionID, keys.id)
    }

    func testAPackageForAnotherIDIsRefused() throws {
        let keys = Fixtures.rsaKeys()
        let other = Fixtures.rsaKeys()
        let crx = Fixtures.crx3(zip: zip, signer: keys)
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: other.id)) { error in
            guard case CRXPackage.CRXError.idMismatch = error else { return XCTFail("\(error)") }
        }
    }

    func testTamperingWithTheArchiveBreaksTheSignature() throws {
        let keys = Fixtures.rsaKeys()
        var crx = Fixtures.crx3(zip: zip, signer: keys)
        crx[crx.count - 40] ^= 0x01     // inside the ZIP
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: keys.id)) { XCTAssertEqual($0 as? CRXPackage.CRXError, .badSignature) }
    }

    func testAKeyThatDoesNotOwnTheDeclaredIDIsRefused() throws {
        // An attacker signs with their own key but declares the victim's ID in the header.
        let victim = Fixtures.rsaKeys()
        let attacker = Fixtures.rsaKeys()
        let crx = Fixtures.crx3(zip: zip, signer: attacker, idKey: victim)
        XCTAssertThrowsError(try CRXPackage(data: crx, expectedID: victim.id)) { XCTAssertEqual($0 as? CRXPackage.CRXError, .noPublisherKey) }
    }

    func testNotACRXAndOldVersionsAreRefused() {
        XCTAssertThrowsError(try CRXPackage(data: Data("PK\u{3}\u{4}....................".utf8), expectedID: String(repeating: "a", count: 32)))
        var v2 = Data("Cr24".utf8); v2.append(le32: 2); v2.append(le32: 4); v2.append(Data(repeating: 0, count: 40))
        XCTAssertThrowsError(try CRXPackage(data: v2, expectedID: String(repeating: "a", count: 32))) {
            XCTAssertEqual($0 as? CRXPackage.CRXError, .unsupportedVersion(2))
        }
    }

    func testIDValidation() {
        XCTAssertTrue(CRXPackage.isValidID("abcdefghijklmnopabcdefghijklmnop"))
        XCTAssertFalse(CRXPackage.isValidID("abcdefghijklmnopabcdefghijklmnoq"))
        XCTAssertFalse(CRXPackage.isValidID("short"))
        XCTAssertFalse(CRXPackage.isValidID(String(repeating: "A", count: 32)))
    }
}
