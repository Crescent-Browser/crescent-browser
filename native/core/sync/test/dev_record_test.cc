// Copyright 2026 Crescent Authors. MIT License.
// Computer records (dev_record.h, SPEC 6.13; docs/plans/v0.2/sync-phase-1.md section 3.4): the exact shape, every way a row can be wrong, what a reader makes of rows, which commands a
// joined computer may send for them, the rule that decides when a computer writes, and the answer of the `configRecords` action. Pure: no crypto, no files.
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/dev_record.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

using namespace crescent::sync;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Section(const std::string& name) { g_section = name; }
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}

// Device ids are 22 characters of the base64url alphabet (SPEC 2.3).
const std::string kSelf = "AAAAAAAAAAAAAAAAAAAAAA";
const std::string kOther = "BBBBBBBBBBBBBBBBBBBBBB";
const std::string kThird = "C-_CCCCCCCCCCCCCCCCCCC";

DevRecord Record(std::vector<std::string> on = {"themes"}, const std::string& name = "Mac mini") {
  DevRecord record;
  record.os = "macos";
  record.name = name;
  record.cfg = 1;
  record.on = std::move(on);
  return record;
}
Json Value(const DevRecord& record) { return DevRecordValue(record); }
// A value that is exactly the live shape, for the tests to damage one member at a time.
Json Good() { return Value(Record()); }
Json Without(Json value, const char* key) {
  value.Erase(key);
  return value;
}
Json With(Json value, const char* key, Json member) {
  value.Set(key, std::move(member));
  return value;
}
Json Strings(const std::vector<std::string>& names) {
  Json list = Json::MakeArray();
  for (const std::string& name : names) list.Push(name);
  return list;
}
bool IsLive(const Json& value) { return ReadDevRecord(value).kind == DevRead::Kind::kLive; }
bool IsBroken(const Json& value) { return ReadDevRecord(value).kind == DevRead::Kind::kBroken; }

Json PutOpFor(const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("value", std::move(value));
  op.Set("scope", "all");
  return op;
}
Json Ops(std::vector<Json> ops) {
  Json list = Json::MakeArray();
  for (Json& op : ops) list.Push(std::move(op));
  return list;
}

void Shape() {
  Section("the test's own device ids");
  Check(kSelf.size() == 22 && kOther.size() == 22 && kThird.size() == 22, "the three ids are 22 characters");
  Section("the exact shape");
  Check(CanonicalJson(Good()) == R"({"cfg":1,"name":"Mac mini","on":["themes"],"os":"macos","v":1})", "the value, canonical: " + CanonicalJson(Good()));
  Check(CanonicalJson(Value(Record({}))) == R"({"cfg":1,"name":"Mac mini","on":[],"os":"macos","v":1})", "a computer with every switch off says so");
  Check(CanonicalJson(Value(Record({"mods", "scripts", "themes"}))) == R"({"cfg":1,"name":"Mac mini","on":["mods","scripts","themes"],"os":"macos","v":1})", "three switches, sorted");
  Check(CanonicalJson(Value(Record())).size() < 200, "under 200 bytes a row");
  {
    // The largest a row can be: eight switches of sixteen letters and a name of 64 bytes. It still fits a settings value (SPEC 6.4: 4096 bytes).
    std::vector<std::string> on;
    for (char c = 'a'; c < 'a' + 8; ++c) on.push_back(std::string(16, c));
    Check(CanonicalJson(Value(Record(on, std::string(64, 'n')))).size() < 4096, "the largest row fits a settings value");
  }
  for (const char* os : {"macos", "linux", "windows"}) {
    DevRecord record = Record();
    record.os = os;
    Check(IsLive(Value(record)), std::string("os ") + os);
  }
  const DevRead read = ReadDevRecord(Good());
  Check(read.kind == DevRead::Kind::kLive && read.record == Record(), "a good row reads back as the record");

  Section("keys");
  Check(DevRecordKey(kSelf) == "dev.AAAAAAAAAAAAAAAAAAAAAA" && DevRecordKey(kSelf).size() == 26, "dev.<device id> is 26 characters");
  Check(DevRecordKey("short").empty() && DevRecordKey(kSelf + "A").empty() && DevRecordKey("").empty(), "no key for what is not a device id");
  Check(ParseDevKey("dev." + kSelf) == kSelf && ParseDevKey("dev." + kThird) == kThird, "a key reads back as its device");
  const std::vector<std::string> not_keys = {"dev.", "dev." + kSelf.substr(1), "dev." + kSelf + "A", "dev." + kSelf + ":0", "Dev." + kSelf, "dev" + kSelf, "dev:" + kSelf,
                                             "devices." + kSelf, "theme." + kSelf, std::string("dev.AAAAAAAAAAAAAAAAAAAAA!"), std::string("dev.AAAAAAAAAAAAAAAAAAAA.A"), kSelf};
  for (const std::string& key : not_keys) {
    Check(!ParseDevKey(key).has_value(), "not a key: " + key);
  }
  Check(!DevIdOk("AAAAAAAAAAAAAAAAAAAAA+") && !DevIdOk("AAAAAAAAAAAAAAAAAAAAA=") && DevIdOk("AAAAAAAAAA-AAAAAAA_AAA"), "the base64url alphabet only");
}

