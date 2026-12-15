import Foundation
import UIKit

/// The name this phone gives the Hub, which lists its devices by it ("iPhone 12 Pro Max", or what the person typed in Settings).
///
/// Since iOS 16 `UIDevice.current.name` is only the model word ("iPhone") unless the app holds Apple's managed entitlement
/// `com.apple.developer.device-information.user-assigned-device-name`, which Apple has to grant. Crescent does not hold it (and the project does not
/// declare it), so the default is the specific model, found from the hardware identifier. `systemName` is still read first: the day the entitlement
/// is granted it returns the name the person gave the phone, and the default starts to use it without another change.
enum DeviceName {
    /// The most a name may be, in characters (what Settings accepts).
    static let maxLength = 40
    /// The most a name may be, in UTF-8 bytes: the sync core refuses a longer device name (both when the phone builds the pairing request and when
    /// the Hub reads it), so 22 Chinese characters or about 16 emoji would otherwise stop the pairing without a word.
    static let maxBytes = 64

    /// `text` cut to `maxLength` characters and `maxBytes` bytes, whichever comes first. The cut falls between characters as a person sees them, so
    /// an accent, an emoji or a family of emoji is kept whole or dropped whole, never split. Not trimmed (Settings applies it while a name is typed).
    static func limit(_ text: String) -> String {
        var result = ""
        var bytes = 0
        for character in text.prefix(maxLength) {
            let size = String(character).utf8.count
            if bytes + size > maxBytes { break }
            bytes += size
            result.append(character)
        }
        return result
    }

    /// What the person typed, trimmed and cut to `limit`; `nil` for nothing, which means "use the default".
    static func clean(_ text: String) -> String? {
        let trimmed = limit(text.trimmingCharacters(in: .whitespacesAndNewlines))
            .trimmingCharacters(in: .whitespacesAndNewlines)      // (a cut can leave a space at the end)
        return trimmed.isEmpty ? nil : trimmed
    }

    /// A name as it goes onto the wire (the pairing request, the request to the account service): cleaned, and never empty.
    static func forSending(_ name: String) -> String { clean(name) ?? "iPhone" }

    /// The hardware identifier ("iPhone13,4"). On the Simulator `hw.machine` is the Mac's architecture, so the model it pretends to be comes from the environment.
    static func hardwareIdentifier(environment: [String: String] = ProcessInfo.processInfo.environment) -> String {
        if let simulated = environment["SIMULATOR_MODEL_IDENTIFIER"], !simulated.isEmpty { return simulated }
        var size = 0
        guard sysctlbyname("hw.machine", nil, &size, nil, 0) == 0, size > 1 else { return "" }
        var bytes = [CChar](repeating: 0, count: size)
        guard sysctlbyname("hw.machine", &bytes, &size, nil, 0) == 0 else { return "" }
        return String(cString: bytes)
    }

    /// Whether the system's own name says nothing more than the kind of device (which is all an app without the entitlement is given).
    static func isGeneric(_ systemName: String, model: String, localizedModel: String) -> Bool {
        let name = systemName.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if name.isEmpty { return true }
        return [model, localizedModel, "iPhone", "iPad", "iPod touch"].contains { $0.lowercased() == name }
    }

    /// The default name: the system's name when it is more than the model word, else the marketing name of the hardware, else the model word.
    static func defaultName(systemName: String, identifier: String, model: String, localizedModel: String) -> String {
        if !isGeneric(systemName, model: model, localizedModel: localizedModel), let name = clean(systemName) { return name }
        return modelName(identifier: identifier, model: model)
    }

    /// The model alone: the marketing name of the hardware ("iPhone 12 Pro Max"), else the model word ("iPhone", "iPad"). Never the name the person gave
    /// the phone, so it is what the account service is told.
    static func modelName(identifier: String, model: String) -> String {
        if let marketing = marketingName(forIdentifier: identifier) { return marketing }
        return clean(model) ?? "iPhone"
    }

    /// The name to give the Hub: what the person chose, else the default for this phone.
    @MainActor
    static func current(custom: String?) -> String {
        if let custom, let chosen = clean(custom) { return chosen }
        return currentDefault()
    }

    /// This phone's model, for the account service (which must never get a name the person typed, nor the one they gave the phone if Apple grants the entitlement).
    @MainActor
    static func currentModel() -> String { modelName(identifier: hardwareIdentifier(), model: UIDevice.current.model) }

    @MainActor
    static func currentDefault() -> String {
        let device = UIDevice.current
        return defaultName(systemName: device.name, identifier: hardwareIdentifier(), model: device.model, localizedModel: device.localizedModel)
    }

    /// The marketing names of the iPhones and iPads known when this was written (iPhone XS and XR on, and iPads up to the M4 iPad Pro and the A17 Pro
    /// iPad mini), by hardware identifier. A model not in the table (a newer one, such as the M5 iPad Pro or the 2026 models) has no entry here, and
    /// shows as "iPhone" or "iPad" rather than as a wrong name.
    static func marketingName(forIdentifier identifier: String) -> String? { names[identifier] }

