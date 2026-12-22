// Copyright 2026 Crescent Authors. MIT License.
// What chrome.crescent.history answers (v0.2 step 7, row 23; docs/plans/v0.2/themes-boosts-mods.md, B2 "History"), over history_source.h, so the smoke runs every refusal
// and bound against a stand-in history. The extension functions are mod_api_history.h.
//
//   history.visited({urls}) -> [bool]                                    1 to 200 addresses, each on the mod's history_hosts, in the last 90 days
//   history.search({host, text?, since?, max?}) -> [{url, title, lastVisit}]   the host one of the mod's history_hosts, at most 100, in the last 90 days
//
// Both read the same visits (history_source.h), the newest kMaxModHistoryRead of each site; `text` is words of the address or title, looked for in those. The gate is
// asked before the history is read and again before the answer is given, so a mod turned off meanwhile is given nothing, and history deleted meanwhile answers BUSY. A refusal names no address. A history
// host that is a public suffix ("co.uk", "github.io") is many owners' sites and is refused.
#ifndef CRESCENT_MOD_API_HISTORY_RUN_H_
#define CRESCENT_MOD_API_HISTORY_RUN_H_

#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/values.h"
#include "crescent/mod_api_methods.h"
#include <native/core/config/mod_api_gate.h>

namespace crescent {

class HistorySource;

namespace config {
class ModActionLimit;
}

// Who is calling, as the gate sees it now.
using ModHistoryCaller = base::RepeatingCallback<config::ModApiCaller()>;

// Runs "history.visited" or "history.search" with `args`. `limit` counts the calls that read, of `extension_id` (null: nothing may be read); `history` is the Profile's, is
// null when it has none, and must live until `done` has run or is dropped. `done` may run before this returns (a refusal), and is dropped unrun when `history` goes.
void RunModHistory(std::string_view method, const base::ListValue& args, ModHistoryCaller who, config::ModActionLimit* limit, const std::string& extension_id,
                   HistorySource* history, base::OnceCallback<void(ModApiResult)> done);

}  // namespace crescent

#endif  // CRESCENT_MOD_API_HISTORY_RUN_H_