void WrongRows() {
  Section("every wrong member, type, length and extra member");
  for (const char* key : {"os", "name", "cfg", "on"}) Check(IsBroken(Without(Good(), key)), std::string("no ") + key);
  Check(IsBroken(With(Good(), "by", "someone")), "an extra member");
  Check(IsBroken(With(Good(), "code", 1)), "an extra member (the sync design's old `code`)");
  Check(IsBroken(With(Good(), "os", 1)), "os a number");
  Check(IsBroken(With(Good(), "os", "freebsd")), "an os that is not known");
  Check(IsBroken(With(Good(), "os", "macOS")), "os in another case");
  Check(IsBroken(With(Good(), "os", "")), "an empty os");
  Check(IsBroken(With(Good(), "name", 1)), "name a number");
  Check(IsBroken(With(Good(), "name", "")), "an empty name");
  Check(IsLive(With(Good(), "name", std::string(64, 'n'))), "a name of 64 bytes");
  Check(IsBroken(With(Good(), "name", std::string(65, 'n'))), "a name of 65 bytes");
  {
    std::string wide;
    for (int i = 0; i < 21; ++i) wide += "\xe2\x82\xac";  // 21 euro signs: 63 bytes
    Check(IsLive(With(Good(), "name", wide)), "a name of 63 bytes of UTF-8");
    Check(IsLive(With(Good(), "name", wide + "n")), "a name of exactly 64 bytes of UTF-8");
    Check(IsBroken(With(Good(), "name", wide + "\xe2\x82\xac")), "a name of 66 bytes of UTF-8 (counted in bytes, not characters)");
  }
  Check(IsLive(With(Good(), "name", "Sam’s MacBook Pro")), "a name with UTF-8 in it");
  Check(IsBroken(With(Good(), "name", std::string("a\0b", 3))), "a NUL byte in the name");
  Check(IsBroken(With(Good(), "name", "a\nb")), "a newline in the name");
  Check(IsBroken(With(Good(), "name", "a\tb")), "a tab in the name");
  Check(IsBroken(With(Good(), "name", "a\x7f" "b")), "DEL in the name");
  Check(IsBroken(With(Good(), "name", "a\xff" "b")), "a name that is not UTF-8");
  Check(IsBroken(With(Good(), "name", "a\xc0\x80")), "an overlong encoding in the name");
  Check(IsBroken(With(Good(), "cfg", "1")), "cfg a string");
  Check(IsBroken(With(Good(), "cfg", true)), "cfg a boolean");
  Check(IsBroken(With(Good(), "cfg", Json())), "cfg null");
  Check(IsBroken(With(Good(), "cfg", 0)), "cfg 0");
  Check(IsBroken(With(Good(), "cfg", -1)), "cfg -1");
  Check(IsLive(With(Good(), "cfg", 999)), "cfg 999");
  Check(IsBroken(With(Good(), "cfg", 1000)), "cfg 1000");
  Check(IsLive(With(Good(), "cfg", 2)), "a later config level is still a row of this version");
  Check(IsBroken(With(Good(), "on", "themes")), "on a string");
  Check(IsBroken(With(Good(), "on", Json::MakeObject())), "on an object");
  Check(IsBroken(With(Good(), "on", Json())), "on null");
  Json numbers = Json::MakeArray();
  numbers.Push(1);
  Check(IsBroken(With(Good(), "on", numbers)), "a switch that is a number");
  Check(IsLive(With(Good(), "on", Strings({}))), "no switch on");
  Check(IsLive(With(Good(), "on", Strings({"mods", "themes"}))), "names this build does not know are kept");
  Check(IsBroken(With(Good(), "on", Strings({"themes", "mods"}))), "not sorted");
  Check(IsBroken(With(Good(), "on", Strings({"themes", "themes"}))), "a name twice");
  Check(IsBroken(With(Good(), "on", Strings({""}))), "an empty switch name");
  Check(IsBroken(With(Good(), "on", Strings({"Themes"}))), "a switch name in upper case");
  Check(IsBroken(With(Good(), "on", Strings({"theme1"}))), "a digit in a switch name");
  Check(IsBroken(With(Good(), "on", Strings({"my-themes"}))), "a hyphen in a switch name");
  Check(IsLive(With(Good(), "on", Strings({std::string(16, 'a')}))), "a switch name of 16 letters");
  Check(IsBroken(With(Good(), "on", Strings({std::string(17, 'a')}))), "a switch name of 17 letters");
  {
    std::vector<std::string> eight, nine;
    for (char c = 'a'; c < 'a' + 9; ++c) nine.push_back(std::string(1, c));
    eight.assign(nine.begin(), nine.begin() + 8);
    Check(IsLive(With(Good(), "on", Strings(eight))), "eight switches");
    Check(IsBroken(With(Good(), "on", Strings(nine))), "nine switches");
  }
  for (const Json& value : {Json(), Json("v1"), Json(1), Json(true), Json::MakeArray(), Json::MakeObject()}) Check(IsBroken(value), "not an object: " + CanonicalJson(value));

  Section("a later format");
  Check(ReadDevRecord(With(Good(), "v", 2)).kind == DevRead::Kind::kUnknownVersion, "an integer v above 1 is a later format");
  Check(ReadDevRecord(With(Good(), "v", 0)).kind == DevRead::Kind::kUnknownVersion, "so is any integer other than 1");
  Check(ReadDevRecord(With(Good(), "v", -1)).kind == DevRead::Kind::kUnknownVersion, "(a negative one too)");
  Json later = Json::MakeObject();
  later.Set("v", 2);
  later.Set("images", Strings({"abc"}));
  Check(ReadDevRecord(later).kind == DevRead::Kind::kUnknownVersion, "a later format may have any members");
  Check(IsBroken(With(Good(), "v", "1")), "v a string is not a version");
  Check(IsBroken(With(Good(), "v", true)), "v a boolean is not a version");
  Check(IsBroken(Without(Good(), "v")), "no version");

  Section("a record that cannot travel");
  DevRecord bad = Record();
  bad.os = "beos";
  Check(DevRecordProblem(bad) == "BAD_OS", "os");
  bad = Record({"themes"}, "");
  Check(DevRecordProblem(bad) == "BAD_NAME", "name");
  bad = Record();
  bad.cfg = 0;
  Check(DevRecordProblem(bad) == "BAD_CFG", "cfg");
  bad = Record({"b", "a"});
  Check(DevRecordProblem(bad) == "BAD_SWITCHES", "switches");
  Check(DevRecordProblem(Record()).empty(), "a good one");
  bool threw = false;
  try {
    DevRecordValue(bad);
  } catch (const ProtocolError& error) {
    threw = error.code() == "BAD_RECORD";
  }
  Check(threw, "the value of a record that cannot travel throws BAD_RECORD");
}

