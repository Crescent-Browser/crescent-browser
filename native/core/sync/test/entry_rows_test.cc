// Copyright 2026 Crescent Authors. MIT License.
// Entry sync in the replica (entry_rows.h; docs/plans/v0.2/entry-sync.md, sections 1.2 to 1.4): `entryRecords` and `entryCommand` over a real Hub, two joined computers and one that knows
// nothing of entry sync, in one process (entry_net.h). The simulation of entry_sync_test.cc runs over the same two actions.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "native/core/sync/test/entry_net.h"

using namespace crescent::sync;
using namespace crescent::sync::entry_test;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 40) std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
}

using Kind = EntryRecord::Kind;
using Fate = Net::Fate;
using Versions = std::set<std::string>;
const char kKey[] = "cfg.panel.notes", kOther[] = "cfg.widget.clock";
const char kA[] = "{\"a\":1}", kB[] = "{\"a\":2}", kC[] = "{\"a\":3}";

std::string Hash(const Net& net, const std::string& value) { return EntryVersion(net.crypto(), value); }
bool IsOps(const HttpRequest& request) { return request.method == "POST" && request.target == "/v2/ops"; }
Json RowOf(const std::string& value) { return *EntryRow(value); }
// A value whose row is `bytes` long: 24 are {"v":1,"value":{"a":""}}.
std::string ValueOf(size_t bytes) { return "{\"a\":\"" + std::string(bytes - 24, 'x') + "\"}"; }

// A whole command, as a core would make it.
Json Numbered(Json command, int64_t number) {
  char id[40];
  std::snprintf(id, sizeof(id), "00000000-0000-4000-8000-%012lld", static_cast<long long>(number));
  command.Set("v", 2);
  command.Set("id", id);
  command.Set("cause", id);
  command.Set("at", 1);
  return command;
}

// What is kept beside the state, by itself.
struct Bench {
  void Land(const std::string& device, int64_t base, const std::string& key, const Json& row) {
    const Json command = Numbered(CommandOf({Put(key, row)}), ++seq);
    ApplyContext context;
    context.seq = seq;
    context.device = device;
    context.base_seq = base;
    context.min_reader_version = 2;
    rows.Applying(crypto, state, command);
    ApplyCommand(&state, command, context);
    rows.Applied(crypto, state, context);
  }
  EntryRecord Tell(const std::string& key) const {
    EntryRecord record;
    rows.Tell(key, state.collections.at("settings").at(key), &record);
    return record;
  }
  std::optional<EntryRecord> Row(const std::string& key) const {
    const auto settings = state.collections.find("settings");
    return settings != state.collections.end() && settings->second.count(key) ? std::optional<EntryRecord>(Tell(key)) : std::nullopt;
  }
  std::string Kept() { return rows.ToSave(Replica("me")).value_or(""); }
  providers::OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  State state;
  EntryRows rows;
  int64_t seq = 0;
};

// Every test starts from the same vault, made once.
struct Scene {
  explicit Scene(const std::string& name) : net(Shared()) {
    g_section = name;
    static const std::vector<Json>* const disks = new std::vector<Json>(net.Disks());
    for (Net::Computer& computer : net.computers) {
      computer.tap = nullptr;
      computer.up = true;
      computer.other_store.reset();
    }
    net.Restore(*disks);
    Check(net.broken.empty(), "the vault is made: " + net.broken);
    net.broken.clear();
  }
  ~Scene() { Check(net.broken.empty(), net.broken); }
  Scene(const Scene&) = delete;
  Scene& operator=(const Scene&) = delete;
  static Net& Shared() {
    static Net* const shared = new Net(2);
    return *shared;
  }
  void SyncAll(const std::string& when) {
    for (int round = 0; round < 2; ++round) {  // what the first round sends, the second one brings to all
      const Json old = net.OldSync();
      Check(Ok(old) && old.Get("complete")->as_bool(), when + ": the older computer is level");
      for (size_t i = 0; i < net.computers.size(); ++i) Check(net.Sync(i), when + ": computer " + std::to_string(i) + " is level");
    }
  }
  // Every computer has the same state, to the byte; the older one too.
  void SameState(const std::string& when) {
    SyncAll(when);
    const std::string hash = net.HashOf(0);
    for (size_t i = 1; i < net.computers.size(); ++i) Check(!hash.empty() && net.HashOf(i) == hash, when + ": computer " + std::to_string(i) + " has the same state");
    Check(S(net.old_core->StateHash(false), "hash") == hash, when + ": the older computer has the same state");
  }
  EntryRecord Record(size_t i, const std::string& key = kKey) {
    const EntryVault vault = net.Vault(i);
    const auto found = vault.records.find(key);
    return found == vault.records.end() ? EntryRecord() : found->second;
  }
  void Sends(size_t i, const std::string& key, const std::string& value) {
    const EntryCommandResult sent = net.Send(i, key, value);
    Check(sent.made == true && sent.confirmed, "computer " + std::to_string(i) + " sends " + key + ": " + sent.error);
  }
  // Every computer reads the same row.
  void All(const std::string& when, const std::string& key, Kind kind, const std::string& version, int64_t seq, const std::optional<Versions>& unseen) {
    for (size_t i = 0; i < net.computers.size(); ++i) {
      const EntryRecord record = Record(i, key);
      Check(record.kind == kind && record.version == version && record.seq == seq && record.unseen == unseen && record.waiting == std::string(),
            when + ": computer " + std::to_string(i) + " reads " + net.Text(i, "entryRecords"));
    }
  }
  std::string RefusalOf(size_t i, const Json& args) {
    const int64_t head = net.Head();
    const Json answer = net.Call(i, "entryCommand", args);
    Check(!Ok(answer) && net.Head() == head, "refused, and nothing in the journal: " + CanonicalJson(answer));
    for (const auto& [key, record] : net.Vault(i).records) Check(record.waiting == std::string(), "nothing waits after a refusal");
    const EntryCommandResult read = ReadEntryCommandAnswer(CanonicalJson(answer));
    Check(read.made == false && !read.confirmed && read.error == S(answer, "error"), "and the caller learns that it was not made: " + CanonicalJson(answer));
    return S(answer, "error");
  }

  Net& net;
};

// A send, an edit on another computer, a delete, and the row written again: what every computer reads, and that the older one keeps it all.
void TestLife() {
  Scene scene("life");
  Net& net = scene.net;
  Check(CanonicalJson(*net.Call(1, "entryRecords").Get("rows")) == "{}", "no rows at first");
  scene.Sends(1, kKey, kA);
  scene.SyncAll("sent");
  scene.All("sent", kKey, Kind::kLive, Hash(net, kA), net.Head(), Versions{});
  const EntryRecord sent = scene.Record(2);
  Check(sent.value == kA && sent.bytes == EntryRowBytes(kKey, RowOf(kA)), "the value, and what it counts for");
  // The journal goes on, and the row keeps its number.
  const int64_t first = net.Head();
  scene.Sends(0, kOther, kC);
  scene.SyncAll("another row");
  scene.All("another row", kKey, Kind::kLive, Hash(net, kA), first, Versions{});
  scene.Sends(0, kKey, kB);
  scene.SyncAll("edited by the Hub's computer");
  scene.All("edited", kKey, Kind::kLive, Hash(net, kB), net.Head(), Versions{});
  scene.Sends(2, kKey, "");
  scene.SyncAll("deleted");
  scene.All("deleted", kKey, Kind::kDeleted, kEntryDeleted, net.Head(), Versions{});
  scene.Sends(1, kKey, kA);
  scene.SameState("written again");
  scene.All("written again", kKey, Kind::kLive, Hash(net, kA), net.Head(), Versions{});
  // The answer, member by member.
  const Json answer = net.Call(1, "entryRecords", Obj({{"vault", net.VaultId()}}));
  const Json* row = answer.Get("rows")->Get(kKey);
  Check(answer.members().size() == 8 && Ok(answer) && answer.Get("takenBack")->items().empty() && S(answer, "vault") == net.VaultId() && N(answer, "stateBudget") == kStateBudget && answer.Get("other")->items().empty(), "the answer: " + CanonicalJson(answer));
  Check(N(answer, "entryBytes") == EntryRowBytes(kKey, RowOf(kA)) + EntryRowBytes(kOther, RowOf(kC)) && N(answer, "stateBytes") == net.hub->core()->replica()->confirmed().bytes, "the sizes");
  Check(row && CanonicalJson(*row) == "{\"bytes\":" + std::to_string(EntryRowBytes(kKey, RowOf(kA))) + ",\"kind\":\"live\",\"seq\":" + std::to_string(net.Head()) + ",\"unseen\":[],\"value\":\"{\\\"a\\\":1}\",\"version\":\"" +
                                       Hash(net, kA) + "\",\"waiting\":\"\"}",
        "a row to the byte: " + (row ? CanonicalJson(*row) : std::string()));
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Check(S(net.Call(i, "entryRecords", Obj({{"vault", "another"}})), "error") == "WRONG_VAULT", "of another vault");
    Check(S(net.Call(i, "entryRecords", Obj({{"vault", 1}})), "error") == "BAD_ARGS", "no vault");
  }
}

// What a plan would do with `value` here and `base` as what the two had in common, over the rows of computer `i`.
EntryStep PlanOf(Net& net, size_t i, const std::string& value, const std::string& base, const std::optional<EntrySent>& sent = std::nullopt) {
  EntryPlanInput input;
  input.usable = true;
  input.here[kKey] = EntryHere{value, {}};
  input.notes[kKey].base = base;
  input.notes[kKey].sent = sent;
  const EntryVault vault = net.Vault(i, input.notes);
  input.records = vault.records;
  input.size = vault.size;
  const std::vector<EntryStep> steps = PlanEntries(net.provider.table(), input);
  const auto step = std::find_if(steps.begin(), steps.end(), [](const EntryStep& one) { return one.key == kKey; });
  Check(step != steps.end(), "there is a step");
  return step == steps.end() ? EntryStep() : *step;
}
bool HasPin(Net& net, const std::string& id) { return CanonicalJson(net.hub->Call("tree", Json())).find("\"" + id + "\"") != std::string::npos; }
// A command of computer 1 that is made and does not leave.
std::string MakesOne(Scene* scene, const std::string& key, const std::string& value) {
  Net& net = scene->net;
  net.computers[1].tap = [](const HttpRequest& request) { return IsOps(request) ? Fate::kLostBefore : Fate::kPass; };
  const std::string attempt = net.NewAttempt();
  const EntryCommandResult waits = ReadEntryCommandAnswer(net.Text(1, "entryCommand", net.Arguments(net.StepOver(net.Vault(1), key, value), attempt)));
  Check(waits.made == true && !waits.confirmed && scene->Record(1, key).waiting == attempt, "made, and it waits");
  net.computers[1].tap = nullptr;
  return attempt;
}

