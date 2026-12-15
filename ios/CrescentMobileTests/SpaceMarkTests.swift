import UIKit
import XCTest
@testable import Crescent

/// The bar's Space button (owner, 2026-12-01): a page open in a Space says which one, the bar takes the Space's colours, the button is first along the bottom (and is the sidebar
/// button's icon where there is one), and the phone's own Space is drawn plainly.
@MainActor
final class SpaceMarkTests: XCTestCase {
    private func bar(width: CGFloat = 390) -> BottomBarView {
        // (60 pt tall: the bar's own height with no home indicator under it, so its fixed-height controls fit and no constraint is broken)
        let bar = BottomBarView(frame: CGRect(x: 0, y: 0, width: width, height: BottomBarView.expandedHeight))
        bar.layoutIfNeeded()
        return bar
    }

    private func space(_ name: String = "Projects", symbol: String = "🧰", theme: String = "tidepool") -> Space {
        var copy = TabStore().spaces[0]
        copy.name = name; copy.symbol = symbol; copy.themeID = theme
        return copy
    }

    func testThereIsNoSpaceButtonUntilThereIsASpace() {
        let bar = bar()
        XCTAssertTrue(bar.spaceButton.isHidden)
        bar.setSpace(space())
        bar.layoutIfNeeded()
        XCTAssertFalse(bar.spaceButton.isHidden)
        XCTAssertEqual(bar.spaceButton.accessibilityLabel, "Space: Projects")
        XCTAssertNotNil(bar.spaceButton.configuration?.image, "it shows the Space's icon")
        bar.setSpace(nil)
        XCTAssertTrue(bar.spaceButton.isHidden, "a private tab, the phone's own Space and a page in none have no button")
        XCTAssertNil(bar.markedSpace)
    }

    func testItIsTheFirstControlAndTheTabsButtonMovesOver() {
        let bar = bar()
        bar.setSpace(space())
        bar.layoutIfNeeded()
        XCTAssertEqual(bar.spaceButton.frame.minX, 0, accuracy: 1, "first, at the end of the controls")
        XCTAssertLessThanOrEqual(bar.spaceButton.frame.maxX, bar.tabsButton.frame.minX, "before the tabs button")
        XCTAssertLessThanOrEqual(bar.tabsButton.frame.maxX, bar.newTabButton.frame.minX, "and the tabs button clear of the +")
        bar.setSpace(nil)
        bar.layoutIfNeeded()
        XCTAssertEqual(bar.tabsButton.frame.minX, 0, accuracy: 1, "with no Space the tabs button is back at the end")
    }

    func testItFitsOnEveryPhoneWidth() {
        for width in [CGFloat(320), 375, 390, 428] {
            let bar = bar(width: width)
            bar.setSpace(space())
            bar.layoutIfNeeded()
            let frames = [bar.spaceButton.frame, bar.tabsButton.frame, bar.newTabButton.frame, bar.pageMenuButton.frame]
            for (left, right) in zip(frames, frames.dropFirst()) { XCTAssertLessThanOrEqual(left.maxX, right.minX + 0.5, "\(width) pt: nothing overlaps: \(frames)") }
        }
    }

    func testTheBarTakesTheSpacesColoursAndPrivateBrowsingDoesNot() {
        let bar = bar()
        XCTAssertFalse(bar.isTinted, "no Space, no tint")
        bar.setSpace(space())
        XCTAssertTrue(bar.isTinted, "a page in a Space: the bar is in its colours")
        bar.setPrivate(true)
        XCTAssertFalse(bar.isTinted, "private browsing keeps its own dark bar")
        bar.setPrivate(false)
        XCTAssertTrue(bar.isTinted, "and the colours come back")
        bar.setSpace(nil)
        XCTAssertFalse(bar.isTinted)
    }

    func testAnotherSpaceChangesTheLookAndTheSameOneDoesNot() {
        let bar = bar()
        let first = space(theme: "tidepool")
        bar.setSpace(first)
        let image = bar.spaceButton.configuration?.image
        bar.setSpace(first)
        XCTAssertTrue(bar.spaceButton.configuration?.image === image, "the same Space is not drawn again")
        bar.setSpace(space("Weekend", symbol: "🌿", theme: "verdant"))
        XCTAssertEqual(bar.spaceButton.accessibilityLabel, "Space: Weekend")
        XCTAssertFalse(bar.spaceButton.configuration?.image === image, "another Space has its own icon")
    }

    func testTheButtonOpensTheSpacesPage() {
        let bar = bar()
        var opened = 0
        bar.onSpace = { opened += 1 }
        bar.setSpace(space())
        bar.spaceButton.sendActions(for: .touchUpInside)
        XCTAssertEqual(opened, 1)
    }

    /// Where the window has a sidebar button (the iPad, the unfolded Duo, a drawer), that button wears the Space's icon, and still shows or hides the sidebar; there is no second button.
    func testASidebarButtonWearsTheSpacesIconAndKeepsItsJob() {
        let bar = bar()
        bar.setSidebarButton(inBar: true, inRail: false)
        let plain = bar.sidebarButton.configuration?.image
        bar.setSpace(space())
        bar.layoutIfNeeded()
        XCTAssertTrue(bar.spaceButton.isHidden, "the sidebar button is the one button")
        XCTAssertFalse(bar.sidebarButton.configuration?.image === plain, "it shows the Space's icon, not the sidebar symbol")
        XCTAssertEqual(bar.sidebarButton.accessibilityValue, "Projects")
        XCTAssertNotNil(bar.sidebarButton.accessibilityLabel, "and it is still the sidebar button")
        bar.setSpace(nil)
        XCTAssertNil(bar.sidebarButton.accessibilityValue)
        XCTAssertNotNil(bar.sidebarButton.configuration?.image, "with no Space it is the sidebar symbol again")
    }

    func testAWideWindowWithItsColumnShownHasTheTintButNoSecondButton() {
        let bar = bar()
        bar.setSpace(space(), standaloneButton: false)
        bar.layoutIfNeeded()
        XCTAssertTrue(bar.isTinted)
        XCTAssertTrue(bar.spaceButton.isHidden, "the column shows the Space")
    }

    // MARK: Which Space is marked

    func testThePhonesOwnSpaceIsDrawnPlainly() throws {
        let store = TabStore()
        let own = store.spaces[0]
        XCTAssertTrue(LocalDevice.isLocal(own), "the starter Space is the phone's own: \(own.name) \(own.symbol)")
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: own.id))
        XCTAssertNil(store.markedSpace(for: tab, isPrivate: false), "no icon, no colours for the phone's own Space")

        let theirs = try XCTUnwrap(store.addSpace(named: "Studio", in: own.profileID))
        let other = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: theirs.id))
        XCTAssertEqual(store.markedSpace(for: other, isPrivate: false)?.id, theirs.id, "a Space of the person's is marked")
        XCTAssertNil(store.markedSpace(for: other, isPrivate: true), "a private tab belongs to no Space")
        XCTAssertNil(store.markedSpace(for: nil, isPrivate: false), "no page, no Space")
    }

    func testARenamedOwnSpaceCountsAsOneOfTheirs() {
        var renamed = TabStore().spaces[0]
        renamed.name = "My phone"
        XCTAssertFalse(LocalDevice.isLocal(renamed))
        var wrongIcon = TabStore().spaces[0]
        wrongIcon.symbol = "🌿"
        XCTAssertFalse(LocalDevice.isLocal(wrongIcon))
        XCTAssertTrue(LocalDevice.isLocal(Space(id: UUID(), profileID: UUID(), name: "This iPad", themeID: "aurora", symbol: "ipad")))
    }
}