void Command() {
  Section("the command");
  const Json args = DevPutCommand(kSelf, Record());
  Check(CanonicalJson(args) ==
            R"({"command":{"actor":{"name":"config-sync","type":"user"},"ops":[{"collection":"settings","key":"dev.AAAAAAAAAAAAAAAAAAAAAA","op":"collection.put","scope":"all","value":{"cfg":1,"name":"Mac mini","on":["themes"],"os":"macos","v":1}}]}})",
        "the arguments of the command action: " + CanonicalJson(args));
  const Json* command = args.Get("command");
  Check(command && RequiredReaderVersion(*command) == 2, "a computer record never raises minReaderVersion");
  Check(command && ValidateAuthoredOps(*command), "the reducer takes the op as a well formed one");
  Check(DevOpsAllowed(*command->Get("ops"), kSelf), "a joined computer may send it");
  bool threw = false;
  try {
    DevPutCommand("short", Record());
  } catch (const ProtocolError& error) {
    threw = error.code() == "BAD_RECORD";
  }
  Check(threw, "no command for a device that is no device id");
  threw = false;
  try {
    DevPutCommand(kSelf, Record({"b", "a"}));
  } catch (const ProtocolError& error) {
    threw = error.code() == "BAD_RECORD";
  }
  Check(threw, "no command for a record that cannot travel");
  std::string text = "kept";
  Check(DevPutArguments(kSelf, Record(), &text) && text == CanonicalJson(args), "the arguments as text are the same, without a throw");
  text = "kept";
  Check(!DevPutArguments("short", Record(), &text) && text == "kept", "no text for a device that is no device id, and the output is left alone");
  Check(!DevPutArguments(kSelf, Record({"b", "a"}), &text) && text == "kept", "no text for a record that cannot travel, and the output is left alone");
}

