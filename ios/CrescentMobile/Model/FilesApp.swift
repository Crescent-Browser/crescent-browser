import Foundation

/// Showing a folder of the app's in the Files app (the downloads are in Documents/Downloads, which Files lists under On My iPhone › Crescent: the app's
/// Info.plist has `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace`). The Files app opens at a folder from a `shareddocuments://` link with the folder's
/// path in it; Apple does not document it, so a phone where it does not open falls back to the Files app's own first screen.
enum FilesApp {
    /// The link that makes Files show `folder`: its path as the system gave it (`/var/mobile/Containers/…`, the form the known uses of this link have), spaces and all
    /// encoded, after `shareddocuments://`. (`resolvingSymlinksInPath` is not used: it turns `/private/var` into `/var`, and the other way it does nothing.)
    static func url(showing folder: URL) -> URL? {
        var parts = URLComponents()
        parts.scheme = "shareddocuments"
        parts.host = ""
        parts.path = folder.standardizedFileURL.path
        return parts.url
    }

    /// The Files app at its first screen, for a phone where the folder's link does not open.
    static var home: URL { URL(string: "shareddocuments://")! }
}