// Section 1.4, step 5: "remove on all computers" that was said of a row which was written again since, with the very same version.
void TestOldDeletion() {
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Scene scene("an old deletion, computer " + std::to_string(i));
    Net& net = scene.net;
    scene.Sends(2, kKey, kA);
    Check(net.Sync(i), "level");
    const EntryStep removal = net.StepOver(net.Vault(i), kKey, ""), edit = net.StepOver(net.Vault(i), kKey, kC);
    scene.Sends(2, kKey, kB);
    scene.Sends(2, kKey, kA);
    const int64_t head = net.Head();
    for (const EntryStep& step : {removal, edit}) {
      const EntryCommandResult result = ReadEntryCommandAnswer(net.Text(i, "entryCommand", net.Arguments(step, net.NewAttempt())));
      Check(result.made == false && result.error == "STALE_RECORD" && net.Head() == head, "the same version under another number is another row: " + result.error);
    }
    const EntryRecord now = scene.Record(i);
    Check(now.kind == Kind::kLive && now.version == Hash(net, kA) && now.seq == head && now.seq != removal.record_seq, "the row stays");
    scene.Sends(i, kKey, "");
    scene.SyncAll("deleted after a new look");
    scene.All("deleted after a new look", kKey, Kind::kDeleted, kEntryDeleted, net.Head(), Versions{});
    // And a deletion that was planned over a deleted row that is live again.
    scene.Sends(2, kKey, kA);
    EntryStep over_deleted = removal;
    over_deleted.record_seq = head + 1;
    Check(ReadEntryCommandAnswer(net.Text(i, "entryCommand", net.Arguments(over_deleted, net.NewAttempt()))).error == "STALE_RECORD", "the number of the deletion");
  }
}

void TestRefusals() {
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Scene scene("refusals, computer " + std::to_string(i));
    Net& net = scene.net;
    scene.Sends(2, kKey, kA);
    Check(net.Sync(i), "level");
    const EntryStep step = net.StepOver(net.Vault(i), kKey, kB), removal = net.StepOver(net.Vault(i), kKey, "");
    const Json good = ParseJson(net.Arguments(step, net.NewAttempt()));
    auto with = [&good](const std::string& name, Json value) {
      Json args = good;
      args.Set(name, std::move(value));
      return args;
    };
    auto without = [&good](const std::string& name) {
      Json args = Json::MakeObject();
      for (const auto& [key, value] : good.members()) {
        if (key != name) args.Set(key, value);
      }
      return args;
    };
    for (const auto& [name, value] : good.members()) {
      Check(scene.RefusalOf(i, without(name)) == "BAD_ARGS", "without " + name);
      Check(scene.RefusalOf(i, with(name, Json(true))) == (name == "command" ? "UNSAFE_OP" : "BAD_ARGS"), name + " of another type");
    }
    Check(scene.RefusalOf(i, with("more", 1)) == "BAD_ARGS", "a member more");
    Check(scene.RefusalOf(i, with("vault", "another")) == "WRONG_VAULT", "another vault");
    for (const char* attempt : {"", "x", "?", "0123456789abcdef0123456789abcdef", "0123456789abcdef0123456789abcdef.", "0123456789ABCDEF0123456789abcdef.1", "0123456789abcdef0123456789abcdef.1x", "0123456789abcdef0123456789abcdef.12345678901234567890"}) {
      Check(scene.RefusalOf(i, with("attempt", attempt)) == "BAD_ARGS", std::string("no attempt: ") + attempt);
    }
    // The guard's shapes: only the one command.
    const Json put = Put(kKey, RowOf(kB)), other = Put(kOther, RowOf(kB));
    const Json command = *good.Get("command");
    auto ops = [&command](std::vector<Json> list) {
      Json changed = command;
      changed.Set("ops", Arr(std::move(list)));
      return changed;
    };
    Json deletes = Obj({{"op", "collection.delete"}, {"collection", "settings"}, {"key", kKey}}), more = put, elsewhere = put;
    more.Set("extra", 1);
    elsewhere.Set("collection", "hosts");
    Json later = RowOf(kB), extra = RowOf(kB), both = RowOf(kB), null = RowOf(kB), bare = Json::MakeObject();
    later.Set("v", 2);
    extra.Set("x", 1);
    both.Set("deleted", true);
    null.Set("value", Json());
    bare.Set("v", 1);
    std::vector<std::pair<std::string, Json>> refused = {
        {"no op", ops({})}, {"two entries", ops({put, other})}, {"the same twice", ops({put, put})}, {"with a pin", ops({put, PinOp("p")})}, {"a pin before", ops({PinOp("p"), put})}, {"a pin", ops({PinOp("p")})},
        {"a collection.delete", ops({deletes})}, {"a member more", ops({more})}, {"another collection", ops({elsewhere})}, {"another scope", ops({Put(kKey, RowOf(kB), "phones")})}, {"no scope", ops({Put(kKey, RowOf(kB), "")})},
        {"an unknown kind", ops({Put("cfg.other.a", RowOf(kB))})}, {"a setting that does not sync", ops({Put("cfg.set.scripts.control", RowOf("true"))})}, {"a bad id", ops({Put("cfg.rule.A", RowOf(kB))})},
        {"no entry", ops({Put("dev.x", RowOf(kB))})}, {"a later version", ops({Put(kKey, later)})}, {"a field more", ops({Put(kKey, extra)})}, {"a value and a deletion", ops({Put(kKey, both)})},
        {"a null", ops({Put(kKey, null)})}, {"neither", ops({Put(kKey, bare)})}, {"a bare value", ops({Put(kKey, Json(1))})},
        {"a deletion of no version", ops({Put(kKey, ParseJson("{\"deleted\":true,\"hash\":\"x\",\"v\":1}"))})}, {"too large", ops({Put(kKey, RowOf(ValueOf(4097)))})}};
    Json actor = command, id = command, at = command, cause = command;
    actor.Set("actor", Obj({{"type", "user"}, {"name", "someone"}}));
    id.Set("id", "00000000-0000-4000-8000-000000000001");
    at.Set("at", 1);
    cause.Set("cause", Obj({{"type", "user"}}));
    refused.insert(refused.end(), {{"another actor", actor}, {"an id", id}, {"a time", at}, {"a cause", cause}, {"nothing", Json::MakeObject()}});
    for (const auto& [what, bad] : refused) Check(scene.RefusalOf(i, with("command", bad)) == "UNSAFE_OP", what);
    // What was planned over another row.
    Check(scene.RefusalOf(i, with("over", "")) == "STALE_RECORD" && scene.RefusalOf(i, with("over", Hash(net, kC))) == "STALE_RECORD" && scene.RefusalOf(i, with("over", kEntryDeleted)) == "STALE_RECORD", "another version");
    for (const int64_t seq : {int64_t{0}, step.record_seq - 1, step.record_seq + 1}) Check(scene.RefusalOf(i, with("overSeq", seq)) == "STALE_RECORD", "another number");
    Json absent = with("command", ops({other}));
    Check(scene.RefusalOf(i, absent) == "STALE_RECORD", "there is no such row");
    Json wrong = ParseJson(net.Arguments(removal, net.NewAttempt()));
    Json deletion = *wrong.Get("command");
    deletion.Set("ops", Arr({Put(kKey, *EntryDeletionRow(Hash(net, kC)))}));
    wrong.Set("command", deletion);
    Check(scene.RefusalOf(i, wrong) == "STALE_RECORD", "a deletion of another version than the row's");
    // The plain way does not take an entry row, whatever it is, and still takes the rest.
    for (const auto& list : {std::vector<Json>{put}, {put, PinOp("p")}, {deletes}, {Put("cfg.other.a", RowOf(kB))}}) {
      const int64_t head = net.Head();
      const Json answer = net.Call(i, "command", Obj({{"command", CommandOf(list)}}));
      Check(S(answer, "error") == "UNSAFE_OP" && net.Head() == head, "`command` refuses an entry row: " + CanonicalJson(answer));
    }
    Check(Ok(net.Call(i, "command", Obj({{"command", CommandOf({PinOp("p1")})}}))) && net.Sync(i), "`command` takes a pin as before");
    // After all of that the good one goes, and the largest too (the refused one was a byte longer).
    Check(ReadEntryCommandAnswer(net.Text(i, "entryCommand", CanonicalJson(good))).confirmed, "the good command");
    Check(CanonicalJson(RowOf(ValueOf(4096))).size() == 4096, "the largest");
    scene.Sends(i, kKey, ValueOf(4096));
    scene.SameState("after the refusals");
  }
}

void TestNotReady() {
  Scene scene("not ready");
  Net& net = scene.net;
  scene.Sends(2, kKey, kA);
  Check(net.Sync(1), "level");
  const Json args = ParseJson(net.Arguments(net.StepOver(net.Vault(1), kKey, kB), net.NewAttempt()));
  net.computers[1].up = false;
  Check(scene.RefusalOf(1, args) == "NOT_CONNECTED", "away: the row may have changed");
  net.computers[1].up = true;
  // Something else waits: the entry does not go behind it.
  Check(Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("waits")})}}))), "a pin is queued");
  Check(scene.RefusalOf(1, args) == "QUEUE_BUSY", "a queue that is not empty");
  Check(net.Sync(1), "it goes");
  Check(Ok(net.Call(0, "command", Obj({{"command", CommandOf({PinOp("another")})}}))) && net.Sync(0), "the Hub's computer has a pin");
  Check(Ok(net.Call(1, "unlinkProfile", Obj({{"local", "Default"}}))) || Ok(net.computers[1].replica->UnlinkProfile("Default")), "unlinked");
  Check(scene.RefusalOf(1, args) == "NOT_LINKED", "no link: the queue would hold it for ever");
  DesktopReplica::Config config;
  config.crypto = net.provider.table();
  MemoryStore empty;
  config.store = empty.table();
  config.now = [] { return int64_t{1}; };
  config.transport = [](const DesktopHubRoute&, const HttpRequest&) { return HttpResponse(); };
  DesktopReplica nobody(std::move(config));
  nobody.Open();
  for (const char* action : {"entryRecords", "entryCommand"}) Check(S(ParseJson(nobody.CallText(action, CanonicalJson(args))), "error") == "NOT_READY", std::string("no vault: ") + action);
}

// A command that did not leave, and a row that another computer wrote before this one came back: the command has no effect any more, and what waits behind it goes.
void TestTakenBack() {
  struct Case {
    std::string what, mine;
    std::vector<std::string> theirs;
  };
  for (const Case& one : {Case{"another version", kB, {kC}}, Case{"the same version once more", kB, {kC, kA}}, Case{"a deletion of an entry that was edited", "", {kC}},
                          Case{"an edit of an entry that was deleted", kB, {""}}}) {
    Scene scene("taken back: " + one.what);
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    const EntryRecord before = scene.Record(1);
    const std::string attempt = MakesOne(&scene, kKey, one.mine);
    Check(net.Open(1) && scene.Record(1).waiting == attempt, "also after a restart");
    Check(ReadEntryCommandAnswer(net.Text(1, "entryCommand", net.Arguments(net.StepOver(net.Vault(1), kKey, kB), net.NewAttempt()))).error == "QUEUE_BUSY" && scene.Record(1).waiting == attempt, "a second one is not made");
    Check(Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("pin1")})}}))) && Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("pin2")})}}))), "two pins behind it");
    for (const std::string& value : one.theirs) scene.Sends(2, kKey, value);
    const int64_t theirs = net.Head();
    const std::string now = one.theirs.back().empty() ? std::string(kEntryDeleted) : Hash(net, one.theirs.back());
    Check(net.Pull(1) && scene.Record(1).waiting == attempt && scene.Record(1).seq == theirs, "a pull alone sends nothing and takes nothing back");
    Check(net.Sync(1), "the next sync goes through");
    Check(net.Head() == theirs + 3 && HasPin(net, "pin1") && HasPin(net, "pin2"), "its number is used, and the pins arrived: " + std::to_string(net.Head() - theirs));
    scene.SyncAll("after");
    scene.All("after", kKey, one.theirs.back().empty() ? Kind::kDeleted : Kind::kLive, now, theirs, Versions{});
    Check(net.Vault(1).records.at(kKey).taken_back && !net.Vault(2).records.at(kKey).taken_back, "this computer knows that its command was taken back");
    const State& state = net.hub->core()->replica()->confirmed();
    Check(state.conflicts.empty() && state.collections.at("settings").size() == 1, "it left nothing in the state, and no note of a conflict");
    // What the person had is still here, and they are asked.
    if (!one.mine.empty()) {
      const EntryStep step = PlanOf(net, 1, one.mine, before.version, EntrySent{attempt, Hash(net, one.mine), before.version, before.seq, 0, true});
      Check(step.question == EntryStep::Question::kDiffers && step.action == EntryStep::Action::kNone, "the person is asked");
    }
    Check(net.Open(1) && net.Vault(1).records.at(kKey).taken_back, "over a restart");
    scene.Sends(1, kKey, "{\"a\":9}");
    Check(!net.Vault(1).records.at(kKey).taken_back, "until the next command");
    scene.SameState("the end");
  }
  // The row was deleted outright, which no Crescent does. There is nothing to write over, but it is not the row the command was made over either.
  {
    Scene scene("taken back: a row that vanished");
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    MakesOne(&scene, kKey, kB);
    Check(net.OldWrites({Obj({{"op", "collection.delete"}, {"collection", "settings"}, {"key", kKey}})}), "deleted outright");
    scene.SyncAll("after");
    Check(!net.Vault(0).records.count(kKey), "it does not come back by itself");
    scene.SameState("the end");
  }
  // Nothing was written, or only something else: it goes as it was made.
  Scene scene("not taken back");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  scene.SyncAll("sent");
  MakesOne(&scene, kKey, kB);
  scene.Sends(2, kOther, kC);
  scene.SyncAll("it goes");
  scene.All("it goes", kKey, Kind::kLive, Hash(net, kB), net.Head(), Versions{});
  Check(!net.Vault(1).records.at(kKey).taken_back, "it was not taken back");
}

