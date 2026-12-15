// Copyright 2026 Crescent Authors. MIT License.
// The command layer against the sync core's own reducer as the executor: the same commands the sync core would send are applied, recorded, denied by policy and
// taken back, so what the layer produces is checked against what the core accepts, byte for byte.
#include <cstdio>
#include <memory>
#include <set>
#include <string>

#include "native/core/command/command.h"
#include "native/core/command/inverse.h"
#include "native/core/command/layer.h"
#include "native/core/command/policy.h"
#include "native/core/sync/model.h"

using namespace crescent::command;
namespace csync = crescent::sync;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); } }

Json Op(const char* kind, std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); o.Set("op", kind); for (const auto& f : fields) o.Set(f.first, f.second); return o; }
Json Meta(const char* name) { Json m = Json::MakeObject(); m.Set("name", name); return m; }
Json Content(const char* url, const char* title) { Json c = Json::MakeObject(); c.Set("url", url); c.Set("title", title); return c; }
Json Create(const char* id, const char* type, const char* parent, const char* pos, const char* field, Json group) {
  return Op("node.create", {{"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json(pos)}, {field, std::move(group)}});
}
Json Move(const char* id, const char* parent, const char* pos) { return Op("node.move", {{"id", Json(id)}, {"parent", Json(parent)}, {"pos", Json(pos)}}); }

// The reducer of the sync core as an executor over a State, with the inverse of every op that applied.
class ReducerExecutor : public Executor {
 public:
  csync::State state;
  int64_t seq = 0;
  int executed = 0;
  Outcome Execute(const Command& command) override {
    ++executed;
    Outcome out;
    const csync::State before_state = state;
    csync::ApplyContext ctx;
    ctx.seq = ++seq; ctx.device = "device"; ctx.base_seq = 0; ctx.track = true;
    const size_t before = state.conflicts.size();
    csync::ApplyCommand(&state, ToJson(command), ctx);
    out.codes.assign(command.ops.size(), std::string());
    for (size_t i = before; i < state.conflicts.size(); ++i) {
      const csync::Conflict& c = state.conflicts[i];
      if (c.code == "CONCURRENT_OVERWRITE") continue;
      if (c.op < 0) out.codes.assign(command.ops.size(), c.code);
      else out.codes[static_cast<size_t>(c.op)] = c.code;
    }
    const Inverse inverse = InverseBetween(before_state, state);  // what the command did, with the reducer's own side effects
    out.inverse = inverse.ops; out.undoable = inverse.undoable; out.touched = inverse.touched;
    return out;
  }
  const csync::Node* Node(const std::string& id) const { auto it = state.nodes.find(id); return it == state.nodes.end() ? nullptr : &it->second; }
};

struct Rig {
  ReducerExecutor executor;
  int64_t clock = 1000;
  int counter = 0;
  std::unique_ptr<CommandLayer> layer;
  Rig() { layer = std::make_unique<CommandLayer>(&executor, [this] { return "gen-" + std::to_string(++counter); }, [this] { return clock += 10; }); }
  Command Make(const char* id, Actor actor, const char* cause, std::vector<Json> ops) {
    Command c; c.id = id; c.actor = actor; c.cause = cause; c.ops = std::move(ops);
    return c;
  }
  // a Profile, a Space and a few pins, made by the person
  void Seed() {
    const Actor user{ActorType::kUser, "seed"};
    Check(layer->Apply(Origin::kLocal, Make("seed-1", user, "seed", {Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                                                                      Create("work", "space", "prof", "j", "meta", Meta("Work")), Create("fold", "folder", "home", "i", "meta", Meta("Folder"))})).ok, "seed the tree");
  }
};

struct Recorder : CommandLayer::Observer {
  std::vector<std::string> ids;
  std::vector<bool> remote;
  void OnCommandApplied(const Command& c, const Result& r) override { ids.push_back(c.id); remote.push_back(r.remote); }
};

void Types() {
  g_scenario = "types";
  Command c;
  c.id = "c-1"; c.actor = {ActorType::kScript, "applescript"}; c.cause = "run-7"; c.at_ms = 5; c.ops = {Create("prof", "profile", "root", "i", "meta", Meta("P"))};
  const Json json = ToJson(c);
  Check(csync::ValidateCommand(json) && csync::ValidateAuthoredOps(json), "a command is the shape the sync core sends");
  Check(csync::CanonicalJson(json) == "{\"actor\":{\"name\":\"applescript\",\"type\":\"script\"},\"at\":5,\"cause\":\"run-7\",\"id\":\"c-1\",\"ops\":[{\"id\":\"prof\",\"meta\":{\"name\":\"P\"},\"op\":\"node.create\",\"parent\":\"root\",\"pos\":\"i\",\"type\":\"profile\"}],\"v\":2}", "and its canonical text is the spec's");
  const std::optional<Command> back = FromJson(json);
  Check(back && back->id == "c-1" && back->actor == c.actor && back->cause == "run-7" && back->at_ms == 5 && back->ops.size() == 1, "it round trips");
  Check(csync::CanonicalJson(ToJson(*back)) == csync::CanonicalJson(json), "to the same bytes");
  for (const char* bad : {"{}", "{\"v\":2}", "{\"v\":3,\"id\":\"a\",\"actor\":{\"type\":\"user\"},\"cause\":\"a\",\"ops\":[{}]}"}) Check(!FromJson(csync::ParseJson(bad)), std::string("refused: ") + bad);
  Json odd = json;
  Json* ops = odd.Get("ops");
  ops->items()[0].Set("cookies", "a=b");
  Check(!FromJson(odd), "an op with a field that is not syncable is refused");
  Json unknown = json;
  unknown.Get("ops")->items()[0] = Op("site.storage", {{"origin", Json("https://example.com")}});
  Check(!FromJson(unknown), "so is an op of an unknown kind");
  Check(ValidId("abc-DEF_9") && !ValidId("") && !ValidId("a b") && !ValidId(std::string(129, 'a')), "ids are 1 to 128 of letters, digits, _ and -");
  Check(*ParseActorType("agent") == ActorType::kAgent && !ParseActorType("robot"), "the five actor types");
}

void Policy_() {
  g_scenario = "policy";
  Policy policy;
  const Actor user{ActorType::kUser, "menu"}, import{ActorType::kImport, "arc-import"}, sync_actor{ActorType::kSync, ""}, script{ActorType::kScript, "applescript"}, agent{ActorType::kAgent, "x"};
  const Json create = Create("p", "pin", "home", "i", "content", Content("https://example.com/", "T"));
  const Json purge = Op("node.purge", {{"id", Json("p")}});
  const Json put = Op("collection.put", {{"collection", Json("settings")}, {"key", Json("k")}, {"value", Json(1)}});
  Check(policy.Allowed(Origin::kLocal, user, create) && policy.Allowed(Origin::kLocal, user, purge), "a person may do everything");
  Check(policy.Allowed(Origin::kLocal, import, create) && !policy.Allowed(Origin::kLocal, import, purge), "an import may create and edit but not purge");
  Check(!policy.Allowed(Origin::kLocal, sync_actor, create), "sync is the transport, never an author: a local call cannot claim to be it");
  Check(policy.Allowed(Origin::kRemote, user, create) && policy.Allowed(Origin::kRemote, script, create) && policy.Allowed(Origin::kRemote, import, purge) && policy.Allowed(Origin::kRemote, sync_actor, create),
        "another device's command was authenticated by the journal and keeps the actor its author gave it, whoever that was");
  Check(!policy.Allowed(Origin::kLocal, script, create) && !policy.Allowed(Origin::kLocal, script, put), "a script has nothing until it is granted something");
  Check(!policy.Allowed(Origin::kLocal, agent, create), "an agent is never allowed to act here");
  Check(!policy.Allowed(Origin::kLocal, user, Op("site.storage", {{"origin", Json("x")}})), "an op nobody knows is not allowed to anyone here");
  Check(policy.Allowed(Origin::kRemote, user, Op("site.storage", {{"origin", Json("x")}})), "but another device's may carry one a newer version added: the reducer reports it per op");

  Json table = Json::MakeObject();
  table.Set("v", 1);
  Json grants = Json::MakeArray();
  Json grant = Json::MakeObject();
  grant.Set("type", "script"); grant.Set("name", "applescript");
  Json verbs = Json::MakeArray(); verbs.Push("node.create"); verbs.Push("node.move"); verbs.Push("collection.put");
  grant.Set("verbs", verbs);
  Json collections = Json::MakeArray(); collections.Push("shortcuts");
  grant.Set("collections", collections);
  grants.Push(grant);
  table.Set("grants", grants);
  Check(!policy.SetTable(script, table) && !policy.SetTable(agent, table) && !policy.SetTable(import, table) && !policy.SetTable(sync_actor, table), "only a person edits the table");
  Check(policy.grants().empty(), "and a refused edit changes nothing");
  Check(policy.SetTable(user, table), "the person grants a script some verbs");
  Check(policy.Allowed(Origin::kLocal, script, create) && policy.Allowed(Origin::kLocal, script, Move("p", "home", "j")), "the script may now do those");
  Check(!policy.Allowed(Origin::kLocal, script, purge) && !policy.Allowed(Origin::kLocal, script, Op("node.trash", {{"id", Json("p")}})), "and nothing else");
  Check(!policy.Allowed(Origin::kLocal, script, put), "a collection write needs the collection named: settings is not granted");
  Check(policy.Allowed(Origin::kLocal, script, Op("collection.put", {{"collection", Json("shortcuts")}, {"key", Json("k")}, {"value", Json(1)}})), "shortcuts is");
  Check(!policy.Allowed(Origin::kLocal, {ActorType::kScript, "other-tool"}, create), "a grant by name covers that surface only");
  Check(csync::CanonicalJson(policy.TableJson()) == csync::CanonicalJson(table), "the table reads back as it was written");
  // a table that grants too much, or is not the shape, is refused whole
  for (const char* bad : {"{\"v\":1,\"grants\":[{\"type\":\"user\",\"verbs\":[\"node.create\"]}]}", "{\"v\":1,\"grants\":[{\"type\":\"agent\",\"verbs\":[\"node.create\"]}]}",
                          "{\"v\":1,\"grants\":[{\"type\":\"script\",\"verbs\":[\"site.storage\"]}]}", "{\"v\":1,\"grants\":[{\"type\":\"script\",\"verbs\":[],\"collections\":[\"cookies\"]}]}",
                          "{\"v\":2,\"grants\":[]}", "{\"v\":1,\"grants\":{}}", "{\"v\":1,\"grants\":[],\"extra\":1}"}) {
    Policy fresh;
    Check(!fresh.SetTable(user, csync::ParseJson(bad)) && fresh.grants().empty(), std::string("refused: ") + bad);
  }
  Check(policy.SetTable(user, csync::ParseJson("{\"v\":1,\"grants\":[]}")) && !policy.Allowed(Origin::kLocal, script, create), "the person can take it all back");
}

void ApplyAndJournal() {
  g_scenario = "apply and journal";
  Rig rig;
  Recorder seen;
  rig.layer->AddObserver(&seen);
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"};
  Check(rig.executor.Node("fold") && rig.executor.Node("work"), "the tree is there");
  const Result r = rig.layer->Apply(Origin::kLocal, rig.Make("c-2", user, "gesture-1", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One"))}));
  Check(r.ok && r.error.empty() && r.ops.size() == 1 && r.ops[0].empty() && !r.remote, "a command is applied");
  Check(seen.ids.size() == 2 && seen.ids[1] == "c-2" && !seen.remote[1], "observers hear it (the sync outbox among them)");
  // each op stands on its own: one that cannot apply is reported and the rest apply
  const Result partial = rig.layer->Apply(Origin::kLocal, rig.Make("c-3", user, "gesture-2", {Move("nope", "home", "a"), Create("p2", "pin", "fold", "b", "content", Content("https://example.com/2", "Two"))}));
  Check(!partial.ok && partial.error.empty() && partial.ops[0] == "NODE_MISSING" && partial.ops[1].empty() && rig.executor.Node("p2"), "an op the state refuses does not stop the others");
  // a command id is used once
  const int before = rig.executor.executed;
  const Result again = rig.layer->Apply(Origin::kLocal, rig.Make("c-2", user, "gesture-1", {Create("p3", "pin", "fold", "c", "content", Content("https://example.com/3", "Three"))}));
  Check(again.error == "DUPLICATE" && rig.executor.executed == before && !rig.executor.Node("p3"), "a command id seen before is not run again");
  // a command that is not the spec's shape never reaches the executor
  Command bad = rig.Make("c-4", user, "gesture-3", {});
  Check(rig.layer->Apply(Origin::kLocal, bad).error == "INVALID_COMMAND" && rig.executor.executed == before, "no ops: invalid");
  Command spaced = rig.Make("has space", user, "gesture-3", {Move("p1", "fold", "z")});
  Check(rig.layer->Apply(Origin::kLocal, spaced).error == "INVALID_COMMAND", "a bad id: invalid");
  Command site = rig.Make("c-5", user, "gesture-3", {Op("site.storage", {{"origin", Json("x")}})});
  Check(rig.layer->Apply(Origin::kLocal, site).error == "INVALID_COMMAND", "an unknown op kind is not authored locally");
  // the journal says what happened, without content
  const std::string lines = rig.layer->journal().ToJsonLines();
  Check(lines.find("\"verdict\":\"applied\"") != std::string::npos && lines.find("\"verdict\":\"partial\"") != std::string::npos && lines.find("\"verdict\":\"duplicate\"") != std::string::npos &&
        lines.find("\"verdict\":\"invalid\"") != std::string::npos && lines.find("https://example.com") == std::string::npos, "applied, partial, duplicate and invalid are in the journal, and no page address is");
  Journal small(3);
  for (int i = 0; i < 5; ++i) { JournalEntry e; e.command_id = "x" + std::to_string(i); small.Push(e); }
  Check(small.entries().size() == 3 && small.entries().front().command_id == "x2" && small.entries().back().seq == 5, "the journal is a ring");
}

void DenyByDefault() {
  g_scenario = "deny by default";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"}, script{ActorType::kScript, "applescript"}, agent{ActorType::kAgent, "x"};
  Recorder seen;
  rig.layer->AddObserver(&seen);
  const std::string hash_before = csync::CanonicalJson(csync::SerializeState(rig.executor.state));
  const int executed = rig.executor.executed;
  Command c = rig.Make("s-1", script, "run-1", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One"))});
  Result r = rig.layer->Apply(Origin::kLocal, c);
  Check(r.error == "DENIED" && r.ops[0] == "DENIED" && !r.ok, "a script is denied before it is granted anything");
  Check(rig.executor.executed == executed && csync::CanonicalJson(csync::SerializeState(rig.executor.state)) == hash_before && seen.ids.empty(), "nothing ran, nothing changed, nobody was told");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("s-2", agent, "run-1", {Move("fold", "work", "a")})).error == "DENIED", "an agent is denied");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("s-3", {ActorType::kSync, ""}, "x", {Move("fold", "work", "a")})).error == "DENIED", "a local command cannot claim to be sync");
  Result remote_user = rig.layer->Apply(Origin::kRemote, rig.Make("s-4", user, "x", {Move("fold", "work", "a")}));
  Check(remote_user.ok && remote_user.remote && rig.executor.Node("fold")->parent == "work", "another device's command keeps its author's actor and is applied, flagged remote");
  Check(rig.layer->UndoDepth(user) == 0, "and is not undoable here, whoever its actor was");
  Check(rig.layer->journal().ToJsonLines().find("\"verdict\":\"denied\"") != std::string::npos, "and each denial is in the journal");
  // the person grants create and move, not trash: a command with one of each is denied whole
  Check(rig.layer->policy().SetTable(user, csync::ParseJson("{\"v\":1,\"grants\":[{\"type\":\"script\",\"name\":\"applescript\",\"verbs\":[\"node.create\",\"node.move\"]}]}")), "grant");
  r = rig.layer->Apply(Origin::kLocal, rig.Make("s-5", script, "run-2", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One")), Op("node.trash", {{"id", Json("fold")}})}));
  Check(r.error == "DENIED" && r.ops[0] == "NOT_RUN" && r.ops[1] == "DENIED" && !rig.executor.Node("p1"), "a command with one op not allowed does not half run");
  r = rig.layer->Apply(Origin::kLocal, rig.Make("s-6", script, "run-3", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One"))}));
  Check(r.ok && rig.executor.Node("p1") && !seen.ids.empty() && seen.ids.back() == "s-6", "an allowed one runs, and observers hear it");
  const Journal& journal = rig.layer->journal();
  Check(journal.entries().back().actor == script && journal.entries().back().cause == "run-3", "the journal says which actor and cause");
}

void RemoteCommands() {
  g_scenario = "remote commands";
  Rig rig;
  Recorder seen;
  rig.layer->AddObserver(&seen);
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"}, remote_actor{ActorType::kUser, "phone"};  // another device's person, as that device recorded them
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("c-2", user, "g1", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One"))})).ok, "a local pin");
  const size_t local_depth = rig.layer->UndoDepth(user);
  const Result remote = rig.layer->Apply(Origin::kRemote, rig.Make("r-1", remote_actor, "other-device", {Op("node.setContent", {{"id", Json("p1")}, {"content", Content("https://example.com/changed", "Changed")}})}));
  Check(remote.ok && remote.remote && seen.remote.back(), "another device's command is applied and flagged: the outbox must not send it back");
  Check(rig.layer->UndoDepth(remote_actor) == 0 && rig.layer->UndoDepth(user) == local_depth, "and it is not undoable here");
  // what the other device wrote is not ours to undo: undoing our own earlier edit of the same pin would erase theirs
  const Result mine = rig.layer->Apply(Origin::kLocal, rig.Make("c-3", user, "g2", {Op("node.setContent", {{"id", Json("p1")}, {"content", Content("https://example.com/mine", "Mine")}})}));
  Check(mine.ok, "a local edit");
  Check(rig.layer->Apply(Origin::kRemote, rig.Make("r-2", remote_actor, "other-device", {Op("node.setContent", {{"id", Json("p1")}, {"content", Content("https://example.com/theirs", "Theirs")}})})).ok, "then theirs");
  const Result undo = rig.layer->Undo(user);
  Check(undo.error == "CONFLICT", "undo refuses to restore what another device wrote since");
  Check(rig.executor.Node("p1")->content->Get("url")->as_string() == "https://example.com/theirs", "and their edit stands");
}

void Undo() {
  g_scenario = "undo";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"}, drag{ActorType::kUser, "drag"}, script{ActorType::kScript, "applescript"};
  Check(rig.layer->policy().SetTable(user, csync::ParseJson("{\"v\":1,\"grants\":[{\"type\":\"script\",\"name\":\"applescript\",\"verbs\":[\"node.create\",\"node.move\",\"node.setContent\",\"node.trash\"]}]}")), "grant");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-1", user, "g1", {Create("p1", "pin", "fold", "a", "content", Content("https://example.com/1", "One"))})).ok, "create a pin");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-2", user, "g2", {Move("p1", "home", "b")})).ok && rig.executor.Node("p1")->parent == "home", "move it");
  // undo takes back the newest thing this actor did, as a recorded command whose cause is the command it undoes
  Result r = rig.layer->Undo(user);
  Check(r.ok && rig.executor.Node("p1")->parent == "fold" && rig.executor.Node("p1")->pos == "a", "undo puts the pin back where it was");
  const JournalEntry& undo_entry = rig.layer->journal().entries().back();
  Check(undo_entry.cause == "u-2" && undo_entry.verdict == "applied" && undo_entry.actor == user, "the undo is in the journal, caused by what it undid");
  Check(rig.layer->Redo(user).ok && rig.executor.Node("p1")->parent == "home", "redo does it again");
  Check(rig.layer->Undo(user).ok && rig.layer->Undo(user).ok && rig.executor.Node("p1")->parent == "trash", "undoing the redone move and then the create trashes the pin");
  Check(rig.layer->Undo(user).error == "NOTHING_TO_UNDO", "then nothing is left of that actor's");
  // another surface of the same kind is its own history, and so is a script
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-3", drag, "g3", {Create("p2", "pin", "fold", "c", "content", Content("https://example.com/2", "Two"))})).ok, "a drag");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-4", script, "run-1", {Create("p3", "pin", "fold", "d", "content", Content("https://example.com/3", "Three"))})).ok, "a script");
  Check(rig.layer->UndoDepth(drag) == 1 && rig.layer->UndoDepth(script) == 1 && rig.layer->UndoDepth(user) == 0, "one history per actor");
  Check(rig.layer->Undo(user).error == "NOTHING_TO_UNDO" && rig.executor.Node("p3") && rig.executor.Node("p2"), "the person's undo does not touch the script's work");
  Check(rig.layer->Undo(script).ok && rig.executor.Node("p3")->parent == "trash" && rig.executor.Node("p2")->parent == "fold", "the script's does");
  // a conflict: someone else wrote the same node after
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-5", user, "g5", {Move("p2", "home", "e")})).ok, "the person moves the drag's pin");
  Check(rig.layer->Undo(drag).error == "CONFLICT" && rig.executor.Node("p2")->parent == "home", "the drag's undo would overwrite the person's move: refused, and nothing changed");
  // an older record can be undone once the newer one is
  Check(rig.layer->Undo(user).ok && rig.executor.Node("p2")->parent == "fold", "undo the move");
  Check(rig.layer->Undo(drag).ok && rig.executor.Node("p2")->parent == "trash", "and now the drag's create can be undone");
  // a purge cannot be taken back, and it stands between what came before
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-6", user, "g6", {Op("node.purge", {{"id", Json("p2")}})})).ok, "purge");
  Check(rig.layer->Undo(user).error == "NOT_UNDOABLE", "a purge is reported, not skipped");
  Check(rig.layer->Undo(user).error == "NOTHING_TO_UNDO", "and consumed");
  // a new action ends the redo chain
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-7", user, "g7", {Create("p4", "pin", "fold", "f", "content", Content("https://example.com/4", "Four"))})).ok && rig.layer->Undo(user).ok, "create, undo");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("u-8", user, "g8", {Create("p5", "pin", "fold", "g", "content", Content("https://example.com/5", "Five"))})).ok, "another action");
  Check(rig.layer->Redo(user).error == "NOTHING_TO_REDO", "ends what could be redone");
}

void CollectionsAndSettings() {
  g_scenario = "collections";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "settings"};
  auto put = [&](const char* id, const char* key, Json value) { return rig.layer->Apply(Origin::kLocal, rig.Make(id, user, id, {Op("collection.put", {{"collection", Json("settings")}, {"key", Json(key)}, {"value", std::move(value)}})})); };
  Check(put("s-1", "theme", Json("dark")).ok, "set a setting");
  Check(put("s-2", "theme", Json("light")).ok, "change it");
  Check(rig.layer->Undo(user).ok && rig.executor.state.collections["settings"]["theme"].value.as_string() == "dark", "undo puts the old value back");
  Check(rig.layer->Undo(user).ok && rig.executor.state.collections["settings"].count("theme") == 0, "and undoing the first removes the record");
  Check(rig.layer->Redo(user).ok && rig.executor.state.collections["settings"]["theme"].value.as_string() == "dark", "redo brings it back");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("s-3", user, "s-3", {Op("collection.delete", {{"collection", Json("settings")}, {"key", Json("theme")}})})).ok &&
        rig.layer->Undo(user).ok && rig.executor.state.collections["settings"]["theme"].value.as_string() == "dark", "a delete is undone by putting the record back");
}

void BulkUndoByCause() {
  g_scenario = "bulk undo";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"}, script{ActorType::kScript, "applescript"};
  Check(rig.layer->policy().SetTable(user, csync::ParseJson("{\"v\":1,\"grants\":[{\"type\":\"script\",\"name\":\"applescript\",\"verbs\":[\"node.create\",\"node.move\"]}]}")), "grant");
  // a Move to of twelve pins is one command; undoing its cause takes all of them back at once
  static char ids[12][8];
  static char poses[12][2];
  std::vector<Json> make;
  for (int i = 0; i < 12; ++i) {
    std::snprintf(ids[i], sizeof ids[i], "t%02d", i);
    poses[i][0] = static_cast<char>('a' + i); poses[i][1] = 0;
    make.push_back(Create(ids[i], "pin", "home", poses[i], "content", Content("https://example.com/t", "T")));
  }
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("m-0", user, "make", make)).ok, "twelve pins");
  std::vector<Json> moves;
  for (int i = 0; i < 12; ++i) moves.push_back(Move(ids[i], "fold", poses[i]));
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("m-1", user, "move-to-1", moves)).ok && rig.executor.Node("t07")->parent == "fold", "Move to, as one command");
  std::vector<Result> undone = rig.layer->UndoCause("move-to-1");
  Check(undone.size() == 1 && undone[0].ok && rig.executor.Node("t07")->parent == "home" && rig.executor.Node("t00")->parent == "home", "one undo takes all twelve back");
  // a script run that made three commands under one cause is taken back whole, newest first
  for (int i = 0; i < 3; ++i) {
    char id[8], pin[8];
    std::snprintf(id, sizeof id, "run-%d", i); std::snprintf(pin, sizeof pin, "sp%d", i);
    Check(rig.layer->Apply(Origin::kLocal, rig.Make(id, script, "script-run-9", {Create(pin, "pin", "fold", std::string(1, static_cast<char>('n' + i)).c_str(), "content", Content("https://example.com/s", "S"))})).ok, "a script command");
  }
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("p-1", user, "personal", {Create("mine", "pin", "fold", "zz", "content", Content("https://example.com/m", "M"))})).ok, "and one of the person's, in between in time");
  undone = rig.layer->UndoCause("script-run-9");
  Check(undone.size() == 3 && undone[0].ok && undone[1].ok && undone[2].ok, "three undone");
  Check(rig.executor.Node("sp0")->parent == "trash" && rig.executor.Node("sp1")->parent == "trash" && rig.executor.Node("sp2")->parent == "trash" && rig.executor.Node("mine")->parent == "fold", "the script's work is gone and the person's is not");
  Check(rig.layer->UndoCause("no-such-cause").empty(), "an unknown cause undoes nothing");
  // a bulk undo stops at the first record someone else has written since
  for (int i = 0; i < 2; ++i) {
    char id[8], pin[8];
    std::snprintf(id, sizeof id, "r2-%d", i); std::snprintf(pin, sizeof pin, "tp%d", i);
    Check(rig.layer->Apply(Origin::kLocal, rig.Make(id, script, "script-run-10", {Create(pin, "pin", "fold", std::string(1, static_cast<char>('n' + i)).c_str(), "content", Content("https://example.com/s", "S"))})).ok, "script again");
  }
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("p-2", user, "personal-2", {Move("tp0", "home", "k")})).ok, "the person moves the first of them");
  undone = rig.layer->UndoCause("script-run-10");
  Check(undone.size() == 2 && undone[0].ok && undone[1].error == "CONFLICT" && rig.executor.Node("tp1")->parent == "trash" && rig.executor.Node("tp0")->parent == "home", "the newest is undone, the one the person moved is left as they put it, and it says why");
}

