import Foundation

/// Where the app and its Share extension keep shared files.
///
/// The App Group container is the shared place on a device. When it is not
/// available (an unsigned Simulator build, unit tests), fall back to Application
/// Support so the app still runs; the Share extension then has nothing to share
/// with, which only matters on a signed build.
enum AppGroup {
    static let identifier = "group.com.crescentbrowser.ios"

    /// Root for everything Crescent stores on this device.
    static let containerURL: URL = {
        let fm = FileManager.default
        if let group = fm.containerURL(forSecurityApplicationGroupIdentifier: identifier) {
            return group
        }
        let support = (try? fm.url(for: .applicationSupportDirectory, in: .userDomainMask,
                                   appropriateFor: nil, create: true))
            ?? fm.temporaryDirectory
        return support.appendingPathComponent("CrescentFallbackGroup", isDirectory: true)
    }()

    /// The App Group container, or `nil` when the app is not entitled to it. The Share
    /// extension must use this one: its private fallback is a different folder, which the
    /// app cannot read, so a write there would look like success and reach no one.
    static var sharedContainerURL: URL? {
        FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: identifier)
    }

    static func directory(_ name: String) -> URL {
        let url = containerURL.appendingPathComponent(name, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    /// `UserDefaults` shared with the extension. Falls back to `.standard`.
    static var defaults: UserDefaults {
        UserDefaults(suiteName: identifier) ?? .standard
    }
}