// The other reasons: no room any more, and a row in a format this build does not know. And a new entry whose command was taken back is sent again: the row that is not there does not say
// that a full vault dropped it.
void TestTakenBackFor() {
  Scene scene("taken back for the size");
  Net& net = scene.net;
  int64_t entries = 0;
  std::vector<Json> ops;
  for (int i = 0; entries + 2 * EntryRowBytes("cfg.panel.m000", RowOf(ValueOf(4096))) < kMaxEntryVaultBytes; ++i) {
    const std::string key = "cfg.panel.m" + std::to_string(100 + i);
    ops.push_back(Put(key, RowOf(ValueOf(4096))));
    entries += EntryRowBytes(key, RowOf(ValueOf(4096)));
    if (ops.size() == 25) Check(net.OldWrites(std::exchange(ops, {})), "filled");
  }
  Check(net.OldWrites(ops), "filled");
  scene.SyncAll("nearly full");
  const std::string large = ValueOf(4000);
  const std::string attempt = MakesOne(&scene, kOther, large);
  scene.Sends(2, "cfg.panel.last", ValueOf(4096));
  const int64_t head = net.Head();
  Check(net.Sync(1) && net.Head() == head + 1 && !net.Vault(1).records.count(kOther), "it has no room any more, and is taken back");
  scene.SameState("no room");

  Scene later("taken back for the format");
  Json row = RowOf(kA);
  row.Set("v", 2);
  MakesOne(&later, kKey, kB);
  Check(net.OldWrites({Put(kKey, row)}), "a later format");
  later.SyncAll("a later format");
  Check(later.Record(0).kind == Kind::kUnsupported && later.Record(1).kind == Kind::kUnsupported, "it is not written over");

  // Its name was lost with what is kept beside the state.
  Scene lost("taken back without a name");
  const std::string first = MakesOne(&lost, kKey, kB);
  Json disk = net.computers[1].store->Dump(), state = *disk.Get("core.state");
  state.Set(Hex(ToBytes("rows")), Json("x"));
  disk.Set("core.state", state);
  net.computers[1].store->Load(disk);
  Check(net.Open(1) && lost.Record(1).waiting == std::string("?"), "it waits without its name");
  const int64_t at = net.Head();
  Check(net.Sync(1) && net.Head() == at + 1, "it does not go");
  const EntrySent sent{first, Hash(net, kB), "", 0, 0, true};
  Check(!net.Vault(1).records.count(kKey) && PlanOf(net, 1, kB, "", sent).action == EntryStep::Action::kSend, "there is no row, and the plan sends it again");
  MakesOne(&lost, kKey, kB);
  Check(!net.Vault(1).records.at(kKey).taken_back, "that is over with the next command");
  Check(net.Sync(1), "it goes");
  lost.SameState("the end");

  // The row became one this build cannot read without being written: another build made the command. (Its state is changed on the disk here.)
  Scene other("taken back for a format of another build");
  other.Sends(1, kKey, kA);
  MakesOne(&other, kKey, kB);
  net.computers[1].replica.reset();
  {
    Store store(net.computers[1].store->table());
    Json confirmed = *store.GetJson("core.state", "confirmed"), collections = *confirmed.Get("collections"), settings = *collections.Get("settings"), stored = *settings.Get(kKey);
    stored.Set("value", row);
    settings.Set(kKey, stored);
    collections.Set("settings", settings);
    confirmed.Set("collections", collections);
    store.Begin();
    store.PutJson("core.state", "confirmed", confirmed);
    store.Commit();
  }
  Check(net.Open(1) && other.Record(1).kind == Kind::kUnsupported && net.Sync(1) && net.Sync(0) && other.Record(0).version == Hash(net, kA), "it is not written over what cannot be read");
}

// The command left, and is still under way when this computer has pulled and taken it back. The Hub takes one of the two, whichever comes first, and the queue goes on.
void TestLateArrival() {
  for (const bool old_first : {true, false}) {
    Scene scene(old_first ? "late arrival: the old command first" : "late arrival: the old command last");
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    std::optional<HttpRequest> under_way;
    net.computers[1].tap = [&](const HttpRequest& request) {
      if (!IsOps(request)) return Fate::kPass;
      if (!under_way) under_way = request;
      return Fate::kLostBefore;
    };
    Check(net.Send(1, kKey, kB).made == true && under_way, "it is under way");
    scene.Sends(2, kKey, kC);
    const int64_t head = net.Head();
    Check(Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("pin1")})}}))), "a pin behind it");
    auto arrives = [&] { return net.hub->hub()->Call("append", Arr({ParseJson(under_way->body)}), ++net.now); };
    bool arrived = false;
    net.computers[1].tap = [&](const HttpRequest& request) {
      if (old_first && !arrived && IsOps(request)) {
        arrived = true;
        Check(Ok(arrives()), "the Hub takes the old one");
      }
      return Fate::kPass;
    };
    const bool level = net.Sync(1);
    Check(level != old_first, "the one that took its place is refused when it comes second");
    net.computers[1].tap = nullptr;
    if (!old_first) Check(S(arrives(), "error") == "COMMAND_REUSED", "the old one is refused then");
    Check(net.Sync(1) && net.Head() == head + 2 && HasPin(net, "pin1"), "each number is used once, and the pin arrived");
    scene.SameState("the end");
    Check(scene.Record(0).version == Hash(net, old_first ? kB : kC), "the row");
  }
}

// Every request of the sync that takes a command back lost, every write of it failed, and a stop at each: the row stays the other computer's, and the queue goes on.
void TestTakenBackFaults() {
  for (int way = 0; way < 4; ++way) {
    for (int at = 0; at < 60; ++at) {
      Scene scene("taken back, fault " + std::to_string(way) + " at " + std::to_string(at));
      Net& net = scene.net;
      scene.Sends(1, kKey, kA);
      scene.SyncAll("sent");
      MakesOne(&scene, kKey, kB);
      Check(Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("pin1")})}}))), "a pin behind it");
      scene.Sends(2, kKey, kC);
      const int64_t head = net.Head();
      int request = 0;
      if (way < 2) {
        net.computers[1].tap = [&](const HttpRequest&) { return request++ == at ? (way ? Fate::kLostAfter : Fate::kLostBefore) : Fate::kPass; };
      } else {
        net.computers[1].store->FailAfter(at);
      }
      const bool level = net.Sync(1);
      net.computers[1].tap = nullptr;
      net.computers[1].store->FailAfter(-1);
      const std::string told = net.Text(1, "entryRecords");
      if (way % 2) Check(net.Open(1) && net.Text(1, "entryRecords") == told, "it starts again, and knew what was on the disk");
      Check(net.Sync(1) && net.Head() == head + 2 && HasPin(net, "pin1"), "each number is used once");
      Check(scene.Record(1).version == Hash(net, kC) && scene.Record(1).seq == head && scene.Record(1).waiting == std::string() && scene.Record(1).taken_back, "the row is the other's");
      Check(net.HashOf(1) == net.HashOf(0), "the same state");
      if (level && (way >= 2 || request <= at)) break;
      Check(at < 59, "it never ends");
    }
  }
}

// B read X and wrote Y. C's command was made before X was there, and writes Z over Y. Its writer had not seen X, whoever had seen it before: a computer that holds X is asked. Both for a
// computer that read every write, and for one that took the row from a state.
void TestBrokenChain() {
  for (const bool whole : {true, false}) {
    Scene scene(whole ? "a broken chain, read whole" : "a broken chain, from a state");
    Net& net = scene.net;
    const std::string x = "{\"x\":1}", y = "{\"y\":1}", z = "{\"z\":1}";
    net.computers[2].tap = [&](const HttpRequest& request) {
      if (!IsOps(request) || !net.Vault(1).records.empty()) return Fate::kPass;
      // C's command is past its last pull.
      scene.Sends(1, kKey, x);
      if (!whole) {
        Json disk = net.computers[1].store->Dump(), state = *disk.Get("core.state");
        state.Set(Hex(ToBytes("rows")), Json("x"));
        disk.Set("core.state", state);
        net.computers[1].store->Load(disk);
        Check(net.Open(1), "it knows the state alone");
      }
      Check(net.Sync(0), "B reads it");
      scene.Sends(0, kKey, y);
      Check(net.Pull(1), "A reads that");
      Check(PlanOf(net, 1, x, Hash(net, x)).action == EntryStep::Action::kTake, "B's is taken: it was written over what is here");
      return Fate::kPass;
    };
    Check(net.Send(2, kKey, z).confirmed && net.Sync(1), "C's lands");
    const EntryRecord row = scene.Record(1);
    Check(row.version == Hash(net, z) && !row.unseen && row.seen.empty(), "nothing before it is known to have been seen: " + net.Text(1, "entryRecords"));
    const EntryStep step = PlanOf(net, 1, x, Hash(net, x));
    Check(step.action == EntryStep::Action::kNone && step.question == EntryStep::Question::kDiffers, "A is asked: C never saw what is here");
    Check(PlanOf(net, 1, y, Hash(net, y)).question == EntryStep::Question::kDiffers, "so is one that holds B's");
    // From there on the chain holds again.
    Check(net.Sync(0), "B is level");
    scene.Sends(0, kKey, kA);
    Check(net.Sync(1), "A is level");
    Check(PlanOf(net, 1, z, Hash(net, z)).action == EntryStep::Action::kTake, "what was seen since is taken");
    Check(PlanOf(net, 1, x, Hash(net, x)).question == EntryStep::Question::kDiffers, "and what was before is asked still");
    scene.SameState("the end");
  }
  // Also over a row nobody could read, of which there is no version.
  Bench bench;
  bench.Land("a", 0, kKey, RowOf(kA));
  Json later = RowOf(kB);
  later.Set("v", 2);
  bench.Land("b", bench.seq, kKey, later);
  Check(bench.Tell(kKey).unseen == Versions{}, "it had seen the first");
  bench.Land("c", 0, kKey, RowOf(kC));
  Check(!bench.Tell(kKey).unseen && bench.Tell(kKey).seen.empty(), "the third had seen neither");
}

