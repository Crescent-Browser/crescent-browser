// Copyright 2026 Crescent Authors. MIT License.
// Look records (look_sync.h, SPEC 6.13): keys, the `lookRecords` answer and how it is read, what a joined computer may send, and the plan: who wins at first contact, what travels afterwards,
// and the layout, which is taken once. The guard in place is desktop_replica_test.cc.
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/look_sync.h"
#include "native/core/sync/providers/openssl_crypto.h"

using namespace crescent::sync;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}

providers::OpenSslCrypto g_provider;
const Crypto g_crypto(g_provider.table());

const std::string kProfile = "3f0c1b9e-0000-4000-8000-000000000001";
const std::string kSpace = kProfile + "_3f0c1b9e-0000-4000-8000-000000000002";
const std::string kBlue = R"({"color":"#3366AA","v":1})", kRed = R"({"color":"#AA3333","v":1})", kGreen = R"({"color":"#33AA33","v":1})";

LookRecords Vault(const std::string& key, const std::string& value) {
  LookRecords r;
  if (!value.empty()) r.values[key] = value;
  return r;
}
LookMemory Agreed(const std::string& mine, const std::string& theirs) { return {LookFingerprint(g_crypto, mine), LookFingerprint(g_crypto, theirs)}; }

Json Put(const std::string& key, const std::string& value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("scope", "all");
  op.Set("value", ParseJson(value));
  return op;
}
Json Ops(std::vector<Json> list) {
  Json ops = Json::MakeArray();
  for (Json& op : list) ops.Push(std::move(op));
  return ops;
}

void Keys() {
  g_section = "keys";
  const std::string look = LookKey(g_crypto, kSpace), layout = LayoutKey(g_crypto, kProfile);
  Check(look.size() == 37 && look.rfind("look.", 0) == 0 && IsLookKey(look), "a Space's look");
  Check(layout.size() == 39 && IsLookKey(layout) && layout.substr(7) != look.substr(5), "a Profile's layout");
  Check(LookKey(g_crypto, kProfile) != look, "each node has its own");
  Check(IsLookKey(kSpaceRowKey) && !IsLookKey("order.") && !IsLookKey("order.spaces2") && !IsLookKey("order.folders"), "the order of the Space row");
  for (const std::string& bad : {std::string("look."), std::string("look.xyz"), look + "0", std::string("theme.mine"), std::string("hub.mac"), "look." + std::string(32, 'A')}) Check(!IsLookKey(bad), bad);
}

void Reading() {
  g_section = "reading";
  const std::string key = LookKey(g_crypto, kSpace), other = LookKey(g_crypto, kProfile);
  State state;
  state.collections["settings"][key].value = ParseJson(kBlue);
  state.collections["settings"][other].value = ParseJson(R"({"v":2,"anything":1})");
  state.collections["settings"]["theme.mine"].value = ParseJson(R"({"v":1})");
  Replica::Pending waiting;
  waiting.command = Json::MakeObject();
  waiting.command.Set("ops", Ops({Put(other, kRed)}));
  LookRecords read;
  Check(ReadLookRecords(CanonicalJson(LookRecordsAnswer(state, {waiting})), &read), "the answer reads");
  Check(read.values.size() == 1 && read.values[key] == kBlue, "only look rows, as they are");
  Check(read.later.contains(other), "a later format is named, not read");
  Check(read.queued == std::set<std::string>{other}, "what waits for the Hub");
  for (const char* bad : {"", "{}", R"({"ok":false})", R"({"ok":true,"records":[],"queued":[]})", "nonsense"}) Check(!ReadLookRecords(bad, &read), bad);
}

void Guard() {
  g_section = "guard";
  const std::string key = LookKey(g_crypto, kSpace);
  Check(LookOpsAllowed(Ops({Put(key, kBlue), Put(LayoutKey(g_crypto, kProfile), R"({"tabs":"side","v":1})")})), "puts of look records");
  Check(LookOpsAllowed(Ops({Put(kSpaceRowKey, R"({"row":["0123456789ab.0123456789ab"],"v":1})")})), "the order of the Space row");
  Check(!LookOpsAllowed(Ops({})), "nothing");
  Check(!LookOpsAllowed(Ops({Put("hub.mac", kBlue)})), "another key");
  Check(!LookOpsAllowed(Ops({Put(key, R"({"v":2})")})), "a later format");
  Check(!LookOpsAllowed(Ops({Put(key, R"("text")")})), "not an object");
  Check(!LookOpsAllowed(Ops({Put(key, "{\"v\":1,\"x\":\"" + std::string(kMaxLookValueBytes, 'x') + "\"}")})), "too large");
  Json scoped = Put(key, kBlue);
  scoped.Set("scope", "phones");
  Check(!LookOpsAllowed(Ops({scoped})), "another scope");
  Json extra = Put(key, kBlue);
  extra.Set("more", true);
  Check(!LookOpsAllowed(Ops({extra})), "an extra member");
  Json removed = Json::MakeObject();
  removed.Set("op", "collection.delete");
  removed.Set("collection", "settings");
  removed.Set("key", key);
  Check(!LookOpsAllowed(Ops({Put(key, kBlue), removed})), "never a delete");
}