void JoinedComputer() {
  Section("what a joined computer may send");
  const std::string key = "dev." + kSelf;
  Check(DevOpsAllowed(Ops({PutOpFor(key, Good())}), kSelf), "its own row");
  Check(DevOpsAllowed(Ops({PutOpFor(key, Value(Record({})))}), kSelf), "its own row, every switch off");
  Check(!DevOpsAllowed(Ops({PutOpFor("dev." + kOther, Good())}), kSelf), "another device's row");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Good())}), kOther), "the same row, when another device is asking");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Good())}), ""), "no self");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Good())}), "short"), "a self that is no device id");
  Check(!DevOpsAllowed(Json::MakeArray(), kSelf), "no ops");
  Check(!DevOpsAllowed(Json(), kSelf), "no array");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Good()), PutOpFor(key, Good())}), kSelf), "two ops, even the same");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Good()), PutOpFor("dev." + kOther, Good())}), kSelf), "its own row beside another's");
  {
    Json del = Json::MakeObject();
    del.Set("op", "collection.delete");
    del.Set("collection", "settings");
    del.Set("key", key);
    Check(!DevOpsAllowed(Ops({del}), kSelf), "a delete");
  }
  {
    Json theme = PutOpFor("theme.harbor", Json());
    theme.Set("value", Good());
    Check(!DevOpsAllowed(Ops({PutOpFor(key, Good()), theme}), kSelf), "mixed with a theme op");
    Check(!DevOpsAllowed(Ops({theme}), kSelf), "a theme op alone");
  }
  {
    Json node = Json::MakeObject();
    node.Set("op", "node.trash");
    node.Set("id", "x");
    Check(!DevOpsAllowed(Ops({PutOpFor(key, Good()), node}), kSelf), "mixed with a node op");
    Check(!DevOpsAllowed(Ops({node}), kSelf), "a node op alone");
  }
  {
    Json op = PutOpFor(key, Good());
    op.Set("scope", "phones");
    Check(!DevOpsAllowed(Ops({op}), kSelf), "the phones scope");
    op.Set("scope", "everyone");
    Check(!DevOpsAllowed(Ops({op}), kSelf), "another scope");
    op.Erase("scope");
    Check(!DevOpsAllowed(Ops({op}), kSelf), "no scope");
    op = PutOpFor(key, Good());
    op.Set("at", 1);
    Check(!DevOpsAllowed(Ops({op}), kSelf), "an extra member on the op");
    op = PutOpFor(key, Good());
    op.Set("collection", "devices");
    Check(!DevOpsAllowed(Ops({op}), kSelf), "another collection");
    op.Set("collection", "extensions");
    Check(!DevOpsAllowed(Ops({op}), kSelf), "another collection (extensions)");
  }
  Check(!DevOpsAllowed(Ops({PutOpFor(key + ":0", Good())}), kSelf), "a part row of its key");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, With(Good(), "by", "me"))}), kSelf), "a value with an extra member");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, With(Good(), "v", 2))}), kSelf), "a value of a later format is never sent");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, With(Good(), "os", "beos"))}), kSelf), "a value that is not live");
  Check(!DevOpsAllowed(Ops({PutOpFor(key, Json("AAAA"))}), kSelf), "a value that is a string");
  Check(!DevOpsAllowed(Ops({Json("collection.put")}), kSelf), "an op that is not an object");
}