void Inverses() {
  g_scenario = "inverses";
  csync::State before;
  Command setup; setup.id = "i-1"; setup.actor = {ActorType::kUser, ""}; setup.cause = "i-1";
  setup.ops = {Create("prof", "profile", "root", "i", "meta", Meta("P")), Create("home", "space", "prof", "i", "meta", Meta("Home")), Create("work", "space", "prof", "j", "meta", Meta("Work")),
               Create("p", "pin", "home", "a", "content", Content("https://example.com/", "T"))};
  csync::ApplyCommand(&before, ToJson(setup), {1, "d", 0, true});
  auto after_of = [&](std::vector<Json> ops) {
    csync::State after = before;
    Command c = setup; c.id = "i-2"; c.ops = std::move(ops);
    csync::ApplyCommand(&after, ToJson(c), {2, "d", 0, true});
    return after;
  };
  Inverse made = InverseBetween(before, after_of({Create("q", "pin", "home", "b", "content", Content("https://example.com/", "T"))}));
  Check(made.undoable && made.ops.size() == 1 && made.ops[0].Get("op")->as_string() == "node.trash" && made.touched == std::vector<std::string>{"q"}, "a create is taken back by trashing the node");
  Inverse moved = InverseBetween(before, after_of({Move("p", "work", "z")}));
  Check(moved.ops.size() == 1 && moved.ops[0].Get("parent")->as_string() == "home" && moved.ops[0].Get("pos")->as_string() == "a", "a move goes back to where the node was");
  Inverse set = InverseBetween(before, after_of({Op("node.setContent", {{"id", Json("p")}, {"content", Content("https://example.com/new", "N")}})}));
  Check(set.ops.size() == 1 && set.ops[0].Get("content")->Get("title")->as_string() == "T", "a set goes back to the old group");
  Check(InverseBetween(before, after_of({Move("missing", "work", "z")})).ops.empty(), "a command that changed nothing has no inverse");
  Check(!InverseBetween(before, after_of({Op("node.trash", {{"id", Json("p")}}), Op("node.purge", {{"id", Json("p")}})})).undoable, "a purge is not undoable");
  // the same node changed twice in one command is restored to what it was before the command, and listed once
  Inverse twice = InverseBetween(before, after_of({Move("p", "work", "x"), Move("p", "home", "y")}));
  Check(twice.ops.size() == 1 && twice.ops[0].Get("parent")->as_string() == "home" && twice.touched.size() == 1, "twice in one command: back to the start, one touched entry");
}

