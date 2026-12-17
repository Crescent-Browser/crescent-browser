import Foundation

/// The end of a Crescent Cloud plan, as the accounts service describes it to a phone (`user.planEnd` of `get-session`). The phone says what is happening
/// and points to a computer: it never chooses one, and nothing here offers to buy anything.
struct PlanEnd: Codable, Equatable, Sendable {
    enum Phase: String, Codable, Sendable {
        /// The plan is paid and will not renew.
        case planned
        /// The plan is over and the synced data is still on Crescent Cloud.
        case ended
        /// The synced data is on a computer now.
        case moved
        /// The plan is back, and the synced data is on its way back from a computer.
        case returning
        /// Crescent Cloud deleted the synced data.
        case deleted
    }

    /// The computer that was to take the synced data has no room for it.
    struct Shortage: Codable, Equatable, Sendable {
        var computer: String?
    }

    var phase: Phase
    var endsAt: Date?
    /// The computer chosen to take the synced data.
    var target: String?
    /// The data is on its way to that computer.
    var moving = false
    /// The computer the data is on.
    var movedTo: String?
    var shortOfSpace: Shortage?

    /// A computer's name as it is shown: one line, not too long, or nothing.
    static func name(_ value: Any?) -> String? {
        guard let text = value as? String else { return nil }
        let line = text.components(separatedBy: CharacterSet.controlCharacters.union(.newlines)).joined(separator: " ")
            .trimmingCharacters(in: .whitespaces)
        return line.isEmpty ? nil : String(line.prefix(64))
    }
}

extension PlanEnd {
    /// `nil` when nothing is ending (the service sends `null`), and for a phase this version does not know.
    init?(_ value: Any?) {
        guard let dict = value as? [String: Any], let phase = (dict["phase"] as? String).flatMap(Phase.init(rawValue:)) else { return nil }
        self.phase = phase
        if let milliseconds = (dict["endsAt"] as? NSNumber)?.doubleValue, milliseconds > 0 { endsAt = Date(timeIntervalSince1970: milliseconds / 1000) }
        target = Self.name((dict["target"] as? [String: Any])?["name"])
        moving = (dict["moving"] as? Bool) == true
        movedTo = Self.name((dict["movedTo"] as? [String: Any])?["name"])
        if let problem = dict["problem"] as? [String: Any], problem["reason"] as? String == "insufficient_space" {
            shortOfSpace = Shortage(computer: Self.name(problem["computer"]))
        }
    }
}

/// What a phone says about its plan's end, apart from the sync status: a banner while the plan still runs, a screen once sync has stopped.
struct PlanNotice: Equatable, Sendable {
    /// Sync has stopped: the notice takes the screen once (it can be put away, since browsing needs no sync).
    var blocking: Bool
    /// For UI tests, and to show a blocking screen once for each thing it says.
    var id: String
    var title: String?
    var text: String

    static let pausedTitle = "Sync is paused"

    /// `syncsWithComputer`: this phone already syncs through a computer, so what is said of the library on Crescent Cloud is over for it. The phases in
    /// which the library is on a computer (`moved`, `returning`) are the sync status's to say, once the phone syncs there.
    static func make(_ planEnd: PlanEnd?, syncsWithComputer: Bool, locale: Locale = .current, timeZone: TimeZone = .current) -> PlanNotice? {
        guard let planEnd, !syncsWithComputer else { return nil }
        let shortage = planEnd.shortOfSpace.map {
            "\($0.computer ?? "Your computer") doesn’t have enough space for your synced data. "
                + "Open Crescent Browser on one of your computers to choose another one, or free up space there."
        }
        let moving = planEnd.moving ? "Your synced data is moving to \(planEnd.target ?? "your computer")." : nil
        switch planEnd.phase {
        case .planned:
            if let shortage { return PlanNotice(blocking: false, id: "planShort", title: nil, text: shortage) }
            if let moving { return PlanNotice(blocking: false, id: "planMoving", title: nil, text: moving) }
            var style = Date.FormatStyle(date: .long, time: .omitted, locale: locale)
            style.timeZone = timeZone
            let ends = planEnd.endsAt.map { "Your Crescent Cloud plan ends on \($0.formatted(style))." } ?? "Your Crescent Cloud plan is ending."
            let next = planEnd.target.map { "Your synced data moves to \($0)." }
                ?? "Open Crescent Browser on one of your computers and make it your Hub before then."
            return PlanNotice(blocking: false, id: "planPlanned", title: nil, text: ends + " " + next)
        case .ended:
            let over = "Your Crescent Cloud plan has ended. "
            if let shortage { return PlanNotice(blocking: true, id: "planEndedShort", title: pausedTitle, text: over + shortage) }
            if let moving {
                return PlanNotice(blocking: true, id: "planEndedMoving", title: pausedTitle, text: over + moving + " Your iPhone syncs again once it’s there.")
            }
            return PlanNotice(blocking: true, id: "planEnded", title: pausedTitle,
                              text: over + "Open Crescent Browser on \(planEnd.target ?? "one of your computers") to make it your Hub. "
                                + "Your iPhone syncs again once it has.")
        case .deleted:
            return PlanNotice(blocking: true, id: "planDeleted", title: pausedTitle,
                              text: "Crescent Cloud deleted your synced data. Open Crescent Browser on one of your computers to start a new Hub from "
                                + "its own copy. Everything on this iPhone stays here. If it doesn’t sync again by itself, remove this library in "
                                + "Settings › Sync.")
        case .moved, .returning:
            return nil
        }
    }
}