// While a Hub is moving, nothing but its own computer's commands is taken, and a joined computer cannot see that before it sends (SPEC 8.9). What it queued waits with everything else, and
// is looked at again when the Hub takes commands once more.
void TestMoving() {
  for (const bool written : {false, true}) {
    Scene scene(written ? "a moving Hub, and a row written after it" : "a moving Hub");
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    Check(Ok(net.hub->hub()->SetMove(Obj({{"state", "frozen"}, {"moveId", "00000000-0000-4000-8000-000000000001"}, {"from", net.hub->core()->device_id()}, {"to", net.DeviceOf(2)}}))), "frozen");
    const int64_t head = net.Head();
    const Json refused = net.Call(0, "entryCommand", ParseJson(net.Arguments(net.StepOver(net.Vault(0), kKey, kC), net.NewAttempt())));
    Check(S(refused, "error") == "MOVING", "the Hub's own computer sees it before: " + CanonicalJson(refused));
    const EntryCommandResult made = net.Send(1, kKey, kB);
    Check(made.made == true && !made.confirmed && net.Head() == head && net.Vault(1).records.at(kKey).version == Hash(net, kA), "it is made and waits, and the rows are still read");
    Check(Ok(net.Call(1, "command", Obj({{"command", CommandOf({PinOp("pin1")})}}))) && !net.Sync(1) && net.Head() == head, "a pin waits too, and would without it");
    Check(Ok(net.hub->hub()->ClearMove()), "the move is given up");
    if (written) scene.Sends(2, kKey, kC);
    const int64_t now = net.Head();
    Check(net.Sync(1) && net.Head() == now + 2 && HasPin(net, "pin1"), "both numbers are used, and the pin arrived");
    Check(net.Sync(0) && scene.Record(0).version == Hash(net, written ? kC : kB), "the row");
    scene.SameState("the end");
  }
}

// The Hub's own computer with something in its queue: it is told so, and nothing is sent for it.
void TestHubsQueue() {
  Scene scene("the Hub's own queue");
  Net& net = scene.net;
  const Json args = ParseJson(net.Arguments(net.StepOver(net.Vault(0), kKey, kA), net.NewAttempt()));
  Check(Ok(const_cast<DeviceCore*>(net.hub->core())->Command(CommandOf({PinOp("pin1")}))), "a pin waits");
  Check(scene.RefusalOf(0, args) == "QUEUE_BUSY", "the queue is not empty");
  scene.Sends(1, kOther, kA);  // and what the others wrote is read, whatever waits
  Check(net.Sync(0) && ReadEntryCommandAnswer(net.Text(0, "entryCommand", CanonicalJson(args))).confirmed, "then it goes");
  net.Sync(1);

  // An entry of its own that the Hub's store did not take. It is looked at once more as well, on what the Hub has by then, also when that is an entry nobody here can read.
  for (const bool readable : {true, false}) {
    Scene again(readable ? "an entry in the Hub's own queue" : "an entry in the queue of a Hub's computer that is behind");
    again.Sends(1, kKey, kA);
    again.SyncAll("sent");
    int at = 0;
    for (; at < 40 && again.Record(0).waiting == std::string(); ++at) {
      net.hub_store().FailAfter(at);
      const EntryCommandResult made = net.Send(0, kKey, kB);
      net.hub_store().FailAfter(-1);
      Check(made.made != true || !made.confirmed, "the store failed");
    }
    Check(again.Record(0).waiting != std::string(), "one waits");
    Check(Ok(const_cast<DeviceCore*>(net.hub->core())->Command(CommandOf({PinOp("pin2")}))), "and a pin behind it");
    const int64_t head = net.Head();
    if (readable) {
      again.Sends(1, kKey, kC);  // (the Hub's computer syncs with it)
      Check(net.Sync(0) && net.Head() == head + 3 && HasPin(net, "pin2"), "it was taken back, and the pin went: " + std::to_string(net.Head() - head));
      Check(again.Record(0).version == Hash(net, kC) && again.Record(0).taken_back, "the row is the other's");
      again.SameState("the end");
    } else {
      Check(net.OldSeals(Numbered(CommandOf({Put(kKey, RowOf(kC))}), 2), kReaderVersion + 1), "written by a newer Crescent");
      Check(!net.Sync(0) && !net.Sync(0) && net.Head() == head + 1, "nothing is sent over a row that may have changed");
    }
  }
}

// What an entry row waits in is a command of an earlier build's single binding, which has no floor. Accepting the same pair again sets one, and what was queued before keeps the older guard.
void TestOldBinding() {
  enum { kNothing, kPin, kEntry };
  for (const int queued : {kNothing, kPin, kEntry}) {
    Scene scene("an old binding with a queue: " + std::to_string(queued));
    Net& net = scene.net;
    scene.Sends(2, kKey, kA);
    net.computers[1].replica.reset();
    {
      Store store(net.computers[1].store->table());
      const Json linked = *store.GetJson("desktop.client", "relationship");
      Json old = Json::MakeObject();
      for (const auto& [name, value] : linked.members()) {
        if (name != "links" && name != "guardFloor") old.Set(name, value);
      }
      old.Set("version", 1);
      store.Begin();
      store.PutJson("desktop.client", "relationship", old);
      store.Commit();
    }
    if (queued) {
      std::unique_ptr<DeviceCore> core;
      std::unique_ptr<HubClient> client;
      net.OpenBare(net.computers[1].store.get(), &core, &client);
      Json pin = CommandOf({PinOp("early")});
      if (queued == kEntry) pin.Set("id", "early");
      if (queued == kEntry) Check(Ok(core->Command(CommandOf({Put(kKey, RowOf(kB))}))), "something queued an entry");
      Check(Ok(core->Command(pin)), "an earlier build queued a pin; by its rule the command has the pin's id, or it does not go");
    }
    Check(net.Open(1) && Ok(net.computers[1].replica->BindProfile("Default", "pa")) && net.Pull(1), "bound as an earlier build did it");
    if (queued == kEntry) {
      Check(net.Sync(1) && HasPin(net, "early") && scene.Record(1).version == Hash(net, kA), "by the older rule too an entry nobody made here is taken back, and what is behind it goes");
      continue;
    }
    const Json args = ParseJson(net.Arguments(net.StepOver(net.Vault(1), kKey, kB), net.NewAttempt()));
    if (!queued) Check(scene.RefusalOf(1, args) == "NOT_LINKED", "no floor yet");
    Check(S(net.computers[1].replica->LinkProfile("Default", "pb"), "error") == "ALREADY_LINKED", "another pair is refused as before");
    Check(Ok(net.computers[1].replica->LinkProfile("Default", "pa")), "the same pair again");
    if (queued) {
      const int64_t head = net.Head();
      Check(S(net.Call(1, "sync"), "error") == "UNSAFE_QUEUED_CAPTURE" && net.Head() == head, "what was queued before is held to the older rule");
      continue;
    }
    Check(ReadEntryCommandAnswer(net.Text(1, "entryCommand", CanonicalJson(args))).confirmed, "an entry goes");
    Check(net.Open(1) && Ok(net.computers[1].replica->LinkProfile("Default", "pa")), "after a restart, and again");
    scene.Sends(1, kKey, kC);
    scene.SameState("the end");
  }
}

// What is kept beside the state cannot be read, and all the rest can: its story is unknown, and everything else goes on, on both kinds of computer.
bool g_sealed = false;
void TestUnreadable() {
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Scene scene("unreadable beside the state, computer " + std::to_string(i));
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    static int (*get)(void*, const char*, const uint8_t*, size_t, crescent_buffer*) = nullptr;
    net.computers[i].other_store = *net.computers[i].store->table();
    get = net.computers[i].other_store->get;
    net.computers[i].other_store->get = [](void* user, const char* space, const uint8_t* key, size_t size, crescent_buffer* out) {
      if (g_sealed && std::string(space) == "core.state" && std::string(reinterpret_cast<const char*>(key), size) == "rows") return 1;
      return get(user, space, key, size, out);
    };
    Check(net.Open(i) && scene.Record(i).unseen == Versions{}, "it can be read");
    g_sealed = true;
    Check(net.Open(i), "it opens all the same");
    const EntryRecord row = scene.Record(i);
    Check(row.version == Hash(net, kA) && row.seq == net.Head() && !row.unseen && row.seen.empty(), "the row is told, and nothing of its story");
    Check(Ok(net.Call(i, "command", Obj({{"command", CommandOf({PinOp("pin1")})}}))) && net.Sync(i) && HasPin(net, "pin1"), "a pin goes");
    scene.Sends(i, kKey, kB);
    scene.SameState("it goes on");
    g_sealed = false;
    Check(net.Open(i) && scene.Record(i).seen == Versions{Hash(net, kA)}, "it was written anew, and is read again");
    net.computers[i].other_store.reset();
    Check(net.Open(i), "back to its own store");
  }
}

// Two commands that cross at the Hub: one is under way when the other arrives. What is known of the versions before, on every computer, over restarts.
void TestCrossing() {
  Scene scene("crossing");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  scene.SyncAll("sent");
  bool crossed_once = false;
  net.computers[1].tap = [&](const HttpRequest& request) {
    if (!IsOps(request) || std::exchange(crossed_once, true)) return Fate::kPass;
    scene.Sends(0, kKey, kC);
    return Fate::kPass;
  };
  Check(net.Send(1, kKey, kB).confirmed && crossed_once, "it left before it could know");
  net.computers[1].tap = nullptr;
  const int64_t mine = net.Head();
  scene.SyncAll("both landed");
  const auto crossed = [&](const std::string& when) { scene.All(when, kKey, Kind::kLive, Hash(net, kB), mine, std::nullopt); };
  crossed("both landed");
  for (size_t i = 0; i < net.computers.size(); ++i) Check(scene.Record(i).seen.empty() && net.Open(i), "nothing before is known to have been seen");
  crossed("after a restart");
  Check(PlanOf(net, 0, kC, Hash(net, kC)).question == EntryStep::Question::kDiffers, "the one that was written over is asked");
  // Something else changes, and the row's story stays.
  scene.Sends(2, kOther, kA);
  scene.SyncAll("another row");
  crossed("another row");
  // The version that was lost is written again, by one who had seen the other.
  scene.Sends(2, kKey, kC);
  scene.SyncAll("written again");
  scene.All("written again", kKey, Kind::kLive, Hash(net, kC), net.Head(), std::nullopt);
  for (size_t i = 0; i < net.computers.size(); ++i) Check(scene.Record(i).seen == Versions{Hash(net, kB)}, "and what was seen since is known");
  scene.SameState("the end");
}

// A key with no row of which a command waits, and the caller's own notes of keys the vault has nothing of.
void TestNoRow() {
  Scene scene("no row");
  Net& net = scene.net;
  net.computers[1].tap = [](const HttpRequest& request) { return IsOps(request) ? Fate::kLostBefore : Fate::kPass; };
  const std::string attempt = net.NewAttempt();
  Check(ReadEntryCommandAnswer(net.Text(1, "entryCommand", net.Arguments(net.StepOver(net.Vault(1), kKey, kA), attempt))).made == true, "made");
  EntryNoteMap notes;
  notes[kOther] = EntryNote();
  const EntryVault vault = net.Vault(1, notes);
  Check(vault.records.size() == 2 && vault.records.at(kKey).kind == Kind::kNone && vault.records.at(kKey).waiting == attempt && vault.records.at(kKey).unseen == Versions{} && vault.records.at(kKey).seq == 0, "what waits has a record");
  Check(vault.records.at(kOther).kind == Kind::kNone && vault.records.at(kOther).waiting == std::string() && vault.records.at(kOther).unseen == Versions{}, "a noted key has one that says that nothing waits");
  Check(vault.row_keys == std::vector<std::string>{kKey}, "a noted key is not a row");
  Check(vault.size.entry_bytes == 0, "nothing counts yet");
}

