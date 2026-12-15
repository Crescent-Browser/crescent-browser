// Copyright 2026 Crescent Authors. MIT License.
import Foundation

struct AddressIntent: Equatable {
    enum Kind: String, Decodable { case empty, blocked, url, search }

    let kind: Kind
    let target: String?
    let addedScheme: String?
    let lookup: Bool
    let exactSearch: Bool
    let hasUserinfo: Bool

    var navigationURL: URL? {
        guard kind == .url, let target,
              let url = URL(string: target, encodingInvalidCharacters: false),
              let scheme = url.scheme, ["http", "https", "about"].contains(scheme) else { return nil }
        return url
    }

    static func classify(_ text: String) -> Self {
        let length = text.utf8.count
        let result = text.withCString { CrescentClassifyAddress($0, length) }
        defer { CrescentFreeAddressDecision(result) }
        let kind: Kind = switch result.kind {
        case CrescentAddressEmpty: .empty
        case CrescentAddressURL: .url
        case CrescentAddressSearch: .search
        default: .blocked
        }
        return Self(kind: kind, target: result.target.map { String(cString: $0) },
                    addedScheme: result.added_https ? "https" : nil, lookup: result.lookup,
                    exactSearch: result.exact_search, hasUserinfo: result.has_userinfo)
    }

    static func isSafeSearchText(_ text: String) -> Bool {
        let length = text.utf8.count
        return text.withCString { CrescentIsSafeSearchText($0, length) }
    }
}
