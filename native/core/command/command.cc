// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/command/command.h"

#include "native/core/sync/envelope.h"
#include "native/core/sync/model.h"

namespace crescent::command {

const char* ActorTypeName(ActorType type) {
  switch (type) {
    case ActorType::kUser: return "user";
    case ActorType::kImport: return "import";
    case ActorType::kSync: return "sync";
    case ActorType::kScript: return "script";
    case ActorType::kAgent: return "agent";
  }
  return "user";
}

std::optional<ActorType> ParseActorType(const std::string& name) {
  for (ActorType t : {ActorType::kUser, ActorType::kImport, ActorType::kSync, ActorType::kScript, ActorType::kAgent})
    if (name == ActorTypeName(t)) return t;
  return std::nullopt;
}

bool ValidId(const std::string& id) { return crescent::sync::CommandIdOk(id); }

Json ToJson(const Command& command) {
  Json actor = Json::MakeObject();
  actor.Set("type", ActorTypeName(command.actor.type));
  if (!command.actor.name.empty()) actor.Set("name", command.actor.name);
  Json ops = Json::MakeArray();
  for (const Json& op : command.ops) ops.Push(op);
  Json out = Json::MakeObject();
  out.Set("v", 2);
  out.Set("id", command.id);
  out.Set("actor", std::move(actor));
  out.Set("cause", command.cause);
  out.Set("at", command.at_ms);
  out.Set("ops", std::move(ops));
  return out;
}

std::optional<Command> FromJson(const Json& json) {
  if (!crescent::sync::ValidateCommand(json) || !crescent::sync::ValidateAuthoredOps(json)) return std::nullopt;
  Command command;
  command.id = json.Get("id")->as_string();
  const Json& actor = *json.Get("actor");
  command.actor.type = *ParseActorType(actor.Get("type")->as_string());
  if (const Json* name = actor.Get("name")) command.actor.name = name->as_string();
  command.cause = json.Get("cause")->as_string();
  if (const Json* at = json.Get("at")) command.at_ms = at->as_int();
  command.ops = json.Get("ops")->items();
  return command;
}

Verb VerbOf(const Json& op) {
  Verb verb;
  if (const Json* name = op.Get("op")) if (name->is_string()) verb.op = name->as_string();
  if (verb.op == "collection.put" || verb.op == "collection.delete")
    if (const Json* collection = op.Get("collection")) if (collection->is_string()) verb.collection = collection->as_string();
  return verb;
}

}  // namespace crescent::command