// Every request of `entryCommand` and of the next sync lost before or after the Hub saw it, or the last thing before a crash.
void TestFaults() {
  int landed = 0, waited = 0, refused = 0, unknown = 0;
  for (int crash = 0; crash < 2; ++crash) {
    for (const Fate fate : {Fate::kLostBefore, Fate::kLostAfter}) {
      for (int at = 0;; ++at) {
        Scene scene("faults " + std::to_string(crash) + (fate == Fate::kLostBefore ? " before " : " after ") + std::to_string(at));
        Net& net = scene.net;
        scene.Sends(2, kKey, kA);
        Check(net.Sync(1), "level");
        const int64_t head = net.Head();
        const EntryStep step = net.StepOver(net.Vault(1), kKey, kB);
        const std::string attempt = net.NewAttempt(), args = net.Arguments(step, attempt);
        int request = 0;
        std::optional<Json> disk;
        net.computers[1].tap = [&](const HttpRequest&) {
          if (disk) return Fate::kLostBefore;  // nothing leaves a computer that has stopped
          if (request++ != at) return Fate::kPass;
          if (crash) disk = net.computers[1].store->Dump();
          return fate;
        };
        const EntryCommandResult result = ReadEntryCommandAnswer(net.Text(1, "entryCommand", args));
        net.computers[1].tap = nullptr;
        const bool done = request <= at;
        if (disk) {
          net.computers[1].store->Load(*disk);
          Check(net.Open(1), "it starts again");
        }
        const std::string waiting = scene.Record(1).waiting.value_or("none");
        Check(waiting.empty() || waiting == attempt, "what waits is known by its name: " + waiting);
        if (!disk) {
          Check(result.made.has_value(), "every answer here says whether it was made");
          Check(result.made == true || (waiting.empty() && net.Head() == head), "it was not made: nothing waits, nothing landed");
          Check(!result.confirmed || (waiting.empty() && net.Head() == head + 1), "confirmed: it is back");
          refused += result.made == false;
          waited += result.made == true && !result.confirmed;
        } else {
          ++unknown;
        }
        const bool made = result.made == true && !disk;
        const bool will_land = made || !waiting.empty() || net.Head() == head + 1;
        for (int again = 0; again < 2; ++again) {
          Check(net.Sync(1), "the next sync");
          Check(net.Head() == head + (will_land ? 1 : 0), "it is in the journal once, or never");
        }
        landed += will_land;
        scene.SyncAll("after");
        scene.All("after", kKey, Kind::kLive, Hash(net, will_land ? kB : kA), net.Head(), Versions{});
        if (!will_land) scene.Sends(1, kKey, kB);  // and the computer goes on
        scene.SameState("the end");
        if (done) break;
        if (at > 40) {
          Check(false, "it never ends");
          break;
        }
      }
    }
  }
  Check(landed > 8 && waited > 2 && refused > 1 && unknown > 8, "every way was taken: " + std::to_string(landed) + " " + std::to_string(waited) + " " + std::to_string(refused) + " " + std::to_string(unknown));
}

// Every write to the store failed, with the computer running on, and with it started again.
void TestStorage() {
  for (const size_t i : {size_t{0}, size_t{1}}) {
    int unsure = 0;
    for (int restart = 0; restart < 2; ++restart) {
      for (int at = 0;; ++at) {
        Scene scene("storage, computer " + std::to_string(i) + (restart ? ", restarted, " : ", ") + std::to_string(at));
        Net& net = scene.net;
        scene.Sends(2, kKey, kA);
        Check(net.Sync(i), "level");
        const int64_t head = net.Head();
        const std::string attempt = net.NewAttempt(), args = net.Arguments(net.StepOver(net.Vault(i), kKey, kB), attempt);
        MemoryStore& store = *net.computers[i].store;
        store.FailAfter(at);
        const EntryCommandResult result = ReadEntryCommandAnswer(net.Text(i, "entryCommand", args));
        store.FailAfter(-1);
        if (restart) Check(net.Open(i), "it starts again");
        const std::string waiting = scene.Record(i).waiting.value_or("none");
        const bool there = !waiting.empty() || net.Head() == head + 1;
        Check(waiting.empty() || waiting == attempt, "what waits is known by its name: " + waiting);
        if (result.made) Check(*result.made == there, "the answer says whether it was made: " + result.error);
        unsure += !result.made;
        Check(!result.confirmed || waiting.empty(), "confirmed: it is back");
        Check(net.Sync(i) && net.Head() == head + (there ? 1 : 0), "it is in the journal once, or never");
        scene.SyncAll("after");
        scene.All("after", kKey, Kind::kLive, Hash(net, there ? kB : kA), net.Head(), Versions{});
        scene.SameState("the end");
        if (result.confirmed) break;
        if (at > 400) {
          Check(false, "it never ends");
          break;
        }
      }
    }
    Check(unsure > 0, "a store that fails leaves it open");
  }
}

// A disk that says that a write failed, although it was made: the command is in the queue all the same, and that is what is answered.
int g_lies = 0;  // this many commits from now one lies; 0: none
void TestLyingStore() {
  for (const size_t i : {size_t{0}, size_t{1}}) {
    int found = 0;
    for (int at = 1; at < 12; ++at) {
      Scene scene("a store that lies, computer " + std::to_string(i) + ", " + std::to_string(at));
      Net& net = scene.net;
      static int (*commit)(void*) = nullptr;
      net.computers[i].other_store = *net.computers[i].store->table();
      commit = net.computers[i].other_store->commit;
      net.computers[i].other_store->commit = [](void* user) {
        const int result = commit(user);
        return g_lies > 0 && --g_lies == 0 ? 1 : result;
      };
      scene.Sends(2, kKey, kA);
      Check(net.Open(i) && net.Sync(i), "open");
      const int64_t head = net.Head();
      const std::string attempt = net.NewAttempt(), args = net.Arguments(net.StepOver(net.Vault(i), kKey, kB), attempt);
      g_lies = at;
      const EntryCommandResult result = ReadEntryCommandAnswer(net.Text(i, "entryCommand", args));
      g_lies = 0;
      const std::string waiting = scene.Record(i).waiting.value_or("none");
      Check(waiting.empty() || waiting == attempt, "what waits is known by its name: " + waiting);
      const bool there = !waiting.empty() || net.Head() == head + 1;
      if (result.made) Check(*result.made == there, "the answer says whether it was made: " + result.error);
      found += result.made == true && !result.confirmed && !waiting.empty();
      Check(net.Sync(i) && net.Sync(i) && net.Head() == head + (there ? 1 : 0), "it is in the journal once, or never");
      scene.SameState("the end");
    }
    Check(found > 0, "one was made and waits");
    Scene::Shared().computers[i].other_store.reset();
  }
}

// Restarts between any two steps change nothing of what is known.
void TestRestarts() {
  Scene scene("restarts");
  Net& net = scene.net;
  auto same = [&](const std::string& when) {
    for (size_t i = 0; i < net.computers.size(); ++i) {
      const std::string before = net.Text(i, "entryRecords");
      Check(net.Open(i) && net.Text(i, "entryRecords") == before, when + ": computer " + std::to_string(i) + " knows the same after a restart: " + before + " and " + net.Text(i, "entryRecords"));
    }
  };
  same("nothing");
  scene.Sends(1, kKey, kA);
  same("sent");
  scene.SyncAll("sent");
  same("everywhere");
  net.computers[2].tap = [](const HttpRequest& request) { return IsOps(request) ? Fate::kLostAfter : Fate::kPass; };
  const EntryCommandResult late = net.Send(2, kKey, kB);
  Check(late.made == true && !late.confirmed, "its answer is lost");
  same("an answer that never came");
  net.computers[2].tap = nullptr;
  scene.Sends(0, kOther, kA);
  same("another row");
  scene.SyncAll("deleted");
  scene.Sends(0, kKey, "");
  same("deleted");
  scene.SyncAll("the end");
  same("the end");
  scene.All("the end", kKey, Kind::kDeleted, kEntryDeleted, net.Head(), Versions{});
}

// An older build ran on this computer in between: what was kept beside the state is of another state, and is not believed.
void TestOlderBuildBetween() {
  Scene scene("an older build in between");
  Net& net = scene.net;
  scene.Sends(2, kKey, kA);
  Check(net.Sync(1), "level");
  net.computers[1].tap = [](const HttpRequest& request) { return IsOps(request) ? Fate::kLostBefore : Fate::kPass; };
  Check(net.Send(1, kOther, kA).made == true, "one waits");
  {
    // It only looks: nothing was written, so everything is still true.
    std::unique_ptr<DeviceCore> core;
    std::unique_ptr<HubClient> client;
    net.computers[1].replica.reset();
    net.OpenBare(net.computers[1].store.get(), &core, &client);
  }
  Check(net.Open(1) && scene.Record(1).unseen == Versions{} && scene.Record(1, kOther).waiting != std::string("?"), "it wrote nothing");
  scene.Sends(0, kKey, kB);
  scene.Sends(0, kOther, kB);
  {
    std::unique_ptr<DeviceCore> core;
    std::unique_ptr<HubClient> client;
    net.computers[1].replica.reset();
    net.OpenBare(net.computers[1].store.get(), &core, &client);
    Check(Ok(client->Sync(false)), "the older build pulls");
  }
  Check(net.Open(1), "back");
  const EntryRecord row = scene.Record(1), waits = scene.Record(1, kOther);
  Check(row.version == Hash(net, kB) && row.seq == net.Head() && !row.unseen && row.seen.empty(), "the number of the state, never 0, and the rest is not known: " + net.Text(1, "entryRecords"));
  Check(waits.waiting == std::string("?"), "it waits, and its name is not known");
  // The number is good for a command, and what follows is known again.
  net.computers[1].tap = nullptr;
  Check(net.Sync(1), "it is taken back");
  Check(scene.Record(1, kOther).waiting == std::string() && scene.Record(1, kOther).version == Hash(net, kB) && scene.Record(1, kOther).taken_back, "it waits no more, and did not write over the other's");
  Check(net.Sync(2) && scene.Record(2).seq < row.seq, "the others know the true number");
  scene.Sends(1, kKey, kC);
  scene.SyncAll("sent over it");
  const EntryRecord mine = scene.Record(1), theirs = scene.Record(2);
  Check(mine.seq == net.Head() && theirs.seq == mine.seq && !mine.unseen && mine.seen == Versions{Hash(net, kB)} && theirs.unseen == Versions{}, "its own command had seen what it replaced: " + net.Text(1, "entryRecords"));
  Check(net.Open(1) && scene.Record(1).seen == mine.seen, "that is kept too");
}

