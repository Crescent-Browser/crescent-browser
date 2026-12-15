import UIKit

/// A page's own dialog (an alert, a confirm, a prompt) is a `UIAlertController` that the page is waiting on: WebKit's answer is given only from one of its buttons. Dismissing it
/// from outside (a window that changed shape closing the sheets it owns) would leave the page waiting for good, so the code that closes sheets on a resize leaves alone
/// whatever has a dialog anywhere above it.
enum PresentedDialogs {
    /// Whether `controller`, or anything presented from it, is an alert waiting for an answer.
    static func hold(_ controller: UIViewController?) -> Bool {
        var current = controller
        var steps = 0
        while let viewController = current, steps < 32 {
            if viewController is UIAlertController { return true }
            current = viewController.presentedViewController
            steps += 1
        }
        return false
    }
}
