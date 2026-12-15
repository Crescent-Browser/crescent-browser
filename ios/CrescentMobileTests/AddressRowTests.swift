// Copyright 2026 Crescent Authors. MIT License.
import SwiftUI
import UIKit
import XCTest
@testable import Crescent

final class AddressRowTests: XCTestCase {
    private let context = EntryContext(profileID: UUID(), dataSetID: URL(fileURLWithPath: "/synthetic/model.json"),
                                       isPrivate: false, engine: .engine("google"), mode: .newPrivate)

    func testAddressRowsKeepVerbatimSearchAndPlaceEarlierTermsBeforeProviderTerms() throws {
        let input = "example.com"
        let intent = AddressIntent.classify(input)
        let rows = AddressRow.build(text: input, intent: intent, earlier: ["example.com", "example.com Maps"],
                                    provider: ["EXAMPLE.COM MAPS", "example.com routes", "example.com hours",
                                               "example.com notes", "example.com additional", "wrong", "example.com?q=secret"],
                                    nodes: [], context: context)
        XCTAssertEqual(rows.map(\.text), [input, input, "example.com Maps", "example.com routes", "example.com hours", "example.com notes"])
        XCTAssertEqual(rows.map(\.id.role), ["open", "search", "completion", "completion", "completion", "completion"])
        if case .open(let url) = rows[0].action { XCTAssertEqual(url.absoluteString, "https://example.com/") }
        else { XCTFail("The first row must open the address") }
        if case .search(let terms) = rows[1].action { XCTAssertEqual(terms, input) }
        else { XCTFail("The second row must search the exact terms") }
        let later = AddressRow.build(text: input, intent: intent, earlier: [], provider: ["example.com maps"],
                                     nodes: [], context: context)
        XCTAssertEqual(later.last?.id, rows[2].id)
    }

    func testSearchEncodingAndGraphemeRanges() throws {
        let terms = "blue 20% + # & café"
        let url = try XCTUnwrap(context.engine.url(for: terms))
        XCTAssertEqual(URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems?.first?.value, terms)
        let completion = "hello 👩‍💻 Cafe\u{301} notes"
        let range = try XCTUnwrap(SearchTerms.match("👩‍💻 CAFÉ", in: completion))
        XCTAssertEqual(String(completion[range]), "👩‍💻 Cafe\u{301}")
    }

    func testUserInfoIsAnOpenOnlyRowWithMaskedPresentation() throws {
        let input = "https://name:sample@example.com/a"
        let rows = AddressRow.build(text: input, intent: .classify(input), earlier: [], provider: [], nodes: [], context: context)
        let row = try XCTUnwrap(rows.first)
        XCTAssertEqual(rows.count, 1)
        XCTAssertEqual(row.text, "https://example.com/a")
    }
}

@MainActor
final class AddressPrivacyTests: XCTestCase {
    func testPastedDraftStaysLocalThroughSubsequentEdits() {
        var edits = AddressDraftEdits()
        edits.edit("map", marked: false, pasted: false)
        XCTAssertNotNil(edits.requestID)
        edits.edit("maps draft", marked: false, pasted: true)
        XCTAssertNil(edits.requestID)
        edits.cancelRequest()
        edits.edit("maps drafts", marked: false, pasted: false)
        XCTAssertNil(edits.requestID)
        edits.edit("", marked: false, pasted: false)
        edits.edit("maps", marked: false, pasted: false)
        XCTAssertNotNil(edits.requestID)
    }