// A split of two panes dissolves when a pane leaves it (the other pane goes to the split's place and the split to the Trash): undoing the move must bring the
// split back whole, not move one pane into a split that is in the Trash.
void SplitUndo() {
  g_scenario = "split undo";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"};
  Json layout = Json::MakeObject();
  layout.Set("orientation", "horizontal");
  Json children = Json::MakeArray(); children.Push("pa"); children.Push("pb");
  layout.Set("children", children);
  Json ratios = Json::MakeArray(); ratios.Push(5000); ratios.Push(5000);
  layout.Set("ratios", ratios);
  layout.Set("focus", "pa");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("sp-1", user, "make", {Create("sp", "split", "fold", "m", "layout", layout), Create("pa", "pin", "sp", "a", "content", Content("https://example.com/a", "A")),
                                                                         Create("pb", "pin", "sp", "b", "content", Content("https://example.com/b", "B"))})).ok &&
        rig.executor.Node("sp")->parent == "fold" && rig.executor.Node("pa")->parent == "sp", "a split of two panes");
  const std::string whole = csync::CanonicalJson(csync::SerializeState(rig.executor.state));
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("sp-2", user, "pull-out", {Move("pa", "home", "c")})).ok && rig.executor.Node("sp")->parent == "trash" && rig.executor.Node("pb")->parent == "fold", "a pane leaves: the split dissolves");
  Check(rig.layer->Undo(user).ok, "undo");
  Check(csync::CanonicalJson(csync::SerializeState(rig.executor.state)) == whole, "the split, its panes and its layout are back exactly as they were");
}