void Wanted() {
  Section("when to write");
  const DevIdentity self{"macos", "Mac mini"};
  const auto in = [](const DevRecord& record) { return std::optional<DevRead>(DevRead{DevRead::Kind::kLive, record, {}, {}}); };
  const std::optional<DevRead> none;
  const std::optional<DevRead> broken = DevRead{DevRead::Kind::kBroken, {}, {}, {}};
  const std::optional<DevRead> later = DevRead{DevRead::Kind::kUnknownVersion, {}, {}, {}};

  Check(!WantedDevRecord(self, {}, none).has_value(), "never on, no row: writes nothing");
  Check(!WantedDevRecord(self, {}, broken).has_value(), "never on, a broken row: writes nothing");
  Check(!WantedDevRecord(self, {}, later).has_value(), "never on, a later row: writes nothing");
  Check(WantedDevRecord(self, {"themes"}, none) == Record(), "a switch on, no row: writes the record");
  Check(WantedDevRecord(self, {"themes"}, broken) == Record(), "a switch on, a broken row: writes the record over it");
  Check(!WantedDevRecord(self, {"themes"}, later).has_value(), "a switch on, a row of a later format: never overwritten");
  Check(!WantedDevRecord(self, {"themes"}, in(Record())).has_value(), "a switch on and the vault has exactly this: not written twice");
  Check(WantedDevRecord(self, {"themes"}, in(Record({}))) == Record(), "the vault says every switch is off, one is on: written");
  Check(WantedDevRecord(self, {}, in(Record())) == Record({}), "on, then off: corrected to \"on\":[]");
  Check(!WantedDevRecord(self, {}, in(Record({}))).has_value(), "off, and the row already says so: not written twice");
  Check(WantedDevRecord(self, {"mods", "themes"}, in(Record())) == Record({"mods", "themes"}), "a second switch: the names are sorted");
  Check(WantedDevRecord(self, {"themes"}, in(Record({"mods", "themes"}))) == Record(), "a switch off, another on: corrected");
  {
    DevRecord named = Record();
    named.name = "Old name";
    Check(WantedDevRecord(self, {"themes"}, in(named)) == Record(), "a changed name is written");
    DevRecord os = Record();
    os.os = "linux";
    Check(WantedDevRecord(self, {"themes"}, in(os)) == Record(), "a changed os is written");
    DevRecord level = Record();
    level.cfg = 2;
    Check(WantedDevRecord(self, {"themes"}, in(level)) == Record(), "this build speaks level 1 and says so");
  }
  Check(!WantedDevRecord(DevIdentity{"macos", ""}, {"themes"}, none).has_value(), "no name: nothing can be sent");
  Check(!WantedDevRecord(DevIdentity{"beos", "Mac mini"}, {"themes"}, none).has_value(), "no known os: nothing can be sent");
  Check(!WantedDevRecord(self, {"Themes"}, none).has_value(), "a switch whose name cannot travel: nothing is sent");
  {
    std::set<std::string> nine;
    for (char c = 'a'; c < 'a' + 9; ++c) nine.insert(std::string(1, c));
    Check(!WantedDevRecord(self, nine, none).has_value(), "nine switches: nothing is sent");
  }
  {
    // What was wanted is a record that DevOpsAllowed lets a joined computer send.
    const std::optional<DevRecord> wanted = WantedDevRecord(self, {"themes"}, none);
    const Json args = DevPutCommand(kSelf, *wanted);
    Check(DevOpsAllowed(*args.Get("command")->Get("ops"), kSelf), "the wanted record is one a joined computer may send");
  }
}

