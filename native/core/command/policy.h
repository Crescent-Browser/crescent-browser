// Copyright 2026 Crescent Authors. MIT License.
// Who may do what (issue #69): deny by default. A person (`user`) and an import have built-in rights, and so does a command from another device; a script (AppleScript, later
// anything else the owner designs) has none until the person grants it some in a table kept on this device, and `agent` is reserved and never allowed.
//
// The table is data, not code: {"v":1,"grants":[{"type":"script","name":"applescript","verbs":["node.create",...],"collections":["settings"]}]}. Only a `user`
// actor may change it: a script or an agent that could edit its own permissions would have all of them.
#pragma once

#include <string>
#include <vector>

#include "native/core/command/command.h"

namespace crescent::command {

struct Grant {
  ActorType type = ActorType::kScript;
  std::string name;                      // "" = every surface of that type
  std::vector<std::string> verbs;        // op names: "node.create", "node.move", ...
  std::vector<std::string> collections;  // for collection.put / collection.delete: which collections (none listed = none)
};

class Policy {
 public:
  Policy() = default;

  // Is `actor`, coming from `origin`, allowed to run `op`? A remote command (another device's, replayed from the journal) is authenticated already and always
  // passes: it keeps the actor its author gave it, as provenance. For a local command: a person may do everything, an import everything except purge, a script
  // only what the table grants, and `sync` and `agent` nothing (a local call cannot claim to be the transport, and there is no agent in v1). Deny by default.
  bool Allowed(Origin origin, const Actor& actor, const Json& op) const;

  // Replaces the table. Only a `user` actor may; the table is checked whole (known verbs, no grant to user, import, sync or agent, sizes bounded) and
  // nothing changes if any part is refused. Returns false then.
  bool SetTable(const Actor& by, const Json& table);
  Json TableJson() const;
  const std::vector<Grant>& grants() const { return grants_; }

 private:
  std::vector<Grant> grants_;
};

// The ops a grant may name.
bool KnownVerb(const std::string& op);
bool KnownCollection(const std::string& collection);

}  // namespace crescent::command