// The journal is compacted, and a computer that was away for longer comes back.
void TestCompaction() {
  Scene scene("compaction");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  scene.Sends(1, kOther, kA);
  scene.SyncAll("sent");
  net.computers[2].up = false;
  scene.Sends(0, kKey, kB);
  Check(net.Sync(1), "computer 1 is level");
  scene.Sends(1, kKey, kC);
  Check(net.Sync(1), "computer 1 is level");
  const std::string before = net.Text(1, "entryRecords");
  Check(net.Compact(), "compacted");
  const int64_t through = net.Head();
  Check(net.Sync(0) && net.Sync(1) && net.Text(1, "entryRecords") == before, "who is level keeps all it knew");
  scene.Sends(0, kOther, kB);
  net.computers[2].up = true;
  Check(net.Sync(2), "the one that was away comes back, by a snapshot");
  EntryRecord back = scene.Record(2);
  Check(back.version == Hash(net, kC) && back.seq == through && !back.unseen && back.seen.empty(), "the number of the snapshot, and the rest is not known: " + net.Text(2, "entryRecords"));
  back = scene.Record(2, kOther);
  Check(back.version == Hash(net, kB) && back.seq == net.Head() && !back.unseen && back.seen == Versions{Hash(net, kA)}, "what came after the snapshot is known");
  // A true number and one of a snapshot are both good for a command.
  scene.Sends(2, kKey, kA);
  scene.SameState("after the snapshot");
  Check(net.Compact(), "compacted once more, with everybody level");
  scene.Sends(1, kKey, "");
  scene.SameState("the end");
  Check(scene.Record(0).unseen == Versions{} && scene.Record(1).unseen == Versions{} && !scene.Record(2).unseen, "who read every write still knows all of it");
}

// A command that was made before the long absence: one that never left, and one that landed and was compacted away before this computer heard of it.
void TestAwayWithCommand() {
  for (const Fate fate : {Fate::kLostBefore, Fate::kLostAfter}) {
    Scene scene(fate == Fate::kLostBefore ? "away with a command that did not leave" : "away with a command that landed");
    Net& net = scene.net;
    scene.Sends(1, kKey, kA);
    scene.SyncAll("sent");
    net.computers[2].tap = [fate](const HttpRequest& request) { return IsOps(request) ? fate : Fate::kPass; };
    const EntryCommandResult made = net.Send(2, kKey, kB);
    Check(made.made == true && !made.confirmed, "made");
    const std::string attempt = scene.Record(2).waiting.value_or("");
    Check(IsEntryAttempt(attempt), "it waits");
    scene.Sends(0, kKey, kC);
    Check(net.Compact(), "compacted");
    const int64_t head = net.Head();
    Check(net.Open(2), "a restart");
    Check(scene.Record(2).waiting == attempt, "it still waits");
    net.computers[2].tap = nullptr;
    Check(net.Sync(2) && net.Sync(2), "back");
    Check(net.Head() == head + (fate == Fate::kLostBefore ? 1 : 0), "its number is used once: " + std::to_string(net.Head() - head));
    Check(scene.Record(2).waiting == std::string() && scene.Record(2).taken_back == (fate == Fate::kLostBefore), "and waits no more");
    Check(scene.Record(0).version == Hash(net, kC), "the row is the later one's either way");
    scene.SameState("the end");
  }
}

// A computer that knows nothing of entry sync keeps the rows as they are, and everything else of it works.
void TestOldComputer() {
  Scene scene("an older computer");
  scene.Sends(1, kKey, kA);
  scene.Sends(0, kOther, kA);
  scene.SameState("rows it does not know");
  // It works on beside them, from both sides, and over a restart.
  Check(scene.net.OldWrites({PinOp("old1")}), "it makes a pin");
  scene.Sends(2, kKey, kB);
  scene.SameState("a pin and an edit that crossed");
  scene.net.OpenOld();
  Check(scene.net.OldWrites({PinOp("old2")}), "and one after a restart");
  Check(Ok(scene.net.Call(0, "command", Obj({{"command", CommandOf({PinOp("new1")})}}))), "and gets one");
  scene.Sends(0, kKey, "");
  const int64_t deleted = scene.net.Head();
  scene.SameState("the end");
  scene.All("the end", kKey, Kind::kDeleted, kEntryDeleted, deleted, Versions{});
  const std::string tree = CanonicalJson(scene.net.hub->Call("tree", Json()));
  for (const char* pin : {"old1", "old2", "new1"}) Check(tree.find(std::string("\"") + pin + "\"") != std::string::npos, std::string("the pin ") + pin);
}

// Rows another computer should not have written. None stops anything.
void TestMalformed() {
  Scene scene("malformed rows");
  Net& net = scene.net;
  scene.Sends(1, kOther, kA);
  Json later = RowOf(kA), extra = RowOf(kA), null = RowOf(kA);
  later.Set("v", 2);
  extra.Set("x", 1);
  null.Set("value", Json());
  const std::vector<std::pair<std::string, Json>> bad = {{"a later version", later}, {"a field more", extra}, {"a null", null}, {"a number", Json(7)}, {"a text", Json("x")}, {"a list", Arr({Json(1)})},
                                                         {"nothing", Json::MakeObject()}, {"a deletion of nothing", ParseJson("{\"deleted\":true,\"v\":1}")}, {"the largest there can be", Json(std::string(4094, 'x'))}};
  int number = 0;
  auto goes_on = [&](const std::string& what) {
    const std::string pin = "pin" + std::to_string(++number);
    Check(net.OldWrites({PinOp(pin)}), "a pin behind it");
    scene.SameState(what);
    for (size_t i = 0; i < net.computers.size(); ++i) Check(net.Text(i, "entryRecords").rfind("{\"entryBytes\":", 0) == 0, what + ": the rows are still told");
    scene.Sends(1, kOther, number % 2 ? kB : kC);
    const Json tree = net.hub->Call("tree", Json());
    Check(CanonicalJson(tree).find("\"" + pin + "\"") != std::string::npos, what + ": the pin arrived");
  };
  for (const auto& [what, row] : bad) {
    Check(net.OldWrites({Put(kKey, row)}), "written: " + what);
    goes_on(what);
    for (size_t i = 0; i < net.computers.size(); ++i) {
      const EntryRecord record = scene.Record(i);
      Check(record.kind == Kind::kUnsupported && record.version.empty() && record.value.empty() && record.seq > 0 && record.bytes > 0, what + ": it is there, and is not read: " + net.Text(i, "entryRecords"));
    }
    const EntryVault vault = net.Vault(1);
    Json args = ParseJson(net.Arguments(net.StepOver(EntryVault(), kKey, kA), net.NewAttempt()));
    args.Set("overSeq", vault.records.at(kKey).seq);
    Check(scene.RefusalOf(1, args) == "STALE_RECORD", what + ": and it is not written over");
  }
  Check(net.OldWrites({Put(kKey, RowOf(kA), "phones")}), "written: another scope");
  goes_on("another scope");
  Check(scene.Record(2).kind == Kind::kUnsupported, "a row for phones is not an entry");
  Check(net.OldWrites({Put("cfg.later.kind", RowOf(kA)), Put("cfg.x", Json(1)), Put("cfg.rule.a.b", Json(1))}), "written: keys nobody knows");
  goes_on("keys nobody knows");
  const EntryVault vault = net.Vault(2);
  Check(std::count(vault.row_keys.begin(), vault.row_keys.end(), "cfg.later.kind") == 1 && !vault.records.count("cfg.later.kind"), "an unknown kind is named, and is no record");
  Check(vault.size.entry_bytes == net.Vault(0).size.entry_bytes && vault.size.entry_bytes > 3 * EntryRowBytes(kKey, RowOf(kA)), "all of them count");
  // The row is made good again, by the computer that broke it.
  Check(net.OldWrites({Put(kKey, RowOf(kA))}), "made good");
  goes_on("made good");
  Check(scene.Record(1).kind == Kind::kLive && scene.Record(1).unseen == Versions{}, "it is a row again");
  scene.Sends(1, kKey, kB);
  // No Crescent deletes a row. One that does stops nothing either, and what the row was is not known when it is back.
  Check(net.OldWrites({Obj({{"op", "collection.delete"}, {"collection", "settings"}, {"key", kKey}})}), "deleted outright");
  goes_on("deleted outright");
  EntryNoteMap notes;
  notes[kKey].base = Hash(net, kB);
  Check(net.Vault(1, notes).records.at(kKey).kind == Kind::kNone && !net.Vault(1).records.count(kKey), "there is no row");
  Check(net.Open(1), "a restart");
  scene.Sends(0, kKey, kC);
  scene.SyncAll("back");
  scene.All("back", kKey, Kind::kLive, Hash(net, kC), net.Head(), std::nullopt);
  // Several rows in one command, and one row twice: the last one counts.
  Check(net.OldWrites({Put(kKey, RowOf(kA)), Put(kKey, RowOf(kB)), Put("cfg.mode.focus", RowOf(kA))}), "many in one");
  goes_on("many in one");
  Check(scene.Record(1).version == Hash(net, kB) && scene.Record(1, "cfg.mode.focus").unseen == Versions{}, "the last one counts");
}

// What no honest core sends: a row that is too large, which every computer drops, and an entry that only a newer Crescent can read, behind which nothing is known.
void TestForeign() {
  Scene scene("a foreign build");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  const int64_t seq = net.Head();
  Check(Ok(net.OldSync()) && net.OldSeals(Numbered(CommandOf({Put(kKey, Json(std::string(60000, 'x'))), Put(kOther, RowOf(ValueOf(4097)))}), 1), 2), "too large");
  scene.SameState("too large");
  scene.All("too large: the row is as it was", kKey, Kind::kLive, Hash(net, kA), seq, Versions{});
  Check(!net.Vault(1).records.count(kOther), "and there is no new one");
  scene.Sends(2, kKey, kB);
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Scene again("a newer Crescent, computer " + std::to_string(i));
    again.Sends(2, kKey, kA);
    Check(net.Sync(i), "level");
    const Json args = ParseJson(net.Arguments(net.StepOver(net.Vault(i), kKey, kB), net.NewAttempt()));
    Check(net.OldSeals(Numbered(CommandOf({Put(kKey, RowOf(kC))}), 2), kReaderVersion + 1), "written by a newer one");
    const int64_t head = net.Head();
    Check(S(net.Call(i, "entryCommand", args), "error") == "NOT_CONNECTED" && net.Head() == head, "the row may have changed: nothing is sent");
    const Json records = net.Call(i, "entryRecords");
    Check(S(records, "error") == "NOT_READY", "and the rows are not told: they are of before: " + CanonicalJson(records));
  }
}