State Applied(const std::vector<Json>& commands) {
  State state;
  int64_t seq = 0;
  for (Json command : commands) {
    command.Set("v", 2);
    command.Set("id", "c" + std::to_string(++seq));
    command.Set("cause", "c" + std::to_string(seq));
    ApplyContext context;
    context.seq = seq;
    context.device = kSelf;
    ApplyCommand(&state, command, context);
  }
  return state;
}
Json CommandOf(const Json& args) { return *args.Get("command"); }

void Answer() {
  Section("the configRecords answer");
  Json broken_command = Json::MakeObject();
  {
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    actor.Set("name", "config-sync");
    broken_command.Set("actor", actor);
    broken_command.Set("ops", Ops({PutOpFor("dev." + kThird, With(Good(), "os", "beos")), PutOpFor("dev." + kSelf + ":0", Good()), PutOpFor("theme.harbor", Good()),
                                   PutOpFor("hub.mac", Good())}));
  }
  Json later_command = CommandOf(DevPutCommand(kOther, Record()));
  later_command.Set("ops", Ops({PutOpFor("dev." + kOther, With(Good(), "v", 2))}));
  const State confirmed = Applied({CommandOf(DevPutCommand(kSelf, Record())), later_command, broken_command});

  const std::string text = CanonicalJson(DevRecordsAnswer(confirmed, {}));
  DevRecords read;
  Check(ReadDevRecords(text, &read), "the answer reads");
  Check(read.by_device.size() == 3, "three devices have a row of exactly the form dev.<device>: " + std::to_string(read.by_device.size()));
  Check(read.by_device.count(kSelf) && read.by_device[kSelf].kind == DevRead::Kind::kLive && read.by_device[kSelf].record == Record(), "its own row, live");
  Check(read.by_device.count(kOther) && read.by_device[kOther].kind == DevRead::Kind::kUnknownVersion, "a later row is kept as it is");
  Check(read.by_device.count(kThird) && read.by_device[kThird].kind == DevRead::Kind::kBroken, "a broken row is read as broken");
  Check(text.find("theme.harbor") == std::string::npos && text.find("hub.mac") == std::string::npos, "only the rows that start dev.");
  Check(read.queued.empty() && read.state_bytes == confirmed.bytes && read.state_budget == kStateBudget, "nothing waits; the state's size is the confirmed one");

  Section("this computer's waiting commands count");
  // A waiting command is a whole command, as the core queues it (v, id, cause).
  const auto whole = [](Json command, const char* id) {
    command.Set("v", 2);
    command.Set("id", id);
    command.Set("cause", id);
    return command;
  };
  std::vector<Replica::Pending> waiting;
  waiting.push_back({whole(CommandOf(DevPutCommand(kSelf, Record({}))), "w1"), 0});
  waiting.push_back({whole(CommandOf(DevPutCommand(kThird, Record({"mods"}))), "w2"), 0});
  const std::string with_waiting = CanonicalJson(DevRecordsAnswer(confirmed, waiting));
  DevRecords seen;
  Check(ReadDevRecords(with_waiting, &seen), "the answer with waiting commands reads");
  Check(seen.by_device[kSelf].kind == DevRead::Kind::kLive && seen.by_device[kSelf].record == Record({}), "a waiting command is applied over the confirmed row, as the view has it");
  Check(seen.by_device[kThird].kind == DevRead::Kind::kLive, "…also over a broken one");
  Check(seen.queued == (std::set<std::string>{kSelf, kThird}), "the devices that wait");
  Check(seen.state_bytes >= confirmed.bytes, "the size is never under the confirmed state's");

  Section("only active members are used");
  const std::set<std::string> members = {kSelf, kThird};
  const std::map<std::string, DevRecord> active = ActiveDevRecords(read, members);
  Check(active.size() == 1 && active.count(kSelf), "a live row of an active member; not a broken row, not a row of a later format, not a device that is not a member");
  Check(ActiveDevRecords(read, {}).empty(), "no members, no records");
  Check(ActiveDevRecords(read, {kOther}).empty(), "a member whose row is of a later format is not listed");
  Section("a row is used only when its scope is all");
  auto put_scoped = [](const std::string& device, const char* scope, bool with_scope) {
    Json op = PutOpFor("dev." + device, Good());
    if (!with_scope) op.Erase("scope");
    else op.Set("scope", scope);
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    actor.Set("name", "config-sync");
    Json command = Json::MakeObject();
    command.Set("actor", std::move(actor));
    command.Set("ops", Ops({std::move(op)}));
    return command;
  };
  auto one = [](const State& state, const std::string& device) {
    DevRecords records;
    Check(ReadDevRecords(CanonicalJson(DevRecordsAnswer(state, {})), &records), "the scoped answer reads");
    return records.by_device[device];
  };
  {
    const State state = Applied({put_scoped(kSelf, "all", true)});
    const DevRead got = one(state, kSelf);
    Check(got.kind == DevRead::Kind::kLive && got.scope == "all" && got.record == Record(), "scope all is the record");
    Check(ActiveDevRecords([&] {
            DevRecords records;
            Check(ReadDevRecords(CanonicalJson(DevRecordsAnswer(state, {})), &records), "read again");
            return records;
          }(),
          {kSelf})
              .count(kSelf) == 1,
          "and it is used");
  }
  {
    const State state = Applied({put_scoped(kSelf, "phones", true)});
    const DevRead got = one(state, kSelf);
    Check(got.kind == DevRead::Kind::kBroken && got.scope == "phones", "scope phones is not the record");
    DevRecords records;
    Check(ReadDevRecords(CanonicalJson(DevRecordsAnswer(state, {})), &records), "phones read");
    Check(ActiveDevRecords(records, {kSelf}).empty(), "and it is not used");
  }
  {
    const State state = Applied({put_scoped(kSelf, nullptr, false)});
    const DevRead got = one(state, kSelf);
    Check(got.kind == DevRead::Kind::kBroken && got.scope.empty(), "a missing scope is not the record");
    DevRecords records;
    Check(ReadDevRecords(CanonicalJson(DevRecordsAnswer(state, {})), &records), "missing scope read");
    Check(ActiveDevRecords(records, {kSelf}).empty(), "and it is not used");
  }
  Section("the added cost against the budget");
  {
    DevRecords room;
    room.state_budget = 1000;
    room.state_bytes = 0;
    Check(DevWriteFits(room, kSelf, Record()), "an empty state has room for the row");
    room.state_bytes = room.state_budget;
    Check(!DevWriteFits(room, kSelf, Record()), "a full state has no room for a new row");
    DevRead held;
    held.kind = DevRead::Kind::kLive;
    held.scope = "all";
    held.record = Record();
    held.value = DevRecordValue(Record());
    room.by_device[kSelf] = held;
    Check(DevWriteFits(room, kSelf, Record()), "replacing a row with the same bytes adds nothing, so a full state still allows it");
    DevRecord longer = Record();
    longer.name = std::string(64, 'n');
    Check(!DevWriteFits(room, kSelf, longer), "a larger row does not fit in a full state");
    const std::string key = DevRecordKey(kSelf);
    const int64_t held_cost = DevRowBytes(key, held.value, "all");
    const DevRecord off = Record({});
    const int64_t off_cost = DevRowBytes(key, DevRecordValue(off), "all");
    Check(off_cost < held_cost, "\"on\":[] costs less than a row with a switch on");
    room.state_bytes = room.state_budget + 1024;  // over the budget, inside the slack SPEC 6.8 allows
    Check(DevWriteFits(room, kSelf, off), "a shrinking \"on\":[] correction is written when the state is over its budget");
    Check(!DevWriteFits(room, kSelf, longer), "a larger row is still refused when the state is over its budget");
    DevRead null_value;
    null_value.scope = "all";
    null_value.value = Json();
    room.by_device[kSelf] = null_value;
    const int64_t null_cost = DevRowBytes(key, Json(), "all");
    const int64_t live_cost = DevRowBytes(key, DevRecordValue(Record()), "all");
    Check(live_cost > null_cost && null_cost > 0, "a null value has a real cost, and a live row costs more");
    room.state_budget = 1000;
    room.state_bytes = room.state_budget - (live_cost - null_cost);
    Check(DevWriteFits(room, kSelf, Record()), "a null value is counted, so a replacement that fits the growth is allowed");
    room.state_bytes += 1;
    Check(!DevWriteFits(room, kSelf, Record()), "one byte past that growth is not");
  }
  {
    DevRecords stranger;
    stranger.by_device[kOther] = DevRead{DevRead::Kind::kLive, Record(), {}, {}};
    Check(ActiveDevRecords(stranger, {kSelf}).empty(), "a row of a revoked device (not among the members) is ignored");
  }

  Section("an answer that is not one");
  DevRecords none;
  for (const std::string& text_in : {std::string(), std::string("not json"), std::string("{}"), std::string(R"({"ok":false})"), std::string(R"({"ok":true})"),
                                     std::string(R"({"ok":true,"records":[],"queued":[],"stateBytes":1,"stateBudget":2})"),
                                     std::string(R"({"ok":true,"records":{},"queued":{},"stateBytes":1,"stateBudget":2})"),
                                     std::string(R"({"ok":true,"records":{},"queued":[],"stateBytes":"1","stateBudget":2})")}) {
    Check(!ReadDevRecords(text_in, &none) && none.by_device.empty(), "refused: " + text_in);
  }
  Check(ReadDevRecords(R"({"ok":true,"records":{},"queued":[],"stateBytes":0,"stateBudget":16777216})", &none) && none.by_device.empty(), "no rows is an answer");
}

