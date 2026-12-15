import Foundation

/// Snooze ("Remind me"), as the desktop has it (chromium/crescent/snooze_policy.h): a pin can sleep until a time and then come back to its
/// Space marked Due. A pin keeps one time: later than now it is asleep (it waits in the Space's Snoozed list), at or before now it is due
/// (back among the pins, marked Due); opening it, or Wake Now, clears it.
enum Snooze {
    enum State: Equatable { case none, asleep, due }

    /// A year ahead is as far as a snooze goes.
    static let maxAhead: TimeInterval = 365 * 86_400
    /// The hour "Tomorrow" and "Next week" wake at (local time).
    static let wakeHour = 9
    static let tomorrowPresetID = 2

    struct Preset: Equatable, Identifiable {
        let id: Int
        /// The chip's word ("1h", "Tomorrow").
        let chip: String
        let until: Date
    }

    /// The longest wait the labels reckon with (a hundred years, in seconds), and the last moment a saved time may name (the end of the year 9999).
    static let farthest: TimeInterval = 100 * 365 * 86_400
    static let latestSaved: TimeInterval = 253_402_300_799

    /// A time that can be kept: finite and within the years a calendar has.
    static func isKeepable(_ date: Date) -> Bool { date.timeIntervalSince1970.isFinite && abs(date.timeIntervalSince1970) <= latestSaved }

    static func state(_ until: Date?, now: Date = Date()) -> State {
        guard let until else { return .none }
        return until > now ? .asleep : .due
    }

    /// The label on a snoozed pin: minutes under an hour (rounded up, never "0m"), then hours, then days, each to the nearest; "Due" once due.
    static func chipText(_ until: Date, now: Date = Date()) -> String {
        guard state(until, now: now) == .asleep else { return "Due" }
        // (a time far past anything a person sets, from a damaged file, is a hundred years: the conversions below trap on a number that no Int holds)
        let left = min(until.timeIntervalSince(now), Self.farthest)
        let minutes = max(1, Int((left / 60).rounded(.up)))
        if minutes < 60 { return "\(minutes)m" }
        let hours = Int((left / 3600).rounded())
        if hours < 24 { return "\(max(1, hours))h" }
        return "\(max(1, Int((left / 86_400).rounded())))d"
    }

    /// In 1 hour, in 3 hours, tomorrow 9:00, next week's Monday 9:00 ("next week" is at least two days off, so on a Sunday it is not the
    /// same as tomorrow). The desktop's chips, in its order.
    static func presets(now: Date = Date(), calendar: Calendar = .current) -> [Preset] {
        let weekday = calendar.component(.weekday, from: now) - 1          // 0 is Sunday, as on the desktop
        var toMonday = (1 - weekday + 7) % 7
        if toMonday < 2 { toMonday += 7 }
        return [
            Preset(id: 0, chip: "1h", until: now.addingTimeInterval(3600)),
            Preset(id: 1, chip: "3h", until: now.addingTimeInterval(3 * 3600)),
            Preset(id: tomorrowPresetID, chip: "Tomorrow", until: morning(in: 1, from: now, calendar: calendar)),
            Preset(id: 3, chip: "Next week", until: morning(in: toMonday, from: now, calendar: calendar)),
        ]
    }

    /// 9:00 local time on the calendar day `days` after today's (from local noon, so daylight saving never changes the day).
    static func morning(in days: Int, from now: Date, calendar: Calendar = .current) -> Date {
        let noon = calendar.date(bySettingHour: 12, minute: 0, second: 0, of: now) ?? now
        let day = calendar.date(byAdding: .day, value: days, to: noon) ?? noon
        return calendar.date(bySettingHour: wakeHour, minute: 0, second: 0, of: day) ?? day.addingTimeInterval(-3 * 3600)
    }

    /// When a snooze wakes, as a sentence ends: "today 3:00 PM", "tomorrow 9:00 AM", "Mon 9:00 AM".
    static func wakeText(_ until: Date, now: Date = Date(), calendar: Calendar = .current) -> String {
        let time = until.formatted(date: .omitted, time: .shortened)
        if calendar.isDate(until, inSameDayAs: now) { return "today \(time)" }
        if let tomorrow = calendar.date(byAdding: .day, value: 1, to: now), calendar.isDate(until, inSameDayAs: tomorrow) { return "tomorrow \(time)" }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.locale = calendar.locale ?? .current
        formatter.setLocalizedDateFormatFromTemplate("EEE")
        return "\(formatter.string(from: until)) \(time)"
    }

    // Whole seconds round-trip exactly through the wire's milliseconds.
    static func normalized(_ until: Date, now: Date = Date()) -> Date? {
        guard isValid(until, now: now) else { return nil }
        return Date(timeIntervalSince1970: until.timeIntervalSince1970.rounded())
    }

    /// A time that can be trusted: after now-ish and no more than a year ahead (a clock or a file can be wrong).
    static func isValid(_ until: Date, now: Date = Date()) -> Bool {
        until.timeIntervalSince1970 > 0 && until.timeIntervalSince1970 < 4_102_444_800 && until.timeIntervalSince(now) <= maxAhead + 86_400
    }
}