void RedoChainsAndRepeatedWrites() {
  g_scenario = "redo chains";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "settings"};
  auto put = [&](const char* id, Json value) { return rig.layer->Apply(Origin::kLocal, rig.Make(id, user, id, {Op("collection.put", {{"collection", Json("settings")}, {"key", Json("theme")}, {"value", std::move(value)}})})); };
  Check(put("w-1", Json("dark")).ok && put("w-2", Json("light")).ok && put("w-3", Json("mono")).ok, "set one setting three times");
  Check(rig.layer->Undo(user).ok && rig.layer->Undo(user).ok && rig.layer->Undo(user).ok && rig.executor.state.collections["settings"].count("theme") == 0, "undo all three");
  Check(rig.layer->Redo(user).ok && rig.layer->Redo(user).ok && rig.layer->Redo(user).ok && rig.executor.state.collections["settings"]["theme"].value.as_string() == "mono", "redo all three: each redo is still allowed after the one before it");
  Check(rig.layer->Undo(user).ok && rig.executor.state.collections["settings"]["theme"].value.as_string() == "light", "and the redone commands can be undone again");
  // one command that writes the same node twice does not make the older command's undo fail
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("w-4", user, "g4", {Create("n1", "pin", "fold", "a", "content", Content("https://example.com/1", "1"))})).ok, "a pin");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("w-5", user, "g5", {Op("node.setContent", {{"id", Json("n1")}, {"content", Content("https://example.com/2", "2")}}),
                                                                     Op("node.setContent", {{"id", Json("n1")}, {"content", Content("https://example.com/3", "3")}})})).ok, "two edits of it in one command");
  Check(rig.layer->Undo(user).ok && rig.executor.Node("n1")->content->Get("title")->as_string() == "1", "undone to what it was before the command");
  Check(rig.layer->Undo(user).ok && rig.executor.Node("n1")->parent == "trash", "and the earlier command is still undoable");
}