void Status() {
  Section("what a status answer says");
  DevStatus status;
  const std::string good = R"({"ok":true,"device":"AAAAAAAAAAAAAAAAAAAAAA","vault":"v1","core":{"pending":0},"members":[{"device":"AAAAAAAAAAAAAAAAAAAAAA","role":"founder"},{"device":"BBBBBBBBBBBBBBBBBBBBBB","role":"member"}]})";
  Check(ReadDevStatus(good, &status) && status.device == kSelf && status.vault == "v1" && status.members == (std::set<std::string>{kSelf, kOther}) && !status.waiting, "device, vault and members");
  Check(ReadDevStatus(R"({"ok":true,"device":"d","vault":"v","core":{"pending":2},"members":[]})", &status) && status.waiting && status.members.empty(), "commands that wait");
  Check(ReadDevStatus(R"({"ok":true,"device":"d","vault":"v","members":[]})", &status) && !status.waiting, "no core: nothing waits as far as the answer says");
  for (const std::string& text : {std::string(), std::string("x"), std::string(R"({"ok":false,"error":"NOT_READY"})"), std::string(R"({"ok":true,"vault":"v","members":[]})"),
                                  std::string(R"({"ok":true,"device":"d","members":[]})"), std::string(R"({"ok":true,"device":"d","vault":"v"})")}) {
    Check(!ReadDevStatus(text, &status) && status.device.empty(), "refused: " + text);
  }
}

}  // namespace

int main() {
  Shape();
  WrongRows();
  Command();
  JoinedComputer();
  Wanted();
  Answer();
  Status();
  if (g_failures) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return 0;
}
