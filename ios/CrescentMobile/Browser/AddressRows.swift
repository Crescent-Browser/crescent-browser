// Copyright 2026 Crescent Authors. MIT License.
import Foundation

struct EntryContext: Hashable, Sendable {
    let profileID: UUID
    let dataSetID: URL
    let isPrivate: Bool
    let engine: SearchEngine
    let mode: Mode

    enum Mode: Hashable, Sendable {
        case newTab(UUID), newPrivate, edit(UUID)
    }
}

/// A paste holds back live suggestions for the whole draft until the field is empty.
struct AddressDraftEdits {
    private var hasPastedText = false
    private(set) var requestID: UUID?

    mutating func edit(_ text: String, marked: Bool, pasted: Bool) {
        if text.isEmpty { hasPastedText = false }
        else if pasted { hasPastedText = true }
        requestID = text.isEmpty || marked || hasPastedText ? nil : UUID()
    }

    mutating func cancelRequest() { requestID = nil }
}

enum SearchTerms {
    static func key(_ text: String) -> String {
        text.split(whereSeparator: \.isWhitespace).joined(separator: " ")
            .folding(options: .caseInsensitive, locale: Locale(identifier: "en_US_POSIX"))
            .precomposedStringWithCanonicalMapping
    }

    static func match(_ query: String, in terms: String) -> Range<String.Index>? {
        let prefix = key(query)
        guard !prefix.isEmpty else { return nil }
        var start = terms.startIndex
        while start < terms.endIndex {
            let atBoundary = start == terms.startIndex || terms[terms.index(before: start)].isWhitespace ||
                terms[terms.index(before: start)].isPunctuation
            if atBoundary {
                var end = start
                while end < terms.endIndex {
                    terms.formIndex(after: &end)
                    let folded = key(String(terms[start..<end]))
                    if folded == prefix { return start..<end }
                    if !prefix.hasPrefix(folded) { break }
                }
            }
            terms.formIndex(after: &start)
        }
        return nil
    }

    static func safe(_ text: String) -> Bool {
        !key(text).isEmpty && text.count <= 128 && AddressIntent.isSafeSearchText(text)
    }
}

struct AddressRow: Identifiable {
    enum Action {
        case open(URL), search(String), completion(String, Source, Range<String.Index>), node(UUID)
    }
    enum Source: String { case earlier, provider }
    struct ID: Hashable { let role: String; let target: String; let context: EntryContext }

    let id: ID
    let text: String
    let action: Action

    static func build(text: String, intent: AddressIntent, earlier: [String], provider: [String],
                      nodes: [Node], context: EntryContext) -> [AddressRow] {
        guard intent.kind != .blocked, intent.kind != .url || intent.navigationURL != nil else { return [] }
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        func row(_ role: String, target: String, display: String, _ action: Action) -> AddressRow {
            AddressRow(id: .init(role: role, target: target, context: context), text: display, action: action)
        }
        var rows: [AddressRow] = []
        if let url = intent.navigationURL {
            var display = trimmed
            if intent.hasUserinfo, var parts = URLComponents(url: url, resolvingAgainstBaseURL: false) {
                parts.user = nil
                parts.password = nil
                display = parts.string ?? "Web address"
            }
            rows.append(row("open", target: url.absoluteString, display: display, .open(url)))
        }
        if intent.exactSearch {
            rows.append(row("search", target: SearchTerms.key(trimmed), display: trimmed, .search(trimmed)))
        }
        if intent.exactSearch, SearchTerms.safe(trimmed) {
            var seen: Set<String> = [SearchTerms.key(trimmed)]
            let candidates = earlier.map { ($0, Source.earlier) } + provider.map { ($0, .provider) }
            var count = 0
            for (terms, source) in candidates {
                guard count < 4 else { break }
                guard SearchTerms.safe(terms), let match = SearchTerms.match(trimmed, in: terms),
                      seen.insert(SearchTerms.key(terms)).inserted else { continue }
                // An identical keyword keeps its identity if its source changes.
                rows.append(row("completion", target: SearchTerms.key(terms), display: terms, .completion(terms, source, match)))
                count += 1
            }
        }
        rows += nodes.prefix(6).map { row("node", target: $0.id.uuidString, display: $0.displayTitle, .node($0.id)) }
        return rows
    }
}