// A tab moved out of the Archive into a Space becomes a pin (a page's type follows its container; the Archive keeps what it was). Undo must give the tab back,
// not leave a pin in the Archive.
void PageTypeRestore() {
  g_scenario = "page type";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"};
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("pt-1", user, "g1", {Create("t1", "tab", "archive:home", "a", "content", Content("https://example.com/t", "T"))})).ok && rig.executor.Node("t1")->type == "tab", "a tab in the Archive");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("pt-2", user, "g2", {Move("t1", "home", "k")})).ok && rig.executor.Node("t1")->type == "pin", "moved into a Space it is a pin");
  Check(rig.layer->Undo(user).ok && rig.executor.Node("t1")->type == "tab" && rig.executor.Node("t1")->parent == "archive:home" && rig.executor.Node("t1")->pos == "a", "undo gives back the tab, in the Archive, where it was");
  Check(rig.layer->Redo(user).ok && rig.executor.Node("t1")->type == "pin" && rig.executor.Node("t1")->parent == "home", "and redo makes it a pin again");
}

// Undoing a command can take more ops than the command had (a split that dissolves comes back with its panes and layout). An undo is a command, and a command
// has at most 256 ops, so one whose undo would be longer is not undoable (reported, not half done); one that fits is restored exactly.
void LongInverse() {
  g_scenario = "long inverse";
  const Actor user{ActorType::kUser, "menu"};
  auto pos = [](int i) { return std::string(1, static_cast<char>('a' + i / 26)) + std::string(1, static_cast<char>('a' + i % 26)); };
  for (int count : {20, 65}) {
    Rig rig;
    rig.Seed();
    std::vector<Json> make;
    for (int i = 0; i < count; ++i) {
      const std::string split = "sp" + std::to_string(i), a = "xa" + std::to_string(i), b = "xb" + std::to_string(i);
      Json layout = Json::MakeObject();
      layout.Set("orientation", "horizontal");
      Json children = Json::MakeArray(); children.Push(a); children.Push(b);
      layout.Set("children", children);
      Json ratios = Json::MakeArray(); ratios.Push(5000); ratios.Push(5000);
      layout.Set("ratios", ratios);
      layout.Set("focus", a);
      make.push_back(Create(split.c_str(), "split", "fold", pos(i).c_str(), "layout", layout));
      make.push_back(Create(a.c_str(), "pin", split.c_str(), "a", "content", Content("https://example.com/a", "A")));
      make.push_back(Create(b.c_str(), "pin", split.c_str(), "b", "content", Content("https://example.com/b", "B")));
    }
    Check(rig.layer->Apply(Origin::kLocal, rig.Make("li-1", user, "make", make)).ok, std::to_string(count) + " splits of two panes");
    const std::string whole = csync::CanonicalJson(csync::SerializeState(rig.executor.state));
    std::vector<Json> pull;
    for (int i = 0; i < count; ++i) { const std::string a = "xa" + std::to_string(i); pull.push_back(Move(a.c_str(), "home", pos(i).c_str())); }
    Check(rig.layer->Apply(Origin::kLocal, rig.Make("li-2", user, "pull", pull)).ok && rig.executor.Node("sp0")->parent == "trash", "a pane leaves each: they all dissolve");
    const Result undo = rig.layer->Undo(user);
    if (count == 20) {
      Check(undo.ok && csync::CanonicalJson(csync::SerializeState(rig.executor.state)) == whole, "20 fit in a command: every split is back exactly as it was");
      Check(rig.layer->Redo(user).ok && rig.executor.Node("sp0")->parent == "trash", "and redo does it again");
    } else {
      Check(undo.error == "NOT_UNDOABLE" && rig.executor.Node("sp0")->parent == "trash", "65 would need 260 ops: not undoable, and nothing is half restored");
      Check(rig.layer->Undo(user).error == "CONFLICT", "and the older command that made those nodes now conflicts with the change that cannot be undone, as it should");
    }
  }
}