// The guard, for a command that is in the queue and that `entryCommand` did not put there. No entry row goes out. One that is about entry rows alone is taken back, so what an older or a
// later build left there holds nothing up; anything else is refused and kept, as before.
void TestGuard() {
  const Json put = Put(kKey, RowOf(kB));
  Json later = RowOf(kB);
  later.Set("v", 2);
  const std::vector<std::tuple<std::string, std::vector<Json>, bool>> queued = {  // (the last: it is taken back)
      {"an entry", {put}, true},
      {"a deletion", {Put(kKey, *EntryDeletionRow(std::string(64, 'a')))}, true},
      {"two entries", {put, Put(kOther, RowOf(kB))}, true},
      {"an entry and a pin", {put, PinOp("p")}, false},
      {"a pin and an entry", {PinOp("p"), put}, false},
      {"a collection.delete", {Obj({{"op", "collection.delete"}, {"collection", "settings"}, {"key", kKey}})}, true},
      {"a later version", {Put(kKey, later)}, true},
      {"an unknown kind", {Put("cfg.other.a", RowOf(kB))}, true},
      {"a setting that does not sync", {Put("cfg.set.scripts.control", RowOf("true"))}, true},
      {"another scope", {Put(kKey, RowOf(kB), "phones")}, true},
      {"another setting", {Put("anything", Json(1))}, false},
      {"another computer's record", {Put("dev.somebody", Json(1))}, false},
      {"another computer's name", {Obj({{"op", "collection.put"}, {"collection", "devices"}, {"key", "somebody"}, {"value", Obj({{"name", "x"}})}})}, false},
  };
  for (const auto& [what, ops, back] : queued) {
    Scene scene("the guard: " + what);
    Net& net = scene.net;
    {
      std::unique_ptr<DeviceCore> core;
      std::unique_ptr<HubClient> client;
      net.computers[1].replica.reset();
      net.OpenBare(net.computers[1].store.get(), &core, &client);
      Check(Ok(core->Command(CommandOf(ops))) && Ok(core->Command(CommandOf({PinOp("behind")}))), "it is in the queue, and a pin behind it");
    }
    Check(net.Open(1), "open");
    const int64_t head = net.Head();
    const Json synced = net.Call(1, "sync");
    Check(Ok(synced) == back && net.Head() == head + (back ? 2 : 0) && HasPin(net, "behind") == back && (back || S(synced, "error") == "UNSAFE_OP"), CanonicalJson(synced));
    Check(!net.hub->core()->replica()->confirmed().collections.count("settings"), "no row");
    if (back) scene.SameState("it was taken back");
  }
  // One that was made here, and is no longer to the letter what was made.
  Scene scene("the guard: a changed command");
  Net& net = scene.net;
  MakesOne(&scene, kKey, kB);
  net.computers[1].replica.reset();
  {
    Store store(net.computers[1].store->table());
    const auto rows = store.Scan("core.pending");
    Check(rows.size() == 1, "one waits");
    Json entry = ParseJson(rows.front().second), command = *entry.Get("command");
    command.Set("at", 1);
    entry.Set("command", command);
    store.Begin();
    store.PutJson("core.pending", rows.front().first, entry);
    store.Commit();
  }
  const int64_t head = net.Head();
  Check(net.Open(1) && net.Sync(1) && net.Head() == head + 1 && net.Sync(0) && !net.Vault(0).records.count(kKey), "it does not go");
}

// Section 1.3, the entries' cap. (The state's own budget is TestDropped: filling 16 MiB over four computers takes a minute.)
void TestFull() {
  Scene scene("a full vault");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  const std::string filler = ValueOf(4096);
  std::vector<Json> ops;
  int64_t entries = net.Vault(1).size.entry_bytes;
  for (int i = 0;; ++i) {
    const std::string key = "cfg.panel.m" + std::to_string(i);
    if (entries + EntryRowBytes(key, RowOf(filler)) > kMaxEntryVaultBytes) break;
    entries += EntryRowBytes(key, RowOf(filler));
    ops.push_back(Put(key, RowOf(filler)));
    if (ops.size() == 25) Check(net.OldWrites(std::exchange(ops, {})), "filled");
  }
  const int64_t rest = kMaxEntryVaultBytes - entries - 100;
  if (rest > 200) {
    entries += rest;
    ops.push_back(Put("cfg.panel.rest", RowOf(ValueOf(static_cast<size_t>(rest - 14 - 35)))));  // (14: the key)
  }
  Check(net.OldWrites(ops), "filled");
  scene.SyncAll("full");
  Check(net.Vault(1).size.entry_bytes == entries, "the size is told");
  for (const size_t i : {size_t{0}, size_t{1}}) {
    Check(net.Sync(i), "level");
    Check(net.Send(i, kOther, filler).error == "VAULT_FULL", "no room for a new entry");
    Check(net.Send(i, kKey, filler).error == "VAULT_FULL", "nor for one that grows");
    scene.Sends(i, kKey, i ? kB : kC);
  }
  scene.Sends(1, "cfg.panel.m1", "");
  scene.Sends(1, kOther, ValueOf(3000));
  scene.SameState("the end");
}

// ---- What is kept beside the state, by itself ----

void TestBounds() {
  g_section = "bounds";
  Bench bench;
  auto value = [](int n) { return RowOf("{\"n\":" + std::to_string(n) + "}"); };
  auto version = [&](int n) { return EntryVersion(bench.crypto, "{\"n\":" + std::to_string(n) + "}"); };
  bench.Land("a", 0, kKey, value(0));
  for (int n = 1; n < 20; ++n) {
    bench.Land("a", 0, kKey, value(n));
    Check(bench.Tell(kKey).unseen == Versions{} && bench.Tell(kKey).seen.empty(), "a device has seen its own: every version before is known to have been seen, however many");
  }
  Bench half;
  half.Land("a", 0, kKey, value(0));
  half.Land("b", 0, kKey, value(1));
  Check(half.rows.ToSave(Replica("me")).has_value(), "it is to be saved");
  half.rows.Saved();
  Check(!half.rows.ToSave(Replica("me")), "and once is enough");
  bench.Land("x", bench.seq - 1, kKey, value(100));
  EntryRecord record = bench.Tell(kKey);
  Check(!record.unseen && record.seen.empty() && record.seq == bench.seq, "one that had not seen the last: nothing before is known to have been seen");
  bench.Land("y", bench.seq, kKey, value(101));
  record = bench.Tell(kKey);
  Check(!record.unseen && record.seen == Versions{version(100)}, "from there on what was seen is known");
  for (int n = 0; n < 20; ++n) bench.Land("y", bench.seq, kKey, value(200 + n));
  record = bench.Tell(kKey);
  Check(!record.unseen && record.seen.size() == kMaxEntryVersionsKept && record.seen.count(version(218)) && !record.seen.count(version(100)), "the last ones are kept");
  bench.Land("z", bench.seq, kKey, value(218));
  Check(!bench.Tell(kKey).seen.count(version(218)) && bench.Tell(kKey).seen.count(version(219)), "but not one that is the row's again");
  bench.Land("y", bench.seq - 1, kKey, value(300));
  Check(!bench.Tell(kKey).unseen && bench.Tell(kKey).seen.empty(), "nor any, once one was replaced unseen");

  // An op that every computer drops is no write: a row that is too large, and what is no row at all.
  Bench drops;
  drops.Land("a", 0, kKey, value(0));
  drops.Land("b", 0, kKey, Json(std::string(5000, 'x')));
  drops.Land("b", 0, kOther, Json(std::string(5000, 'x')));
  Check(drops.Tell(kKey).seq == 1 && drops.Tell(kKey).unseen == Versions{} && !drops.Row(kOther), "too large: the row is as it was, under its number");
  drops.Land("b", 1, kOther, value(1));
  Check(drops.Tell(kOther).seq == drops.seq && drops.Tell(kOther).unseen == Versions{}, "and the first true write of a row is its first");

  // Many rows: how large it gets, and that it ends.
  Bench many;
  const std::string device(43, 'd');
  const size_t empty = many.Kept().size();
  for (size_t n = 0; n < kMaxEntryRowsKept + 5; ++n) many.Land(device, many.seq, "cfg.rule.r" + std::to_string(100000 + n), RowOf("1"));
  const size_t size = many.Kept().size();
  std::printf("kept beside the state: %zu bytes for %zu rows, %zu for each\n", size, kMaxEntryRowsKept, (size - empty) / kMaxEntryRowsKept);
  Check(size < 1024 * 1024, "it is bounded");
  const std::string last = "cfg.rule.r" + std::to_string(100000 + kMaxEntryRowsKept + 4);
  Check(!many.Tell(last).unseen && many.Tell("cfg.rule.r100000").unseen == Versions{}, "a row past the bound is one of which nothing is known");
  Check(many.Tell(last).seq == many.seq, "but its number, from the state of this run");
  EntryRows again;
  again.Load(many.state, many.seq + 7, many.Kept());
  EntryRecord loaded;
  CollectionRecord stored = many.state.collections.at("settings").at(last);
  stored.seq = 0;  // a stored state has none
  again.Tell(last, stored, &loaded);
  Check(loaded.seq == many.seq + 7 && !loaded.unseen, "after a restart the number of the state it was loaded with, never 0");
}

// The budget of the whole state: a command that would pass it is not made, and one that found room and lands when there is none is dropped by every computer. The row is as it was, and the
// notes and the plan say that the vault is full.
void TestDropped() {
  g_section = "the state's budget";
  Bench bench;
  bench.Land("me", 0, kKey, RowOf(kA));
  const EntryRecord before = bench.Tell(kKey);
  const std::string larger = ValueOf(500);
  EntryStep step;
  step.key = kKey;
  step.action = EntryStep::Action::kSend;
  step.value = larger;
  step.here = EntryVersion(bench.crypto, larger);
  step.record = EntryVersion(bench.crypto, kA);
  step.record_seq = before.seq;
  EntryNotes notes;
  notes.id = std::string(32, 'b');
  notes.entries[kKey].base = step.record;
  EntryStep removal = step;
  removal.action = EntryStep::Action::kSendDeletion;

  // Rows of other kinds until 60 bytes are left, in a replica that is loaded from the state.
  State full = bench.state;
  int64_t seq = bench.seq;
  while (kStateBudget - full.bytes > 60) {
    const std::string key = "fill" + std::to_string(++seq);
    const int64_t left = kStateBudget - full.bytes - 60, overhead = EntryRowBytes(key, Json(""));
    int64_t bytes = std::min(left, int64_t{4096} + overhead - 2);
    if (left - bytes > 0 && left - bytes < 200) bytes -= 200;
    const Json command = Numbered(CommandOf({Put(key, Json(std::string(static_cast<size_t>(bytes - overhead), 'y')))}), seq);
    ApplyContext context;
    context.seq = seq;
    context.device = "a";
    context.base_seq = seq - 1;
    context.min_reader_version = 2;
    ApplyCommand(&full, command, context);
  }
  Check(kStateBudget - full.bytes == 60, "60 bytes are left: " + std::to_string(kStateBudget - full.bytes));
  Replica replica("me");
  replica.LoadSnapshot(SerializeState(full), seq, 2);
  EntryRows rows;
  rows.Rebuilt(replica.confirmed(), seq);
  auto refusal = [&](EntryStep one) {
    one.record_seq = seq;
    std::string args;
    EntryOrder order;
    Check(EntryCommandArguments(one, "v", std::string(32, 'a') + ".1", &args) && ReadEntryOrder(ParseJson(args), &order).empty(), "an order: " + args);
    return EntryOrderRefusal(bench.crypto, order, replica, rows);
  };
  Check(refusal(step) == "VAULT_FULL", "a row that grows past the budget");
  Check(refusal(removal) == "VAULT_FULL", "and a deletion that does: it is larger than a small value");
  step.value = kB;
  Check(refusal(step).empty(), "one that does not grow goes");
  step.value = larger;

  // It was made while there was room.
  bench.state.bytes = kStateBudget - 1000;
  const std::string attempt = NoteEntrySend(step, bench.state.bytes, &notes);
  NoteEntrySent(step, attempt, true, &notes);
  bench.state.bytes = kStateBudget - 60;
  bench.Land("me", bench.seq, kKey, RowOf(larger));
  const EntryRecord after = bench.Tell(kKey);
  Check(after.seq == before.seq && after.unseen == Versions{}, "it landed and was dropped: the row has the number it had");
  EntryPlanInput input;
  input.usable = true;
  input.here[kKey] = EntryHere{larger, {}};
  input.records[kKey] = ReadEntryRow(bench.crypto, kKey, bench.state.collections.at("settings").at(kKey).value, "all");
  bench.rows.Tell(kKey, bench.state.collections.at("settings").at(kKey), &input.records[kKey]);
  input.records[kKey].waiting.emplace();
  input.notes = notes.entries;
  input.size.state_bytes = bench.state.bytes;
  const std::vector<EntryStep> steps = PlanEntries(bench.provider.table(), input);
  Check(steps.size() == 1 && steps.front().action == EntryStep::Action::kNone && steps.front().reason == kEntryVaultFull, "the plan says that the vault is full");
}

