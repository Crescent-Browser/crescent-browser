// Copyright 2026 Crescent Authors. MIT License.
import SwiftUI
import UIKit

struct AddressEntryView: View {
    let environment: AppEnvironment
    let state: WindowState
    let profileID: UUID
    let isPrivate: Bool
    let mode: EntryContext.Mode
    let initialText: String
    let destination: Space?
    let focusOnAppear: Bool
    let isValid: () -> Bool
    let onSubmit: (URL, String?, EntryContext) -> Void
    let onSelectTab: (UUID) -> Void
    let onCancel: () -> Void

    @State private var text = ""
    @State private var didSeed = false
    @State private var focused = false
    @State private var selected: AddressRow.ID?
    @State private var didSubmit = false
    @State private var composed = false
    @State private var edits = AddressDraftEdits()
    @State private var online: [String] = []
    @State private var onlineResponse: OnlineRequest?
    @State private var visitedIcon: UIImage?
    @State private var iconResponse: IconRequest?
    @State private var earlier: [String] = []
    @State private var earlierRequest: EarlierRequest?
    @ScaledMetric(relativeTo: .title2) private var fieldHeight = 56

    private struct EarlierRequest: Equatable {
        let context: EntryContext
        let text: String
        let generation: Int
    }

    private struct IconRequest: Equatable {
        let page: URL
        let generation: Int
    }

    private struct OnlineRequest: Equatable, Sendable {
        let context: EntryContext
        let text: String
        let edit: UUID
    }

    private var onlineRequest: OnlineRequest? {
        let settings = environment.settings
        guard let userEdit = edits.requestID, focused, !composed, !didSubmit, isValid(),
              settings.searchEngineID == context.engine.id,
              settings.searchSuggestions, !isPrivate || settings.privateSearchSuggestions,
              UIApplication.shared.applicationState == .active else { return nil }
        return .init(context: context, text: text, edit: userEdit)
    }

    private var context: EntryContext {
        .init(profileID: profileID, dataSetID: environment.addressDataSet, isPrivate: isPrivate,
              engine: environment.settings.searchEngine, mode: mode)
    }

    private var historyRequest: EarlierRequest? {
        guard !isPrivate, !composed, !didSubmit, isValid(), SearchTerms.safe(text) else { return nil }
        return .init(context: context, text: text, generation: environment.addressStorageVersions.search(profileID))
    }

    private var intent: AddressIntent { AddressIntent.classify(text) }

    private var requestedIcon: IconRequest? {
        guard !isPrivate, !composed, !didSubmit, isValid(), intent.exactSearch,
              let page = intent.navigationURL else { return nil }
        return .init(page: page, generation: environment.addressStorageVersions.icon(profileID))
    }

    private var nodes: [Node] {
        let store = environment.store
        let needle = SearchTerms.key(text)
        guard isValid() else { return [] }
        let opened = isPrivate ? store.privateTabs.filter { $0.profileID == profileID } : store.phoneTabs()
        if needle.isEmpty {
            return Array(opened.filter { $0.url != nil && $0.id != state.activeNodeID }
                .sorted { $0.lastActiveAt > $1.lastActiveAt }.prefix(4))
        }
        guard needle.count >= 2 else { return [] }
        let choices = isPrivate ? opened : opened + store.nodes.filter { $0.isPage && $0.section != .today }
        var seen = Set<UUID>()
        return choices.filter { node in
            seen.insert(node.id).inserted && (SearchTerms.key(node.displayTitle).contains(needle) ||
                SearchTerms.key(node.url?.absoluteString ?? "").contains(needle))
        }
    }

    private var rows: [AddressRow] {
        guard !composed, isValid() else { return [] }
        return AddressRow.build(text: text, intent: intent,
                                earlier: earlierRequest == historyRequest ? earlier : [],
                                provider: onlineResponse == onlineRequest ? online : [],
                                nodes: nodes, context: context)
    }