void PartialUndo() {
  g_scenario = "partial undo";
  Rig rig;
  rig.Seed();
  const Actor user{ActorType::kUser, "menu"};
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("pu-1", user, "setup", {Create("fa", "folder", "home", "a", "meta", Meta("A")), Create("fb", "folder", "home", "b", "meta", Meta("B")),
                                                                           Create("pa", "pin", "fa", "a", "content", Content("https://example.com/a", "A")), Create("pb", "pin", "fb", "a", "content", Content("https://example.com/b", "B"))})).ok, "two folders with a pin each");
  Check(rig.layer->Apply(Origin::kLocal, rig.Make("pu-2", user, "pull", {Move("pa", "work", "a"), Move("pb", "work", "b")})).ok, "both pins leave in one command");
  // the first folder is trashed and purged by someone else (a remote command): its pin can no longer go back
  Check(rig.layer->Apply(Origin::kRemote, rig.Make("pu-r", {ActorType::kSync, ""}, "other", {Op("node.trash", {{"id", Json("fb")}}), Op("node.purge", {{"id", Json("fb")}})})).ok, "another device purges one folder");
  const Result partial = rig.layer->Undo(user);
  Check(partial.error == "UNDO_PARTIAL" && !partial.ok && partial.ops.size() == 2 && partial.ops[0].empty() && partial.ops[1] == "PARENT_MISSING", "undo restores what it can and says which op did not apply: " + partial.error);
  Check(rig.executor.Node("pa")->parent == "fa" && rig.executor.Node("pb")->parent == "work", "one pin is back and the other stays where it is");
  const Result next = rig.layer->Undo(user);
  Check(next.error == "UNDO_PARTIAL" && rig.executor.Node("fa")->parent == "trash" && rig.executor.Node("pb")->parent == "trash", "the history behind it is not stranded: the next undo runs (partly: one folder is gone for good): " + next.error);
}