// A row the store has nothing of, although what was kept is whole: a build that knew fewer kinds wrote it. It keeps the number it gets, however far the journal goes on.
void TestLearned() {
  g_section = "a kind that was learned";
  Bench bench;
  bench.Land("a", 0, kKey, RowOf(kA));
  EntryRows first, second;
  first.Load(bench.state, 10, "{\"attempts\":{},\"back\":[],\"rows\":{},\"v\":1}");
  const std::optional<std::string> kept = first.ToSave(Replica("me"));
  Check(kept.has_value(), "it is to be saved");
  second.Load(bench.state, 20, kept);
  EntryRecord record;
  CollectionRecord stored = bench.state.collections.at("settings").at(kKey);
  stored.seq = 0;
  second.Tell(kKey, stored, &record);
  Check(record.seq == 10 && !record.unseen && record.seen.empty(), "the same number after the next start: " + std::to_string(record.seq));
}

// Damage to what was kept: nothing is believed, and nothing stops.
void TestDamage() {
  Scene scene("damage");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  scene.Sends(1, kKey, kB);
  const std::string space = "core.state", key = Hex(ToBytes("rows"));
  const Json disk = net.computers[1].store->Dump();
  const Json* found = disk.Get(space) ? disk.Get(space)->Get(key) : nullptr;
  Check(found != nullptr, "it is kept in the protected space");
  if (!found) return;
  const std::string kept = found->as_string();
  Check(kept.rfind("{\"attempts\":{},\"back\":[],\"rows\":{\"cfg.panel.notes\":{\"d\":\"" + net.DeviceOf(1) + "\",\"s\":" + std::to_string(net.Head()) + ",\"w\":true}},\"v\":1}", 0) == 0, "what is kept, and no attempt that is over: " + kept);
  std::vector<std::string> damaged = {"", "x", "[]", "{}", "{\"attempts\":{},\"rows\":{},\"v\":2}", "{\"attempts\":{},\"rows\":[],\"v\":1}", "{\"attempts\":{\"a\":\"b\"},\"rows\":{},\"v\":1}", "{\"attempts\":[],\"rows\":{},\"v\":1}",
                                      "{\"attempts\":{},\"rows\":{\"cfg.panel.notes\":1},\"v\":1}", "{\"attempts\":{},\"rows\":{\"cfg.panel.notes\":{\"s\":-1}},\"v\":1}", "{\"attempts\":{},\"rows\":{\"cfg.panel.notes\":{\"s\":999999}},\"v\":1}",
                                      "{\"attempts\":{},\"rows\":{\"cfg.panel.notes\":{\"s\":1,\"x\":[1]}},\"v\":1}", "{\"attempts\":{},\"rows\":{},\"v\":1}"};
  // Each is broken in one place only.
  for (std::string& text : damaged) {
    if (text.rfind("{\"attempts\":", 0) == 0) text.insert(text.find(",\"rows\""), ",\"back\":[]");
  }
  damaged.insert(damaged.end(), {"{\"attempts\":{},\"rows\":{},\"v\":1}", "{\"attempts\":{},\"back\":{},\"rows\":{},\"v\":1}", "{\"attempts\":{},\"back\":[1],\"rows\":{},\"v\":1}"});
  // More than is ever written: a row with too many versions, one that is whole and has any, and too many rows.
  const auto with = [&](const std::string& row, size_t others) {
    std::string text = "{\"attempts\":{},\"back\":[],\"rows\":{\"cfg.panel.notes\":" + row;
    for (size_t n = 0; n < others; ++n) text += ",\"cfg.rule.r" + std::to_string(100000 + n) + "\":{\"s\":1}";
    return text + "},\"v\":1}";
  };
  const std::string at = "{\"s\":" + std::to_string(net.Head()), eight = "\"1\",\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\"";
  damaged.insert(damaged.end(), {with(at + ",\"x\":[" + eight + ",\"9\"]}", 0), with(at + ",\"w\":true,\"x\":[\"1\"]}", 0), with(at + ",\"w\":true}", kMaxEntryRowsKept)});
  for (size_t cut = 1; cut < kept.size(); cut += 7) damaged.push_back(kept.substr(0, cut));
  for (const std::string& text : damaged) {
    Json broken = disk;
    Json state = *disk.Get(space);
    state.Set(key, Json(text));
    broken.Set(space, state);
    net.computers[1].store->Load(broken);
    Check(net.Open(1), "it opens with " + text);
    const EntryRecord record = scene.Record(1);
    Check(record.version == Hash(net, kB) && record.seq == net.Head() && !record.unseen && record.seen.empty(), "nothing is known but the state: " + text);
  }
  // And as much as is ever written.
  for (const auto& [text, seen] : {std::pair{with(at + ",\"x\":[" + eight + "]}", 0), size_t{8}}, std::pair{with(at + ",\"x\":[\"1\"]}", kMaxEntryRowsKept - 1), size_t{1}}}) {
    Json full = disk, state = *disk.Get(space);
    state.Set(key, Json(text));
    full.Set(space, state);
    net.computers[1].store->Load(full);
    Check(net.Open(1) && scene.Record(1).seen.size() == seen, "the bounds themselves are read");
  }
  net.computers[1].store->Load(disk);
  Check(net.Open(1) && scene.Record(1).unseen == Versions{}, "whole, it is believed");
  scene.Sends(1, kKey, kC);
}

// The caller's side, over texts nobody should send.
void TestReading() {
  Scene scene("reading");
  Net& net = scene.net;
  scene.Sends(1, kKey, kA);
  scene.Sends(1, kOther, kA);
  scene.Sends(1, kOther, "");
  Check(net.Sync(2), "level");
  const std::string answer = net.Text(2, "entryRecords");
  EntryVault vault;
  Check(ReadEntryRecords(answer, {}, &vault) && vault.records.size() == 2, "whole");
  for (size_t cut = 0; cut < answer.size(); ++cut) Check(!ReadEntryRecords(answer.substr(0, cut), {}, &vault) && vault.records.empty() && vault.row_keys.empty() && vault.vault.empty(), "cut short");
  const Json whole = ParseJson(answer);
  const auto refused = [&](const Json& json, const std::string& what) { Check(!ReadEntryRecords(CanonicalJson(json), {}, &vault) && vault.records.empty(), what); };
  auto without = [](const Json& object, const std::string& name) {
    Json rest = Json::MakeObject();
    for (const auto& [key, value] : object.members()) {
      if (key != name) rest.Set(key, value);
    }
    return rest;
  };
  for (const auto& [name, value] : whole.members()) {
    refused(without(whole, name), "without " + name);
    Json other = whole;
    other.Set(name, Json());
    refused(other, name + " is null");
  }
  const auto with_row = [&whole](const std::string& key, const Json& row) {
    Json changed = whole, rows = *whole.Get("rows");
    rows.Set(key, row);
    changed.Set("rows", rows);
    return changed;
  };
  for (const char* key : {kKey, kOther}) {
    const Json row = *whole.Get("rows")->Get(key);
    for (const auto& [name, value] : row.members()) {
      if (name == "value" && value.as_string().empty()) continue;  // a deletion's is empty all the same
      refused(with_row(key, without(row, name)), std::string(key) + " without " + name);
      Json other = row;
      other.Set(name, Json(true));
      if (name != "value" || key == std::string(kKey)) refused(with_row(key, other), name + " of another type");
    }
    Json both = row, kind = row;
    both.Set("seen", Json::MakeArray());
    kind.Set("kind", "other");
    refused(with_row(key, both), "seen and unseen");
    refused(with_row(key, kind), "an unknown kind");
  }
  refused(with_row("cfg.other.a", *whole.Get("rows")->Get(kKey)), "a key nobody knows");

  using Made = std::optional<bool>;
  for (const auto& [text, made, confirmed] : std::vector<std::tuple<std::string, Made, bool>>{{"", {}, false},
                                                                                             {"{", {}, false},
                                                                                             {"[]", {}, false},
                                                                                             {"{}", {}, false},
                                                                                             {"{\"ok\":1}", {}, false},
                                                                                             {"{\"ok\":true,\"state\":\"confirmed\"}", true, true},
                                                                                             {"{\"ok\":true,\"state\":\"waiting\"}", true, false},
                                                                                             {"{\"ok\":true}", true, false},
                                                                                             {"{\"error\":\"STALE_RECORD\",\"ok\":false}", false, false},
                                                                                             {"{\"error\":\"QUEUE_BUSY\",\"ok\":false}", false, false},
                                                                                             {"{\"error\":\"STORAGE\",\"ok\":false}", {}, false},
                                                                                             {"{\"error\":\"CRYPTO\",\"ok\":false}", {}, false},
                                                                                             {"{\"error\":\"INTERNAL\",\"ok\":false}", {}, false},
                                                                                             {"{\"error\":\"SOMETHING_NEW\",\"ok\":false}", {}, false},
                                                                                             {"{\"ok\":false}", {}, false}}) {
    const EntryCommandResult result = ReadEntryCommandAnswer(text);
    Check(result.made == made && result.confirmed == confirmed, "the answer " + text);
  }
  EntryStep step = net.StepOver(net.Vault(1), kKey, kB);
  const std::string attempt = net.NewAttempt();
  std::string args = "left";
  Check(EntryCommandArguments(step, "v", attempt, &args) && !args.empty(), "a step that is sent");
  for (const EntryStep::Action action : {EntryStep::Action::kNone, EntryStep::Action::kTake, EntryStep::Action::kRemove}) {
    EntryStep other = step;
    other.action = action;
    Check(!EntryCommandArguments(other, "v", attempt, &args) && args.empty(), "another step has no command");
  }
  Check(!EntryCommandArguments(step, "", attempt, &args) && !EntryCommandArguments(step, "v", "?", &args), "no vault, no attempt");
  step.value = "{\"a\":null}";
  Check(!EntryCommandArguments(step, "v", attempt, &args) && args.empty(), "a value that cannot travel");
  EntryNotes notes;
  notes.id = std::string(32, 'b');
  step.value = kB;
  Check(IsEntryAttempt(NoteEntrySend(step, 1, &notes)), "the notes' name is one");
}

}  // namespace

int main(int argc, char**) {
  const bool timed = argc > 1;
  const auto run = [timed](void (*test)()) {
    const auto start = std::chrono::steady_clock::now();
    test();
    if (timed) std::printf("%s: %lld ms\n", g_section.c_str(), static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
  };
  run(TestLife);
  run(TestOldDeletion);
  run(TestRefusals);
  run(TestNotReady);
  run(TestTakenBack);
  run(TestTakenBackFor);
  run(TestLateArrival);
  run(TestTakenBackFaults);
  run(TestCrossing);
  run(TestBrokenChain);
  run(TestMoving);
  run(TestHubsQueue);
  run(TestOldBinding);
  run(TestUnreadable);
  run(TestNoRow);
  run(TestFaults);
  run(TestStorage);
  run(TestLyingStore);
  run(TestRestarts);
  run(TestOlderBuildBetween);
  run(TestCompaction);
  run(TestAwayWithCommand);
  run(TestOldComputer);
  run(TestMalformed);
  run(TestForeign);
  run(TestGuard);
  run(TestFull);
  run(TestBounds);
  run(TestDropped);
  run(TestLearned);
  run(TestDamage);
  run(TestReading);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
