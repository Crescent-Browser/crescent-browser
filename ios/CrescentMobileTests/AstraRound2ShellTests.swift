import UIKit
import XCTest
@testable import Crescent

/// What the second Astra review found in the shell, as far as a unit test can reach it.
@MainActor
final class AstraRound2ShellTests: XCTestCase {
    func testAPresentedChainWithAPageDialogInItIsRecognisedAndOneWithoutIsNot() throws {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 320, height: 480))
        let root = UIViewController()
        window.rootViewController = root
        window.makeKeyAndVisible()
        XCTAssertFalse(PresentedDialogs.hold(nil))
        XCTAssertFalse(PresentedDialogs.hold(root), "nothing presented")
        let sheet = UIViewController()
        let shown = expectation(description: "sheet")
        root.present(sheet, animated: false) { shown.fulfill() }
        wait(for: [shown], timeout: 5)
        XCTAssertFalse(PresentedDialogs.hold(root.presentedViewController), "a sheet alone is not a dialog")
        let alert = UIAlertController(title: "example.com", message: "Leave?", preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "OK", style: .default))
        let alertShown = expectation(description: "alert")
        sheet.present(alert, animated: false) { alertShown.fulfill() }
        wait(for: [alertShown], timeout: 5)
        XCTAssertTrue(PresentedDialogs.hold(root.presentedViewController), "the sheet has a page's dialog above it: dismissing the sheet would take the dialog with it")
        XCTAssertTrue(PresentedDialogs.hold(alert), "and an alert is one itself")
        let gone = expectation(description: "gone")
        root.dismiss(animated: false) { gone.fulfill() }
        wait(for: [gone], timeout: 5)
        window.isHidden = true
    }

    /// A shortcut the window may not act on (a sheet is up) is switched off: a command that does nothing still takes the key, and the control that has the focus under the
    /// sheet would never get it. ⌃Tab is the one that asks to win over the system.
    func testTheTabShortcutsAreSwitchedOffNotAnsweredWithNothingWhileASheetIsUp() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0]
        let a = try XCTUnwrap(env.store.addTab(url: URL(string: "https://a.example/"), in: space.id))
        _ = try XCTUnwrap(env.store.addTab(url: URL(string: "https://b.example/"), in: space.id))
        let controller = BrowserViewController(environment: env, state: WindowState(spaceID: space.id, activeNodeID: a.id))
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 390, height: 844))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        let next = NSSelectorFromString("keyNextTab"), previous = NSSelectorFromString("keyPreviousTab"), close = NSSelectorFromString("keyCloseTab")
        XCTAssertTrue(controller.canPerformAction(next, withSender: nil), "free: ⌃Tab is the window's")
        XCTAssertTrue(controller.canPerformAction(previous, withSender: nil))
        let sheet = UIViewController()
        let shown = expectation(description: "sheet")
        controller.present(sheet, animated: false) { shown.fulfill() }
        await fulfillment(of: [shown], timeout: 5)
        XCTAssertFalse(controller.canPerformAction(next, withSender: nil), "a sheet is up: the key is the focused control's, not a no-op command's")
        XCTAssertFalse(controller.canPerformAction(previous, withSender: nil))
        XCTAssertFalse(controller.canPerformAction(close, withSender: nil))
        XCTAssertNil(controller.keyAvailability(of: #selector(UIResponder.copy(_:))), "an action that is not one of its shortcuts is left to UIKit")
        let gone = expectation(description: "gone")
        controller.dismiss(animated: false) { gone.fulfill() }
        await fulfillment(of: [gone], timeout: 5)
        XCTAssertTrue(controller.canPerformAction(next, withSender: nil), "the sheet is gone: ⌃Tab is the window's again")
        window.isHidden = true
    }

    func testAKeyDoesNotTakeASplitWhoseOtherPaneIsOnScreenInAnotherWindow() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/")!, in: space.id))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/")!, in: space.id))
        let c = try XCTUnwrap(store.addTab(url: URL(string: "https://c.example/")!, in: space.id))
        let split = try XCTUnwrap(store.makeSplit([a.id, b.id]))
        let tabs = store.phoneTabs()
        let panes: (UUID) -> [UUID] = { id in store.node(id)?.parentID == split.id ? store.panes(of: split.id).map(\.id) : [id] }
        let front = try XCTUnwrap(tabs.first { store.node($0.id)?.parentID == split.id })
        XCTAssertEqual(KeyTabs.candidates(tabs, elsewhere: [], panes: panes).map(\.id), tabs.map(\.id), "(control) nothing on screen elsewhere: every tab is a candidate")
        let other = Set(store.panes(of: split.id).map(\.id)).subtracting([front.id])
        XCTAssertEqual(other.count, 1)
        let candidates = KeyTabs.candidates(tabs, elsewhere: other, panes: panes)
        XCTAssertFalse(candidates.contains { $0.id == front.id }, "the split's front pane stands for it: its other pane is in another window")
        XCTAssertTrue(candidates.contains { $0.id == c.id })
    }
}