void FirstContact() {
  g_section = "first contact";
  const std::string key = LookKey(g_crypto, kSpace);
  LookPlan plan = PlanLooks(g_crypto, {{key, ""}}, Vault(key, kBlue), {}, false);
  Check(plan.take.size() == 1 && plan.take[0].mine == kBlue && plan.send.empty(), "a computer that joined looks as the vault says");
  plan = PlanLooks(g_crypto, {{key, kRed}}, Vault(key, kBlue), {}, false);
  Check(plan.take.size() == 1 && plan.send.empty(), "also where it had a look of its own");
  plan = PlanLooks(g_crypto, {{key, kRed}}, Vault(key, kBlue), {}, true);
  Check(plan.take.empty() && plan.send.size() == 1 && plan.send[0].mine == kRed, "the computer the library came from keeps its own, and tells the vault");
  plan = PlanLooks(g_crypto, {{key, ""}}, Vault(key, kBlue), {}, true);
  Check(plan.take.size() == 1, "unless it has none");
  plan = PlanLooks(g_crypto, {{key, ""}}, Vault(key, ""), {}, true);
  Check(plan.take.empty() && plan.send.empty(), "nothing chosen is nothing to say");
  plan = PlanLooks(g_crypto, {{key, kRed}}, Vault(key, ""), {}, false);
  Check(plan.send.size() == 1, "a look the vault has none for is sent by any computer");
  plan = PlanLooks(g_crypto, {{key, kBlue}}, Vault(key, kBlue), {}, false);
  Check(plan.take.empty() && plan.send.empty() && plan.agreed.contains(key), "in step: remembered");
}

void Afterwards() {
  g_section = "afterwards";
  const std::string key = LookKey(g_crypto, kSpace);
  const std::map<std::string, LookMemory> blue = {{key, Agreed(kBlue, kBlue)}};
  for (const bool leads : {false, true}) {
    LookPlan plan = PlanLooks(g_crypto, {{key, kRed}}, Vault(key, kBlue), blue, leads);
    Check(plan.send.size() == 1 && plan.send[0].mine == kRed && plan.take.empty(), "a change made here is sent");
    plan = PlanLooks(g_crypto, {{key, kBlue}}, Vault(key, kRed), blue, leads);
    Check(plan.take.size() == 1 && plan.take[0].mine == kRed && plan.send.empty(), "a change made elsewhere is taken");
    plan = PlanLooks(g_crypto, {{key, kGreen}}, Vault(key, kRed), blue, leads);
    Check(plan.send.size() == 1 && plan.take.empty(), "both changed: this computer's is sent");
    plan = PlanLooks(g_crypto, {{key, ""}}, Vault(key, kBlue), blue, leads);
    Check(plan.send.size() == 1 && plan.send[0].mine == R"({"v":1})", "a look taken off is said");
    plan = PlanLooks(g_crypto, {{key, kBlue}}, Vault(key, R"({"v":1})"), blue, leads);
    Check(plan.take.size() == 1 && plan.take[0].mine.empty(), "and taken off elsewhere");
    plan = PlanLooks(g_crypto, {{key, ""}}, Vault(key, R"({"v":1})"), {}, leads);
    Check(plan.take.empty() && plan.send.empty(), "none is none");
    // A theme this computer makes something else of (it is not on it): nothing goes back and forth.
    plan = PlanLooks(g_crypto, {{key, kGreen}}, Vault(key, kBlue), {{key, Agreed(kGreen, kBlue)}}, leads);
    Check(plan.take.empty() && plan.send.empty(), "what was made of a record is not a change");
  }
  LookRecords waiting = Vault(key, kBlue);
  waiting.queued.insert(key);
  Check(PlanLooks(g_crypto, {{key, kRed}}, waiting, blue, true).send.empty(), "nothing while a command waits");
  LookRecords later;
  later.later.insert(key);
  const LookPlan plan = PlanLooks(g_crypto, {{key, kRed}}, later, {}, true);
  Check(plan.send.empty() && plan.take.empty(), "a later format is left alone");
}

