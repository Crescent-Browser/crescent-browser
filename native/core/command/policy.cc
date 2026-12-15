// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/command/policy.h"

#include <algorithm>
#include <set>

namespace crescent::command {
namespace {

constexpr size_t kMaxGrants = 32;
constexpr size_t kMaxName = 64;

bool Contains(const std::vector<std::string>& list, const std::string& value) { return std::find(list.begin(), list.end(), value) != list.end(); }

}  // namespace

bool KnownVerb(const std::string& op) {
  static const std::set<std::string> verbs = {"node.create", "node.move", "node.setMeta", "node.setContent", "split.setLayout",
                                              "node.trash", "node.purge", "collection.put", "collection.delete"};
  return verbs.count(op) > 0;
}

bool KnownCollection(const std::string& collection) {
  static const std::set<std::string> collections = {"settings", "extensions", "shortcuts", "routes", "boosts", "history"};
  return collections.count(collection) > 0;
}

bool Policy::Allowed(Origin origin, const Actor& actor, const Json& op) const {
  // Another device's command was authenticated by the journal (membership, signature, order) and keeps the actor its author gave it: that actor is where it came
  // from, not a permission to check here, and an op a newer version added is reported per op by the reducer (UNKNOWN_OP, SPEC 6.4) without losing the ops beside it.
  if (origin == Origin::kRemote) return true;
  const Verb verb = VerbOf(op);
  if (!KnownVerb(verb.op)) return false;  // an op this version does not know is not something to allow here
  switch (actor.type) {
    case ActorType::kUser: return true;
    case ActorType::kImport: return verb.op != "node.purge";
    case ActorType::kSync: return false;   // sync is the transport, never an author: a local call cannot claim to be it
    case ActorType::kAgent: return false;  // reserved: there is no agent in v1 and nothing may pose as one
    case ActorType::kScript: break;
  }
  for (const Grant& grant : grants_) {
    if (grant.type != actor.type || (!grant.name.empty() && grant.name != actor.name)) continue;
    if (!Contains(grant.verbs, verb.op)) continue;
    if (!verb.collection.empty() && !Contains(grant.collections, verb.collection)) continue;
    return true;
  }
  return false;
}

bool Policy::SetTable(const Actor& by, const Json& table) {
  if (by.type != ActorType::kUser) return false;  // a script or an agent never edits what it is allowed to do
  if (!table.is_object() || table.members().size() != 2) return false;
  const Json* version = table.Get("v");
  const Json* grants = table.Get("grants");
  if (!version || !version->is_int() || version->as_int() != 1 || !grants || !grants->is_array() || grants->items().size() > kMaxGrants) return false;
  std::vector<Grant> parsed;
  for (const Json& g : grants->items()) {
    if (!g.is_object()) return false;
    for (const auto& member : g.members()) if (member.first != "type" && member.first != "name" && member.first != "verbs" && member.first != "collections") return false;
    const Json* type = g.Get("type");
    const Json* name = g.Get("name");
    const Json* verbs = g.Get("verbs");
    const Json* collections = g.Get("collections");
    if (!type || !type->is_string() || !verbs || !verbs->is_array()) return false;
    const std::optional<ActorType> actor_type = ParseActorType(type->as_string());
    if (actor_type != ActorType::kScript) return false;  // user, import and sync have their rights built in, and agent has none to give
    Grant grant;
    grant.type = *actor_type;
    if (name) {
      if (!name->is_string() || name->as_string().size() > kMaxName) return false;
      grant.name = name->as_string();
    }
    for (const Json& verb : verbs->items()) {
      if (!verb.is_string() || !KnownVerb(verb.as_string())) return false;
      grant.verbs.push_back(verb.as_string());
    }
    if (collections) {
      if (!collections->is_array()) return false;
      for (const Json& collection : collections->items()) {
        if (!collection.is_string() || !KnownCollection(collection.as_string())) return false;
        grant.collections.push_back(collection.as_string());
      }
    }
    parsed.push_back(std::move(grant));
  }
  grants_ = std::move(parsed);
  return true;
}

Json Policy::TableJson() const {
  Json list = Json::MakeArray();
  for (const Grant& grant : grants_) {
    Json g = Json::MakeObject();
    g.Set("type", ActorTypeName(grant.type));
    if (!grant.name.empty()) g.Set("name", grant.name);
    Json verbs = Json::MakeArray();
    for (const std::string& v : grant.verbs) verbs.Push(v);
    g.Set("verbs", std::move(verbs));
    if (!grant.collections.empty()) {
      Json collections = Json::MakeArray();
      for (const std::string& c : grant.collections) collections.Push(c);
      g.Set("collections", std::move(collections));
    }
    list.Push(std::move(g));
  }
  Json table = Json::MakeObject();
  table.Set("v", 1);
  table.Set("grants", std::move(list));
  return table;
}

}  // namespace crescent::command