    func testLongUIKitReplacementAndChangeWithoutDelegateHoldBackSuggestions() {
        var text = "draft"
        var drafts = AddressDraftEdits()
        let field = AddressTextField.FocusingTextField()
        let coordinator = AddressTextField.Coordinator(
            AddressTextField(text: Binding(get: { text }, set: { text = $0 }), isFocused: .constant(true),
                             onSubmit: { _, _ in }, onEdit: { drafts.edit($0, marked: $1, pasted: $2) },
                             onArrow: { _ in }, onCancel: {})
        )

        // Replacing an equally long selection still inserts a long string.
        text = "old selection"
        XCTAssertTrue(coordinator.textField(field, shouldChangeCharactersIn: NSRange(location: 0, length: text.utf16.count),
                                            replacementString: "twelve chars"))
        field.text = "twelve chars"
        coordinator.changed(field)
        XCTAssertNil(drafts.requestID)
        XCTAssertTrue(coordinator.textField(field, shouldChangeCharactersIn: NSRange(location: 12, length: 0), replacementString: "s"))
        field.text = "twelve charss"
        coordinator.changed(field)
        XCTAssertNil(drafts.requestID)

        field.text = ""
        coordinator.changed(field)
        XCTAssertTrue(coordinator.textField(field, shouldChangeCharactersIn: NSRange(location: 0, length: 0), replacementString: "map "))
        field.text = "map "
        coordinator.changed(field)
        XCTAssertNotNil(drafts.requestID, "QuickType single words remain eligible")
        XCTAssertTrue(coordinator.textField(field, shouldChangeCharactersIn: NSRange(location: 0, length: 3), replacementString: "maps"))
        field.text = "maps "
        coordinator.changed(field)
        XCTAssertNotNil(drafts.requestID, "Autocorrection and short substitutions remain eligible")

        field.text = "maps added from a system edit"
        coordinator.changed(field)
        XCTAssertNil(drafts.requestID, "A bulk edit is held back even if UIKit bypasses shouldChange")
    }

    func testPasteWithoutAnEditExpiresBeforeLaterTyping() async {
        let field = AddressTextField.FocusingTextField()
        field.markPasteLikeEdit()
        XCTAssertTrue(field.consumePaste())
        XCTAssertFalse(field.consumePaste())
        field.markPasteLikeEdit(explicit: false)
        XCTAssertFalse(field.consumePaste(allowBulk: false), "Marked text at delivery discards a bulk-edit inference")
        field.markPasteLikeEdit()
        XCTAssertTrue(field.consumePaste(allowBulk: false), "An explicit paste stays marked during composition")
        field.markPasteLikeEdit()
        await withCheckedContinuation { continuation in
            DispatchQueue.main.async { continuation.resume() }
        }
        XCTAssertFalse(field.consumePaste())
    }

    func testPrivateAddressDraftCoversAnOrdinaryWindowWhileInactive() {
        XCTAssertEqual(ShieldModel.phase(privatePage: false, privateDraft: true, locked: true,
                                        inactive: true, coversWhenInactive: false, protectsDraft: true), .covering)
        XCTAssertEqual(ShieldModel.phase(privatePage: false, privateDraft: false, locked: true,
                                        inactive: true, coversWhenInactive: false, protectsDraft: true), .hidden)
        XCTAssertEqual(ShieldModel.phase(privatePage: false, privateDraft: true, locked: false,
                                        inactive: false, coversWhenInactive: false, protectsDraft: true), .hidden)
        XCTAssertEqual(ShieldModel.phase(privatePage: false, privateDraft: true, locked: false,
                                        inactive: true, coversWhenInactive: false, protectsDraft: false), .hidden)
    }

    func testNewAddressUsesSelectedProfileAndLeavesOtherProfilesBlankTabAlone() throws {
        let env = makeEnvironment()
        let source = try XCTUnwrap(env.store.spaces.first)
        let destinationProfile = env.store.addProfile(named: "Work")
        let destination = try XCTUnwrap(env.store.spaces(in: destinationProfile.id).first)
        let active = try XCTUnwrap(env.store.addTab(url: nil, in: source.id))
        let state = WindowState(spaceID: destination.id, activeNodeID: active.id)
        let controller = BrowserViewController(environment: env, state: state)
        controller.loadViewIfNeeded()
        state.activeNodeID = active.id
        state.spaceID = destination.id
        let page = URL(string: "http://127.0.0.1:8765/page/6")!
        controller.openInNewTab(page, profileID: destination.profileID, spaceID: destination.id)
        XCTAssertNil(env.store.node(active.id)?.url)
        let opened = try XCTUnwrap(state.activeNodeID.flatMap(env.store.node))
        XCTAssertNotEqual(opened.id, active.id)
        XCTAssertEqual(opened.profileID, destinationProfile.id)
        XCTAssertEqual(opened.spaceID, destination.id)
        XCTAssertEqual(opened.url, page)
    }
}
