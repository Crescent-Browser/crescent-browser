// Copyright 2026 Crescent Authors. MIT License.
import Foundation

enum PinAddress {
    /// Saving or scheduling a page can put its address on the wire.
    static func permitsSaving(_ addresses: URL?...) -> Bool {
        addresses.compactMap { $0 }.allSatisfy { $0.user() == nil && $0.password() == nil }
    }
}

enum PageOrganization {
    case pin(PinChoice)
    case snooze(PinChoice)
    case unpin(UUID)
    case move(UUID)
    case remind(Date?)
}

struct CardSource: Equatable {
    let id: UUID
    let profileID: UUID
    let spaceID: UUID?
    let section: NodeSection
    let parentID: UUID?
    let currentURL: URL?
    let savedURL: URL?
    let captureID: UUID?
    let snoozeUntil: Date?

    init(_ node: Node) {
        id = node.id
        profileID = node.profileID
        spaceID = node.spaceID
        section = node.section
        parentID = node.parentID
        currentURL = node.url
        savedURL = node.savedURL
        captureID = node.capture?.id
        snoozeUntil = node.snoozeUntil
    }
}

enum CardRefusal: String {
    case changed = "This page changed. Choose it again."
    case split = "Separate the split to organize this page"
    case privatePage = "Private tabs stay in Private Browsing."
    case anotherWindow = "Open in another window"
    case missingSpace = "This Space is no longer available."
    case credentialAddress = "Remove the username and password from the address before saving this tab."
    case missingAddress = "Open a web page before saving this tab."
    case invalidDate = "Choose a new time to snooze this page."
}

enum CardPlacementResult: Equatable {
    case applied, unchanged, refused(CardRefusal)
}

extension TabStore {
    func cardRefusal(_ source: CardSource, shownElsewhere: Set<UUID> = []) -> CardRefusal? {
        guard let live = node(source.id), live.isPage, CardSource(live) == source else { return .changed }
        if isPrivate(live.id) { return .privatePage }
        if shownElsewhere.contains(live.id) { return .anotherWindow }
        if let parent = live.parentID, node(parent)?.kind == .split { return .split }
        return nil
    }

    func organizationRefusal(_ source: CardSource, action: PageOrganization, now: Date = Date(),
                             shownElsewhere: Set<UUID> = []) -> CardRefusal? {
        if let reason = cardRefusal(source, shownElsewhere: shownElsewhere) { return reason }
        let deadline: Date?
        let saving: Bool
        switch action {
        case .pin(let choice), .snooze(let choice):
            if case .snooze = action {
                guard source.section == .pinned else { return .changed }
                guard choice.until != nil else { return .invalidDate }
            } else {
                guard source.section == .today else { return .changed }
            }
            guard space(choice.spaceID) != nil else { return .missingSpace }
            if let folder = choice.folderID, !isFolder(folder, in: choice.spaceID) { return .missingSpace }
            deadline = choice.until
            saving = true
        case .remind(let until):
            guard source.section == .pinned else { return .changed }
            deadline = until
            saving = until != nil
        case .move(let id), .unpin(let id):
            guard space(id) != nil else { return .missingSpace }
            if case .unpin = action, source.section == .today { return .changed }
            if case .move = action, source.section == .pinned,
               !PinAddress.permitsSaving(source.currentURL, source.savedURL) { return .credentialAddress }
            return nil
        }
        if let deadline {
            guard deadline > now, deadline.timeIntervalSince(now) <= Snooze.maxAhead,
                  let date = Snooze.normalized(deadline, now: now), date > now,
                  date.timeIntervalSince(now) <= Snooze.maxAhead else { return .invalidDate }
        }
        guard saving else { return nil }
        guard PinAddress.permitsSaving(source.savedURL, source.currentURL) else { return .credentialAddress }
        guard let url = source.savedURL ?? source.currentURL, ["http", "https"].contains(url.scheme?.lowercased() ?? ""),
              url.host()?.isEmpty == false, url.absoluteString.utf8.count <= 8192 else { return .missingAddress }
        return nil
    }

    @discardableResult
    func organize(_ source: CardSource, action: PageOrganization, keepSwitcherCard: Bool,
                  shownElsewhere: Set<UUID> = [], now: Date = Date()) -> CardPlacementResult {
        if let reason = organizationRefusal(source, action: action, now: now, shownElsewhere: shownElsewhere) {
            return .refused(reason)
        }
        let placement: Placement
        var snooze: Date?
        switch action {
        case .remind(let until):
            setSnooze(source.id, until: until, keepSwitcherCard: keepSwitcherCard, now: now)
            return .applied
        case .unpin(let id):
            if source.section == .pinned && source.spaceID == id {
                togglePin(source.id)
                return .applied
            }
            placement = Placement(section: .today, spaceID: id, parentID: nil, index: 0)
        case .move(let id):
            guard source.spaceID != id else { return .unchanged }
            placement = Placement(section: source.section == .favorite ? .today : source.section,
                                  spaceID: id, parentID: nil, index: nil)
            snooze = source.snoozeUntil
        case .pin(let choice), .snooze(let choice):
            if source.section == .pinned && choice.spaceID == source.spaceID &&
                (choice.folderID == nil || choice.folderID == source.parentID) {
                setSnooze(source.id, until: choice.until, keepSwitcherCard: keepSwitcherCard, now: now)
                return .applied
            }
            if source.section == .today && choice.spaceID == source.spaceID && choice.folderID == nil && choice.until == nil {
                pin(source.id, keepSwitcherCard: keepSwitcherCard)
                return .applied
            }
            placement = Placement(section: .pinned, spaceID: choice.spaceID, parentID: choice.folderID, index: nil)
            snooze = choice.until.flatMap { Snooze.normalized($0, now: now) }
        }
        let moved = move(source.id, to: placement, origin: .user) { node in
            if keepSwitcherCard && node.section == .pinned { node.keepsPlacedCard = true }
            node.snoozeUntil = snooze
        }
        return moved ? .applied : .refused(.changed)
    }
}
