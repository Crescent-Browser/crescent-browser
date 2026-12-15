// Copyright 2026 Crescent Authors. MIT License.
// The command layer (issue #69), the part that needs no browser: what a command is, who may issue it, what was done and how to take it back.
//
// Every change to tabs, Spaces, folders, pins and settings is one Command: the shape of sync protocol v2 (SPEC 6.1, 6.6), so the same value goes to the
// device's executors and to the sync core (`DeviceCore::Command`) and a remote device's command arrives in the same form. It records an actor (user,
// import, sync, script; agent is reserved and always denied here) and a cause (one per gesture, Apple Event or import job). Nothing in this directory
// touches Chromium, prefs or the network: the browser supplies an Executor that changes the real state, and the layer around it does the rest.
//
// Standard library plus native/core/sync (its JSON value, and the same shape checks the sync core applies to a command it is about to send).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::command {

using Json = crescent::sync::Json;

enum class ActorType { kUser, kImport, kSync, kScript, kAgent };
const char* ActorTypeName(ActorType type);                          // "user", "import", "sync", "script", "agent"
std::optional<ActorType> ParseActorType(const std::string& name);

struct Actor {
  ActorType type = ActorType::kUser;
  std::string name;  // the surface: "menu", "drag", "applescript", "arc-import"; at most 64 bytes, optional
  std::string Key() const { return std::string(ActorTypeName(type)) + ":" + name; }  // an undo stack and a grant belong to a type and a name
};
inline bool operator==(const Actor& a, const Actor& b) { return a.type == b.type && a.name == b.name; }

// ^[A-Za-z0-9_-]{1,128}$, the same rule as command ids and node ids (SPEC 3).
bool ValidId(const std::string& id);

struct Command {
  std::string id;      // unique on this device
  Actor actor;
  std::string cause;   // what the person (or script) did: every command of one gesture shares it, so one undo can take the gesture back
  int64_t at_ms = 0;   // when, by the device's clock (informative only)
  std::vector<Json> ops;  // SPEC op objects: node.create, node.move, node.setMeta, node.setContent, split.setLayout, node.trash, node.purge, collection.put, collection.delete
};

// {"v":2,"id","actor":{"type","name"?},"cause","at","ops"}: exactly the command DeviceCore::Command and a journal entry carry.
Json ToJson(const Command& command);
// nullopt unless the value is a well-formed command (the sync core's own checks: shape, ids, 1..256 ops) whose ops every reducer knows.
std::optional<Command> FromJson(const Json& json);

// What an op does, for the permission check: its name, and for a collection op the collection it writes.
struct Verb {
  std::string op;
  std::string collection;  // "" for node and split ops
};
Verb VerbOf(const Json& op);

// Where a command came from. A local command is made on this device by one of its own surfaces; a remote one is another device's, read from the journal.
enum class Origin { kLocal, kRemote };

// How an op fared. "" = applied; otherwise the code of SPEC 6.4 (NODE_MISSING, CYCLE, ...) or one of the layer's own: DENIED (policy), NOT_RUN (another op of
// the command was denied).
using OpCode = std::string;

}  // namespace crescent::command
