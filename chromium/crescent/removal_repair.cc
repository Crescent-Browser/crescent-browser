// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/removal_repair.h"

#include <native/core/sync/apply.h>
#include <native/core/sync/json.h>

namespace crescent::removals {

RepairOutcome RepairWatches(const sync::HubCall& call, const std::vector<sync::RemovalWatch>& watches) {
  RepairOutcome out;
  out.watches = watches;
  if (watches.empty()) return out;
  try {
    const std::map<std::string, sync::HubNode> confirmed = sync::HubNodesOfAnswer(call("confirmedTree", "{}"));
    if (confirmed.empty()) return out;  // not read: nothing is changed
    out.ran = true;
    const sync::RepairResult repair = sync::RepairRemovals(watches, confirmed);
    for (const sync::Json& command : repair.commands) {
      sync::Json args = sync::Json::MakeObject();
      args.Set("command", command);
      const std::string answer = call("command", sync::CanonicalJson(args));
      try {
        const sync::Json parsed = sync::ParseJson(answer);
        const sync::Json* ok = parsed.Get("ok");
        if (!ok || !ok->is_bool() || !ok->as_bool()) {
          const sync::Json* e = parsed.Get("error");
          out.error = "COMMAND_REFUSED:" + (e && e->is_string() ? e->as_string() : std::string("UNKNOWN"));
          return out;
        }
      } catch (const sync::ProtocolError&) {
        out.error = "COMMAND_REFUSED:UNREADABLE";
        return out;
      }
      ++out.commands;
    }
    if (out.commands > 0) call("sync", "{}");
    out.watches = repair.watches;
  } catch (...) {
    out.error = "INTERNAL";
  }
  return out;
}

}  // namespace crescent::removals