void Layout() {
  g_section = "layout";
  const std::string key = LayoutKey(g_crypto, kProfile), side = R"({"tabs":"side","v":1})", top = R"({"tabs":"top","v":1})";
  Check(PlanLooks(g_crypto, {{key, top, true}}, Vault(key, ""), {}, true).send.size() == 1, "the leading computer says where its tabs are");
  Check(PlanLooks(g_crypto, {{key, top, true}}, Vault(key, ""), {}, false).send.empty(), "no other does");
  Check(PlanLooks(g_crypto, {{key, "", true}}, Vault(key, top), {}, false).take.size() == 1, "a new computer takes it");
  const LookPlan own = PlanLooks(g_crypto, {{key, side, true}}, Vault(key, top), {}, false);
  Check(own.take.empty() && own.send.empty() && own.agreed.contains(key), "one that chose keeps its own");
  Check(PlanLooks(g_crypto, {{key, top, true}}, Vault(key, side), {{key, Agreed(top, top)}}, false).take.empty(), "a later change stays on the computer it was made on");
}

// The order of the Space row goes by the rules of a look: the leading computer's first, the last change afterwards.
void SpaceRow() {
  g_section = "space row";
  const std::string mine = R"({"row":["aaaaaaaaaaaa","bbbbbbbbbbbb"],"v":1})", theirs = R"({"row":["bbbbbbbbbbbb","aaaaaaaaaaaa"],"v":1})";
  Check(PlanLooks(g_crypto, {{kSpaceRowKey, mine}}, Vault(kSpaceRowKey, ""), {}, true).send.size() == 1, "an order the person made is sent");
  Check(PlanLooks(g_crypto, {{kSpaceRowKey, ""}}, Vault(kSpaceRowKey, ""), {}, true).send.empty(), "the order nobody made is not");
  Check(PlanLooks(g_crypto, {{kSpaceRowKey, ""}}, Vault(kSpaceRowKey, mine), {}, false).take.size() == 1, "a computer that joins has the library's");
  Check(PlanLooks(g_crypto, {{kSpaceRowKey, theirs}}, Vault(kSpaceRowKey, mine), {{kSpaceRowKey, Agreed(mine, mine)}}, false).send.size() == 1, "a drag on any computer is sent");
  Check(PlanLooks(g_crypto, {{kSpaceRowKey, mine}}, Vault(kSpaceRowKey, theirs), {{kSpaceRowKey, Agreed(mine, mine)}}, true).take.size() == 1, "and followed by the others");
  const std::vector<LookCommand> commands = LookCommands({{kSpaceRowKey, mine}});
  Check(commands.size() == 1 && commands[0].keys == std::vector<std::string>{kSpaceRowKey}, "one command");
}

void Writing() {
  g_section = "writing";
  std::vector<LookItem> many;
  for (int i = 0; i < 150; ++i) many.push_back({LookKey(g_crypto, kSpace + std::to_string(i)), kBlue});
  const std::vector<LookCommand> commands = LookCommands(many);
  Check(commands.size() == 3, "150 looks are three commands");
  size_t ops = 0;
  for (const LookCommand& command : commands) {
    const Json args = ParseJson(command.args);
    const Json* list = args.Get("command")->Get("ops");
    Check(LookOpsAllowed(*list) && list->items().size() == command.keys.size(), "each passes the guard, and names its keys");
    ops += command.keys.size();
  }
  Check(ops == 150, "all of them");
  Check(LookValueText(R"({"v":1,"b":2,"a":"x"})") == R"({"a":"x","b":2,"v":1})", "a value in canonical form");
  for (const char* bad : {"", "[]", R"({"v":1,"n":0.5})", R"({"v":1,"a b":1})", R"({"n":1})"}) Check(LookValueText(bad).empty(), bad);
  Check(LookCommands({{"hub.mac", kBlue}, {LookKey(g_crypto, kSpace), "nonsense"}}).empty(), "nothing that is not a look record");
}

}  // namespace

int main() {
  Keys();
  Reading();
  Guard();
  FirstContact();
  Afterwards();
  Layout();
  SpaceRow();
  Writing();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