void RemoteUnknownOps() {
  g_scenario = "remote unknown ops";
  Rig rig;
  rig.Seed();
  const Actor remote_actor{ActorType::kSync, ""};
  // another device's command may carry an op a newer version added: it is reported per op, and the ops beside it still apply
  Command c = rig.Make("ru-1", remote_actor, "other", {Create("rp", "pin", "fold", "a", "content", Content("https://example.com/r", "R")), Op("future.op", {{"x", Json(1)}})});
  Check(rig.layer->policy().Allowed(Origin::kRemote, remote_actor, c.ops[1]) && !rig.layer->policy().Allowed(Origin::kLocal, {ActorType::kUser, "menu"}, c.ops[1]), "an unknown op is allowed through only as another device's");
  const Result r = rig.layer->Apply(Origin::kRemote, c);
  Check(r.error.empty() && !r.ok && r.ops.size() == 2 && r.ops[0].empty() && r.ops[1] == "UNKNOWN_OP" && rig.executor.Node("rp"), "the known op applied and the unknown one was reported");
}

}  // namespace

int main() {
  try {
    Types();
    Policy_();
    ApplyAndJournal();
    DenyByDefault();
    RemoteCommands();
    Undo();
    CollectionsAndSettings();
    BulkUndoByCause();
    Inverses();
    SplitUndo();
    RedoChainsAndRepeatedWrites();
    PageTypeRestore();
    LongInverse();
    PartialUndo();
    RemoteUnknownOps();
  } catch (const std::exception& e) {
    ++g_failures; std::fprintf(stderr, "FAIL [%s] unexpected exception: %s\n", g_scenario.c_str(), e.what());
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