    private static let names: [String: String] = [
        // iPhone
        "iPhone11,2": "iPhone XS", "iPhone11,4": "iPhone XS Max", "iPhone11,6": "iPhone XS Max", "iPhone11,8": "iPhone XR",
        "iPhone12,1": "iPhone 11", "iPhone12,3": "iPhone 11 Pro", "iPhone12,5": "iPhone 11 Pro Max", "iPhone12,8": "iPhone SE (2nd generation)",
        "iPhone13,1": "iPhone 12 mini", "iPhone13,2": "iPhone 12", "iPhone13,3": "iPhone 12 Pro", "iPhone13,4": "iPhone 12 Pro Max",
        "iPhone14,2": "iPhone 13 Pro", "iPhone14,3": "iPhone 13 Pro Max", "iPhone14,4": "iPhone 13 mini", "iPhone14,5": "iPhone 13",
        "iPhone14,6": "iPhone SE (3rd generation)", "iPhone14,7": "iPhone 14", "iPhone14,8": "iPhone 14 Plus",
        "iPhone15,2": "iPhone 14 Pro", "iPhone15,3": "iPhone 14 Pro Max", "iPhone15,4": "iPhone 15", "iPhone15,5": "iPhone 15 Plus",
        "iPhone16,1": "iPhone 15 Pro", "iPhone16,2": "iPhone 15 Pro Max",
        "iPhone17,1": "iPhone 16 Pro", "iPhone17,2": "iPhone 16 Pro Max", "iPhone17,3": "iPhone 16", "iPhone17,4": "iPhone 16 Plus", "iPhone17,5": "iPhone 16e",
        "iPhone18,1": "iPhone 17 Pro", "iPhone18,2": "iPhone 17 Pro Max", "iPhone18,3": "iPhone 17", "iPhone18,4": "iPhone Air",
        // iPad
        "iPad7,5": "iPad (6th generation)", "iPad7,6": "iPad (6th generation)", "iPad7,11": "iPad (7th generation)", "iPad7,12": "iPad (7th generation)",
        "iPad11,6": "iPad (8th generation)", "iPad11,7": "iPad (8th generation)", "iPad12,1": "iPad (9th generation)", "iPad12,2": "iPad (9th generation)",
        "iPad13,18": "iPad (10th generation)", "iPad13,19": "iPad (10th generation)", "iPad15,7": "iPad (A16)", "iPad15,8": "iPad (A16)",
        "iPad11,3": "iPad Air (3rd generation)", "iPad11,4": "iPad Air (3rd generation)",
        "iPad13,1": "iPad Air (4th generation)", "iPad13,2": "iPad Air (4th generation)", "iPad13,16": "iPad Air (5th generation)", "iPad13,17": "iPad Air (5th generation)",
        "iPad14,8": "iPad Air 11-inch (M2)", "iPad14,9": "iPad Air 11-inch (M2)", "iPad14,10": "iPad Air 13-inch (M2)", "iPad14,11": "iPad Air 13-inch (M2)",
        "iPad15,3": "iPad Air 11-inch (M3)", "iPad15,4": "iPad Air 11-inch (M3)", "iPad15,5": "iPad Air 13-inch (M3)", "iPad15,6": "iPad Air 13-inch (M3)",
        "iPad11,1": "iPad mini (5th generation)", "iPad11,2": "iPad mini (5th generation)", "iPad14,1": "iPad mini (6th generation)", "iPad14,2": "iPad mini (6th generation)",
        "iPad16,1": "iPad mini (A17 Pro)", "iPad16,2": "iPad mini (A17 Pro)",
        "iPad7,1": "iPad Pro 12.9-inch (2nd generation)", "iPad7,2": "iPad Pro 12.9-inch (2nd generation)", "iPad7,3": "iPad Pro 10.5-inch", "iPad7,4": "iPad Pro 10.5-inch",
        "iPad8,1": "iPad Pro 11-inch (1st generation)", "iPad8,2": "iPad Pro 11-inch (1st generation)", "iPad8,3": "iPad Pro 11-inch (1st generation)", "iPad8,4": "iPad Pro 11-inch (1st generation)",
        "iPad8,5": "iPad Pro 12.9-inch (3rd generation)", "iPad8,6": "iPad Pro 12.9-inch (3rd generation)", "iPad8,7": "iPad Pro 12.9-inch (3rd generation)", "iPad8,8": "iPad Pro 12.9-inch (3rd generation)",
        "iPad8,9": "iPad Pro 11-inch (2nd generation)", "iPad8,10": "iPad Pro 11-inch (2nd generation)", "iPad8,11": "iPad Pro 12.9-inch (4th generation)", "iPad8,12": "iPad Pro 12.9-inch (4th generation)",
        "iPad13,4": "iPad Pro 11-inch (3rd generation)", "iPad13,5": "iPad Pro 11-inch (3rd generation)", "iPad13,6": "iPad Pro 11-inch (3rd generation)", "iPad13,7": "iPad Pro 11-inch (3rd generation)",
        "iPad13,8": "iPad Pro 12.9-inch (5th generation)", "iPad13,9": "iPad Pro 12.9-inch (5th generation)", "iPad13,10": "iPad Pro 12.9-inch (5th generation)", "iPad13,11": "iPad Pro 12.9-inch (5th generation)",
        "iPad14,3": "iPad Pro 11-inch (4th generation)", "iPad14,4": "iPad Pro 11-inch (4th generation)", "iPad14,5": "iPad Pro 12.9-inch (6th generation)", "iPad14,6": "iPad Pro 12.9-inch (6th generation)",
        "iPad16,3": "iPad Pro 11-inch (M4)", "iPad16,4": "iPad Pro 11-inch (M4)", "iPad16,5": "iPad Pro 13-inch (M4)", "iPad16,6": "iPad Pro 13-inch (M4)",
    ]
}
