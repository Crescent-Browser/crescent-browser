import Foundation

/// Whether this phone publishes the snapshots it takes: seals each file, uploads it to the computer, and then names it in its pin's `capture` (SPEC 6.9).
///
/// **Off in the shipped app.** A device that reads reader version 2 stops syncing at the first capture (SPEC 3, 12), so the plan (`docs/page-snapshots.md`,
/// section 6) lets no device publish one until the owner says the phones that read version 3 are out. Until then a snapshot the phone takes stays on the phone,
/// as in the first Take PR, and the phone still reads what the desktop publishes. Turning it on is this one line, in the PR that follows the owner's word.
enum SnapshotPublishing {
    static let enabled = false

    /// What the app asks: the constant, or (Debug builds only, for the UI tests of the upload) the launch argument that stands in for the owner's word.
    static var isOn: Bool {
        #if DEBUG
        if UITestHooks.publishSnapshots { return true }
        #endif
        return enabled
    }
}
