import CrescentCore
import Foundation

/// What the account can tell a phone whose library moved. Neither answer is believed for itself: a receipt counts only once the core has checked it against
/// the Hub key this phone pinned, and an address only once a Hub at it has signed with that key.
enum HostingReceipts {
    /// The most the core reads of one library (`kMaxHostingHistory`).
    static let limit = 1024

    /// Every published receipt of the signed-in account's library, oldest first: the `moves` of `GET /api/hosted-hub/handover?after=<index>`, 8 to a page.
    /// `[]` when there are none, `nil` when they could not be read.
    @MainActor
    static func all(_ get: (_ path: String) async -> AccountResponse?) async -> [JSON]? {
        var receipts: [JSON] = []
        var after: Int64 = 0
        while true {
            guard let answer = await get("\(AccountRules.handoverPath)?after=\(after)") else { return nil }
            if answer.status == 404 { return receipts }
            guard answer.status == 200, let page = try? JSON(parsing: answer.body), let list = page["moves"]?.array else { return nil }
            receipts += list
            guard page["more"]?.bool == true else { return receipts }
            // (a page that does not move on would be asked for ever)
            guard receipts.count < limit, let last = list.last?["payload"]?["index"]?.int, last > after else { return nil }
            after = last
        }
    }
}

/// The addresses of the computer a paired phone's library went to, from the account link: the phone asks to be linked, as it did when it was new, and takes
/// only the addresses out of the code a computer answers with, and only from a code for the Hub key the phone already pins. Nothing is paired with that code.
///
/// Each call takes one step and returns; it keeps no loop of its own.
@MainActor
final class ComputerLookup {
    private let account: AccountModel
    private let deviceModel: () -> String
    private var request: (id: String, account: String)?

    init(account: AccountModel, deviceModel: @escaping () -> String) {
        self.account = account
        self.deviceModel = deviceModel
    }

    func addresses(of hubKey: Data) async -> [HubEndpoint] {
        guard let who = account.account?.email else { return [] }
        if request?.account != who { request = nil }
        guard let request else {
            let body = try? JSONSerialization.data(withJSONObject: ["name": DeviceName.forSending(deviceModel()), "platform": "ios"])
            guard let answer = await account.sendSignedIn(method: "POST", path: "/api/link", body: body), answer.status == 201,
                  let id = AccountRules.object(answer.body)?["id"] as? String, AccountRules.isLinkID(id) else { return [] }
            self.request = (id, who)
            return []
        }
        guard let answer = await account.sendSignedIn(method: "GET", path: "/api/link/\(request.id)") else { return [] }
        if answer.status == 404 { self.request = nil }          // (ten minutes passed: ask again next time)
        guard answer.status == 200, let object = AccountRules.object(answer.body), object["state"] as? String == "ready",
              let code = object["code"] as? String, let info = PairingCodeInfo(code: code) else { return [] }
        self.request = nil
        _ = await account.sendSignedIn(method: "DELETE", path: "/api/link/\(request.id)")
        return info.hubKey == hubKey ? info.addresses : []          // (another computer's code says nothing about this one)
    }
}