    var body: some View {
        VStack(spacing: 0) {
            if let destination, let label = environment.store.placeLabel(ofSpace: destination) {
                HStack(spacing: 8) {
                    SpaceBadge(space: destination, size: 20)
                    Text("New tab in \(label)").font(.footnote.weight(.semibold)).foregroundStyle(Prism.ink1)
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 20)
                .padding(.top, 12)
                .accessibilityElement(children: .combine)
                .accessibilityIdentifier("newTabDestination")
            } else if isPrivate {
                Text(mode == .newPrivate ? "New Private Tab" : "Private Browsing").font(.footnote.weight(.semibold)).foregroundStyle(Prism.ink1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 20).padding(.top, 12)
            }
            field
                .padding(.horizontal, 16)
                .padding(.top, destination == nil && !isPrivate ? 16 : 8)
                .padding(.bottom, 4)
            ScrollViewReader { reader in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        if !composed && (intent.kind == .blocked || (intent.kind == .url && intent.navigationURL == nil)) {
                            Text("This text can’t be opened or searched.").foregroundStyle(Prism.ink1).padding(20)
                        }
                        ForEach(rows) { row in
                            if row.id.role == "node", row.id == rows.first(where: { $0.id.role == "node" })?.id, !text.isEmpty {
                                Text("Tabs and pins").font(.footnote.weight(.semibold)).foregroundStyle(Prism.ink1)
                                    .accessibilityAddTraits(.isHeader).padding(.horizontal, 20).padding(.vertical, 6)
                            }
                            rowButton(row)
                        }
                    }
                }
                .scrollDismissesKeyboard(.never)
                .onChange(of: selected) { _, id in if let id { reader.scrollTo(id) } }
            }
        }
        #if DEBUG
        .overlay(alignment: .bottomTrailing) {
            if UITestHooks.countsSuggestions {
                Text(String(UITestHooks.suggestionRequests.count))
                    .accessibilityIdentifier("suggestionRequests")
            }
        }
        #endif
        .background(Prism.void3.opacity(0.96).ignoresSafeArea())
        .preferredColorScheme(.dark)
        .onAppear {
            guard !didSeed else { return }
            didSeed = true
            text = initialText
            focused = focusOnAppear
            if !initialText.isEmpty {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) {
                    UIApplication.shared.sendAction(#selector(UIResponder.selectAll(_:)), to: nil, from: nil, for: nil)
                }
            }
        }
        .onChange(of: isValid()) { _, valid in if !valid { onCancel() } }
        .onChange(of: rows.map(\.id)) { _, ids in
            if let selected, !ids.contains(selected) { self.selected = nil }
        }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.willResignActiveNotification)) { _ in cancelOnline() }
        .onChange(of: context) { _, _ in cancelOnline() }
        .onChange(of: environment.settings.searchSuggestions) { _, _ in cancelOnline() }
        .onChange(of: environment.settings.privateSearchSuggestions) { _, _ in cancelOnline() }
        .task(id: onlineRequest) {
            guard let request = onlineRequest else { return }
            let client = environment.suggestionClient
            let values = await client.suggestions(for: request.text, engine: request.context.engine) {
                await MainActor.run { onlineRequest == request }
            }
            guard !Task.isCancelled, onlineRequest == request else { return }
            onlineResponse = request
            online = values
        }
        .task(id: requestedIcon) {
            visitedIcon = nil
            iconResponse = nil
            guard let request = requestedIcon else { return }
            let bytes = await environment.visitedIcons.cachedIcon(for: request.page, context: context, now: Date(),
                                                                   generation: request.generation)
            guard !Task.isCancelled, requestedIcon == request else { return }
            if let bytes, let bitmap = UIImage(data: bytes) {
                visitedIcon = bitmap
                iconResponse = request
            }
        }
        .task(id: historyRequest) {
            guard let request = historyRequest else {
                earlier = []
                earlierRequest = nil
                return
            }
            let matches = await environment.earlierSearches.matches(request.text, context: request.context, limit: 4, generation: request.generation)
            guard !Task.isCancelled, historyRequest == request else { return }
            earlier = matches
            earlierRequest = request
        }
    }

    private var field: some View {
        HStack(spacing: 8) {
            AddressTextField(text: $text, isFocused: $focused, onSubmit: acceptText,
                             onEdit: { current, marked, pasted in
                                 composed = marked
                                 selected = nil
                                 edits.edit(current, marked: marked, pasted: pasted)
                             },
                             onArrow: moveSelection, onCancel: onCancel)
                .frame(maxWidth: .infinity)
            if !text.isEmpty {
                Button {
                    text = ""
                    edits.edit("", marked: false, pasted: false)
                    selected = nil
                    cancelOnline()
                } label: {
                    Image(systemName: "xmark.circle.fill").foregroundStyle(Prism.ink2)
                        .frame(minWidth: 44, minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Clear")
            }
            Button("Cancel", action: onCancel)
                .font(.subheadline)
                .foregroundStyle(Prism.ink1)
                .frame(minHeight: 44)
                .accessibilityIdentifier("searchCancel")
        }
        .padding(.horizontal, 16)
        .frame(height: fieldHeight)
        .background(.white.opacity(0.1), in: Capsule())
    }

    private func rowButton(_ row: AddressRow) -> some View {
        Button { accept(row) } label: {
            HStack(spacing: 12) {
                rowIcon(row).frame(width: 26).foregroundStyle(Prism.ink1).accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 2) {
                    rowTitle(row)
                    if case .node(let id) = row.action, let node = environment.store.node(id),
                       !isPrivate, let place = environment.store.placeLabel(of: node) {
                        Text(place).font(.caption).foregroundStyle(Prism.ink1)
                    }
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 20).padding(.vertical, 6)
            .frame(minHeight: 44)
            .background(row.id == selected ? .white.opacity(0.14) : .clear)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label(row))
        .accessibilityValue(icon(for: row) == nil ? "" : "Visited site icon")
        .accessibilityIdentifier(identifier(row))
        .id(row.id)
    }

    private func icon(for row: AddressRow) -> UIImage? {
        guard case .open(let destination) = row.action, let iconResponse,
              iconResponse == requestedIcon, destination == iconResponse.page else { return nil }
        return visitedIcon
    }

    @ViewBuilder
    private func rowIcon(_ row: AddressRow) -> some View {
        switch row.action {
        case .open:
            if let visitedIcon = icon(for: row) {
                Image(uiImage: visitedIcon).resizable().scaledToFit().frame(width: 20, height: 20)
            } else {
                Image(systemName: "globe")
            }
        case .node(let id):
            SiteTile(url: environment.store.node(id)?.url, title: row.text, size: 26)
        default: Image(systemName: "magnifyingglass")
        }
    }

    private func rowTitle(_ row: AddressRow) -> Text {
        if case .completion(let terms, _, let matched) = row.action {
            return Text(terms[..<matched.lowerBound]).fontWeight(.semibold).foregroundColor(Prism.ink0) +
                Text(terms[matched]).foregroundColor(Prism.ink1) +
                Text(terms[matched.upperBound...]).fontWeight(.semibold).foregroundColor(Prism.ink0)
        }
        return Text(row.text).foregroundColor(Prism.ink0)
    }

    private func label(_ row: AddressRow) -> String {
        switch row.action {
        case .open: "Open address, \(row.text)"
        case .search: "Search \(context.engine.name) for \(row.text)"
        case .completion(_, .earlier, _): "Earlier search, \(row.text)"
        case .completion(_, .provider, _): "\(context.engine.name) suggestion, \(row.text)"
        case .node: row.text
        }
    }

    private func identifier(_ row: AddressRow) -> String {
        switch row.action {
        case .node: "suggestion-\(row.text)"
        case .open: "openAddress"
        case .search: "goRow"
        case .completion: "completion-\(row.text)"
        }
    }

    private func cancelOnline() {
        edits.cancelRequest()
        onlineResponse = nil
        online = []
    }

    private func moveSelection(_ step: Int) {
        let rows = rows
        let index = selected.flatMap { id in rows.firstIndex { $0.id == id } } ?? -1
        let next = index + step
        if rows.indices.contains(next) {
            selected = rows[next].id
            UIAccessibility.post(notification: .announcement, argument: label(rows[next]))
        } else if next < 0 { selected = nil }
    }

    private func acceptText(_ value: String, _ pasted: Bool) {
        guard !composed else { return }
        if pasted { cancelOnline() }
        if !pasted, value == text, let selected, let row = rows.first(where: { $0.id == selected }) {
            accept(row)
            return
        }
        let intent = AddressIntent.classify(value)
        if let url = intent.navigationURL { acceptURL(url, terms: nil) }
        if intent.kind == .search, let terms = intent.target { acceptSearch(terms) }
    }

    private func accept(_ row: AddressRow) {
        guard !didSubmit, !composed, isValid(), row.id.context == context else { return }
        switch row.action {
        case .open(let url): acceptURL(url, terms: nil)
        case .search(let terms), .completion(let terms, _, _): acceptSearch(terms)
        case .node(let id):
            guard let node = environment.store.node(id), environment.store.isPrivate(id) == isPrivate,
                  !isPrivate || node.profileID == profileID else { return }
            didSubmit = true
            onSelectTab(id)
        }
    }

    private func acceptSearch(_ terms: String) {
        if let url = context.engine.url(for: terms) { acceptURL(url, terms: terms) }
    }

    private func acceptURL(_ url: URL, terms: String?) {
        guard !didSubmit, isValid() else { return }
        didSubmit = true
        onSubmit(url, terms, context)
    }
}
