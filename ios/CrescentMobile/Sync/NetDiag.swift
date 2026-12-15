import CrescentCore
import Foundation

#if DEBUG
/// A development build's own record of how the phone looked for the computer: every network path, every sync pass and what each address said, and
/// what each Snapshot load ended as. A test on a real iPhone is read back from it afterwards (`devicectl device copy from`, the app's
/// `Library/Application Support/net-diag.log`). It is never built into a release, never holds page content or keys, and never leaves the phone.
enum NetDiag {
    private static let queue = DispatchQueue(label: "com.crescentbrowser.ios.net-diag")
    private static let limit = 512 * 1024
    /// In Application Support, not Caches: iOS empties Caches whenever it likes, and took a whole test's record with it (2026-11-27).
    private static let url: URL? = {
        guard let support = try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true) else { return nil }
        return support.appendingPathComponent("net-diag.log")
    }()
    private static let stamp: DateFormatter = {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "HH:mm:ss.SSS"
        return formatter
    }()

    static func note(_ text: @autoclosure () -> String) {
        let line = text()
        let now = Date()
        queue.async {
            guard let url else { return }
            let entry = Data((stamp.string(from: now) + " " + line + "\n").utf8)
            if let attributes = try? FileManager.default.attributesOfItem(atPath: url.path), let size = attributes[.size] as? Int, size > limit {
                let older = url.deletingPathExtension().appendingPathExtension("1.log")
                try? FileManager.default.removeItem(at: older)
                try? FileManager.default.moveItem(at: url, to: older)
            }
            if let handle = try? FileHandle(forWritingTo: url) {
                defer { try? handle.close() }
                _ = try? handle.seekToEnd()
                try? handle.write(contentsOf: entry)
            } else {
                try? entry.write(to: url)
            }
        }
    }
}
#else
enum NetDiag {
    @inline(__always) static func note(_ text: @autoclosure () -> String) {}
}
#endif

extension HubEndpoint {
    /// `host:port`, for the record.
    var diagText: String { "\(host):\(port)" }
}

extension FileFetch {
    /// What a fetch came to, without its bytes.
    var diagText: String {
        switch self {
        case .bytes(let data): "\(data.count) bytes"
        case .failed(let failure): "\(failure)"
        }
    }
}
