// Copyright 2026 Crescent Authors. MIT License.
// Entry sync, the pure half (entry_sync.h; docs/plans/v0.2/entry-sync.md):
//  1. rows: the keys, the two shapes to the byte, the sizes, and the one command the guard lets through;
//  2. the plan: every combination of what is here, in the vault and in the base, what becomes of a command and of an answer, and the kind that asks first;
//  3. the notes: to the byte, and every damaged form of them;
//  4. the settling of a write that was cut short;
//  5. a seeded simulation: two or three computers, one of an older build, a Hub that is away, refuses or drops, commands that wait and cross, crashes at every step, and people who
//     edit, put back, remove and answer. A referee that knows the truth (what each file and row really had in common) checks each write and each command;
//  6. the same simulation over the real thing (entry_net.h): `entryRecords` and `entryCommand` of joined computers and of the Hub's own, a real Hub, real stores that are closed and opened,
//     requests that are lost before and after the Hub saw them, a compaction, an older build in between, and an older computer that writes rows. The model of the transport is not used then:
//     it runs beside, told of each request that really arrived, and everything the replica says must be what it says.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "native/core/config/settings_map.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/test/entry_net.h"

using namespace crescent::sync;
using crescent::sync::entry_test::Net;
using crescent::sync::providers::OpenSslCrypto;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 40) std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
}

using Action = EntryStep::Action;
using Question = EntryStep::Question;
using Kind = EntryRecord::Kind;

const OpenSslCrypto& Provider() {
  static const OpenSslCrypto* const provider = new OpenSslCrypto();
  return *provider;
}
std::string Hash(const std::string& value) { return EntryVersion(Crypto(Provider().table()), value); }
Json Parse(const std::string& text) {
  ParseOptions options;
  options.strict_keys = false;
  return ParseJson(text, options);
}
EntryRecord Read(const std::string& key, const std::string& row, const std::string& scope = "all") { return ReadEntryRow(Crypto(Provider().table()), key, Parse(row), scope); }

// ============================================================================
// 1. Rows
// ============================================================================

void TestRows() {
  g_section = "rows";
  for (const char* good : {"cfg.set.appearance.tab_size", "cfg.set.peek.dim", "cfg.rule.figma", "cfg.rule.0-a_b", "cfg.menu.tab.my_entry", "cfg.panel.notes", "cfg.widget.clock", "cfg.mode.focus"}) {
    const std::optional<EntryKey> key = ParseEntryKey(good);
    Check(key && FormatEntryKey(*key) == good, std::string("a key: ") + good);
  }
  for (const char* bad : {"", "cfg.", "cfg.set", "cfg.set.", "cfg.set.tab_size", "cfg.set.appearance.mode", "cfg.set.appearance.tab_size.x", "cfg.set.scripts.control", "cfg.set.sync.themes",
                          "cfg.set.search.suggestions", "cfg.rule.", "cfg.rule.Figma", "cfg.rule.a.b", "cfg.rule.a:0", "cfg.menu.a-b", "cfg.menu.a.b.c.d.e", "cfg.mode.off", "cfg.other.a", "dev.x",
                          "cfgx.rule.a", " cfg.rule.a"}) {
    Check(!ParseEntryKey(bad), std::string("no key: ") + bad);
  }
  const std::string longest(48, 'x');
  Check(ParseEntryKey("cfg.widget." + longest) && KeyAllowed("cfg.widget." + longest), "the longest id fits in a key");
  Check(!ParseEntryKey("cfg.widget." + longest + "x"), "a longer one is none");
  Check(SyncedSettings().size() == 9, "nine settings sync");
  for (const std::string& path : SyncedSettings()) {
    const size_t dot = path.find('.');
    Check(crescent::config::FindSetting(path.substr(0, dot), path.substr(dot + 1)) != nullptr, path + " is a setting");
  }

  const std::string rule = R"({"site":"figma.com","space":"Design"})";
  Check(Hash("\"compact\"") == "886faf3fbc9f853264de745e42584714338cc21178976b45aa9c67f19d42c2c1", "a version is the SHA-256 of the canonical text");
  Check(CanonicalJson(*EntryRow("\"compact\"")) == R"({"v":1,"value":"compact"})", "the live row of a setting, to the byte");
  Check(CanonicalJson(*EntryRow(rule)) == R"({"v":1,"value":{"site":"figma.com","space":"Design"}})", "of a rule");
  const std::string h = Hash(rule);
  Check(CanonicalJson(*EntryDeletionRow(h)) == R"({"deleted":true,"hash":")" + h + R"(","v":1})", "a deletion, to the byte");
  Check(!EntryDeletionRow("") && !EntryDeletionRow(kEntryDeleted) && !EntryDeletionRow(h.substr(1)), "a deletion names a version");
  for (const char* bad : {"", "{", "1.5", "null", R"({"a":null})", R"([null])", R"({"b":1,"a":2})", " 1", R"({"a":1,"a":2})"}) Check(!EntryRow(bad), std::string("no value: ") + bad);

  EntryRecord live = Read("cfg.rule.figma", R"({"value":{"space":"Design","site":"figma.com"},"v":1})");
  Check(live.kind == Kind::kLive && live.value == rule && live.version == h, "a live row is read, in canonical form");
  Check(live.bytes == static_cast<int64_t>(std::string("cfg.rule.figma").size() + std::string(R"({"v":1,"value":{"site":"figma.com","space":"Design"}})").size() + 3 + 32), "and its size");
  EntryRecord gone = Read("cfg.rule.figma", R"({"v":1,"deleted":true,"hash":")" + h + "\"}");
  Check(gone.kind == Kind::kDeleted && gone.version == kEntryDeleted && gone.value.empty(), "a deletion is read");
  Check(gone.bytes > 130 && gone.bytes < 180, "a deletion counts about 160 bytes");
  for (const std::string& bad : {std::string(R"({"v":2,"value":{"a":1}})"), std::string(R"({"v":"1","value":{"a":1}})"), std::string(R"({"value":{"a":1}})"), std::string(R"({"v":1})"),
                                 std::string(R"({"v":1,"value":{"a":1},"x":1})"), std::string(R"({"v":1,"value":3})"), std::string(R"({"v":1,"value":{"a":null}})"), std::string("3"),
                                 std::string(R"({"v":1,"deleted":false,"hash":")") + h + "\"}", std::string(R"({"v":1,"deleted":true})"), std::string(R"({"v":1,"deleted":true,"hash":"ab"})"),
                                 std::string(R"({"v":1,"deleted":true,"value":{"a":1},"hash":")") + h + "\"}"}) {
    const EntryRecord record = Read("cfg.rule.figma", bad);
    Check(record.kind == Kind::kUnsupported && record.version.empty() && record.bytes > 0, "not one of the shapes: " + bad);
  }
  Check(Read("cfg.rule.figma", R"({"v":1,"value":{"a":1}})", "phones").kind == Kind::kUnsupported, "another scope");
  Check(Read("cfg.set.peek.dim", R"({"v":1,"value":{"a":1}})").kind == Kind::kUnsupported, "a setting is one plain value");
  Check(Read("cfg.set.peek.dim", R"({"v":1,"value":["a"]})").kind == Kind::kUnsupported, "and no list");

  auto ops = [](const std::string& key, const std::string& row) {
    return *EntryCommand(key, Parse(row)).Get("ops");
  };
  const std::string put = R"({"v":1,"value":{"a":1}})";
  Check(CanonicalJson(EntryCommand("cfg.rule.a", Parse(put))) ==
            R"({"actor":{"name":"entry-sync","type":"user"},"ops":[{"collection":"settings","key":"cfg.rule.a","op":"collection.put","scope":"all","value":{"v":1,"value":{"a":1}}}]})",
        "the command, to the byte");
  const Json good = ops("cfg.rule.a", put);
  Check(EntryOpsAllowed(good), "one put is allowed");
  Check(EntryOpsAllowed(ops("cfg.rule.a", CanonicalJson(*EntryDeletionRow(h)))), "a deletion too");
  Check(EntryOpsAllowed(ops("cfg.set.sidebar.side", R"({"v":1,"value":"left"})")), "and a setting");
  Check(!EntryOpsAllowed(Json::MakeArray()) && !EntryOpsAllowed(Json()) && !EntryOpsAllowed(good.items().front()), "no op, no list");
  Json two = good;
  two.Push(ops("cfg.rule.b", put).items().front());
  Check(!EntryOpsAllowed(two), "two ops");
  auto changed = [&](const char* member, Json value) {
    Json copy = good;
    copy.items().front().Set(member, std::move(value));
    return copy;
  };
  Check(!EntryOpsAllowed(changed("op", "collection.delete")) && !EntryOpsAllowed(changed("op", "node.create")), "another op");
  Check(!EntryOpsAllowed(changed("collection", "routes")) && !EntryOpsAllowed(changed("scope", "phones")) && !EntryOpsAllowed(changed("extra", 1)), "another collection or scope, a member more");
  for (const char* key : {"theme.a", "look.a", "dev.a", "cfg.other.a", "cfg.set.scripts.control", "cfg.set.appearance.mode", "cfg.rule.A"}) {
    Check(!EntryOpsAllowed(changed("key", key)), std::string("the key ") + key);
  }
  // A widget can run a program: only a mod's line or a hidden one travels. (Which values, and which modes, is in vectors/entry-records.json.) Here such an entry has a reason of its own.
  for (const auto& [key, value, travels] : {std::tuple{"cfg.widget.a", R"({"hidden":true})", true}, std::tuple{"cfg.widget.a", R"({"exec":"date","hidden":true})", false},
                                            std::tuple{"cfg.mode.a", R"({"settings":{"peek":{"dim":"off"}}})", true}, std::tuple{"cfg.mode.a", R"({"settings":{"search":{"suggestions":true}}})", false},
                                            std::tuple{"cfg.panel.a", R"({"mod":"alex.notes"})", true}, std::tuple{"cfg.panel.a", R"({"mod":"alex.notes","open_at_start":false})", false}}) {
    EntryPlanInput input;
    input.usable = true;
    input.here[key] = EntryHere{value, {}};
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    Check(EntryOpsAllowed(ops(key, CanonicalJson(*EntryRow(value)))) == travels && steps.size() == 1 && steps.front().action == (travels ? EntryStep::Action::kSend : EntryStep::Action::kNone) &&
              steps.front().reason == (travels ? "" : kEntryStaysHere),
          std::string("what travels: ") + value);
  }
  Json no_scope = good;
  no_scope.items().front().Erase("scope");
  Check(!EntryOpsAllowed(no_scope), "no scope");
  Json deletion = Json::MakeArray();
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", "settings");
  op.Set("key", "cfg.rule.a");
  deletion.Push(op);
  Check(!EntryOpsAllowed(deletion), "a collection.delete");
  for (const char* row : {R"({"v":2,"value":{"a":1}})", R"({"v":1,"value":{"a":1},"x":1})", R"({"v":1,"value":1})", R"({"v":1})", "1"}) Check(!EntryOpsAllowed(ops("cfg.rule.a", row)), std::string("the row ") + row);

  // The size, wrapper included: `{"v":1,"value":{"a":".."}}` is 24 bytes around the text.
  auto sized = [](size_t bytes) { return R"({"a":")" + std::string(bytes - 24, 'x') + "\"}"; };
  Check(CanonicalJson(*EntryRow(sized(kMaxEntryRowBytes))).size() == kMaxEntryRowBytes && EntryOpsAllowed(ops("cfg.rule.a", CanonicalJson(*EntryRow(sized(kMaxEntryRowBytes))))), "4096 bytes fit");
  Check(!EntryOpsAllowed(ops("cfg.rule.a", CanonicalJson(*EntryRow(sized(kMaxEntryRowBytes + 1))))), "4097 do not");
  std::string deep = "1";
  for (int i = 0; i < 61; ++i) deep = "[" + deep + "]";
  Check(!EntryOpsAllowed(ops("cfg.rule.a", R"({"v":1,"value":{"a":)" + deep + "}}")), "nesting the reducer refuses");

  const Json small = Parse(put);
  const std::string key = "cfg.rule.a";
  const int64_t bytes = EntryRowBytes(key, small);
  const Json tomb = *EntryDeletionRow(h);
  Check(EntryFits({kMaxEntryVaultBytes - bytes, 0, kStateBudget}, 0, key, small) && !EntryFits({kMaxEntryVaultBytes - bytes + 1, 0, kStateBudget}, 0, key, small), "the cap, to the byte");
  Check(EntryFits({kMaxEntryVaultBytes, 0, kStateBudget}, bytes, key, small), "a row of the same size at the cap");
  Check(EntryFits({kMaxEntryVaultBytes + 5, 0, kStateBudget}, bytes, key, small) && !EntryFits({kMaxEntryVaultBytes + 5, 0, kStateBudget}, bytes - 1, key, small), "past the cap nothing may grow");
  Check(EntryFits({kMaxEntryVaultBytes + 5, 0, kStateBudget}, bytes, key, tomb), "but a deletion is");
  Check(!EntryFits({0, kStateBudget, kStateBudget}, 0, key, small) && !EntryFits({0, kStateBudget, kStateBudget}, bytes, key, tomb), "the state's budget holds for both");
  Check(EntryFits({0, kStateBudget + 9, kStateBudget}, bytes, key, small), "and not for what makes nothing bigger");
}

// ============================================================================
// 2. The plan
// ============================================================================

const char kA[] = R"({"a":1})";
const char kB[] = R"({"a":2})";
const char kC[] = R"({"a":3})";
const char kKey[] = "cfg.rule.x";
const char kTry[] = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee.1";  // the name of an attempt

EntryRecord RecordOf(char what) {
  switch (what) {
    case 'A': return Read(kKey, CanonicalJson(*EntryRow(kA)));
    case 'B': return Read(kKey, CanonicalJson(*EntryRow(kB)));
    case 'd': return Read(kKey, CanonicalJson(*EntryDeletionRow(Hash(kC))));
    case '?': return Read(kKey, R"({"v":9})");
    default: return EntryRecord();
  }
}
std::string VersionOf(char what) {
  switch (what) {
    case 'A': return Hash(kA);
    case 'B': return Hash(kB);
    case 'C': return Hash(kC);
    case 'd': return kEntryDeleted;
    case 'u': return kEntryUnsure;
    default: return std::string();
  }
}

struct Scene {
  EntryPlanInput input;
  Scene(char here, char base, char record) {
    input.usable = true;
    if (here != '-') input.here[kKey] = EntryHere{here == 'A' ? kA : here == 'B' ? kB : kC, ""};
    if (base != '-') input.notes[kKey].base = VersionOf(base);
    if (record != '-') input.records[kKey] = RecordOf(record);
    if (record != '-') input.records[kKey].seq = 7;
    if (record != '-') Known(&input.records[kKey]);
  }
  // As the replica fills it in: no command waits, and nothing was replaced unseen.
  static void Known(EntryRecord* record) {
    record->waiting.emplace();
    record->unseen.emplace();
  }
  EntryStep Step() const {
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    if (steps.empty()) return EntryStep();
    Check(steps.size() == 1 && steps[0].key == kKey, "one step");
    return steps[0];
  }
  EntryRecord& record() { return input.records[kKey]; }
  EntryNote& note() { return input.notes[kKey]; }
};

void TestTable() {
  g_section = "table";
  // here, base, record -> what is done: `=` in step, `.` nothing to do, `s` sent, `t` taken, `r` removed here, `?` asked "different", `g` asked "gone", `u` unsupported.
  // Here is nothing or A; the record nothing, A, B, deleted or unusable; the base nothing, A, B, a third version, deleted or unsure. With names swapped these are all there are.
  struct Row {
    char here, record;
    const char* by_base;  // for the bases - A B C d u(nsure)
  };
  const Row rows[] = {
      {'A', '-', "ssssss"}, {'A', 'A', "======"}, {'A', 'B', "?ts???"}, {'A', 'd', "?r??s?"}, {'A', '?', "uuuuuu"},
      {'-', '-', "......"}, {'-', 'A', "tgggtg"}, {'-', 'B', "tgggtg"}, {'-', 'd', "......"}, {'-', '?', "uuuuuu"},
  };
  const char bases[] = {'-', 'A', 'B', 'C', 'd', 'u'};
  for (const Row& row : rows) {
    for (size_t i = 0; i < 6; ++i) {
      const Scene scene(row.here, bases[i], row.record);
      const EntryStep step = scene.Step();
      const std::string name = std::string("here ") + row.here + ", base " + bases[i] + ", record " + row.record;
      const char want = row.by_base[i];
      if (row.here == '-' && row.record == '-' && bases[i] == '-') {
        Check(PlanEntries(Provider().table(), scene.input).empty(), name + ": nothing to plan");
        continue;
      }
      const Action action = want == 's' ? Action::kSend : want == 't' ? Action::kTake : want == 'r' ? Action::kRemove : Action::kNone;
      const Question question = want == '?' ? Question::kDiffers : want == 'g' ? Question::kGone : Question::kNone;
      Check(step.action == action, name + ": the action");
      Check(step.question == question, name + ": the question");
      Check(step.synced == (want == '='), name + ": synced");
      Check(step.reason == (want == 'u' ? kEntryNewerRecord : ""), name + ": the reason");
      Check(step.here == VersionOf(row.here) && step.record == (row.record == '?' ? "" : VersionOf(row.record)), name + ": the versions");
      Check(step.value == (want == 's' ? kA : want == 't' ? (row.record == 'A' ? kA : kB) : ""), name + ": the value");
      const bool in_step = want == '=' || (row.here == '-' && row.record == 'd');
      const bool was_here = row.here != '-' && bases[i] == '-';  // from now on it was here, also without a row: taking it out is a removal
      Check(step.note == EntryNote{in_step ? VersionOf(row.record) : was_here ? std::string(kEntryUnsure) : VersionOf(bases[i])}, name + ": the base after it");
      // The person answers what was asked.
      if (question != Question::kNone) {
        for (const bool use_here : {false, true}) {
          Scene answered = scene;
          answered.note().answer = EntryAnswer{step.here, step.record, 7, use_here};
          const EntryStep done = answered.Step();
          const Action wanted = use_here ? (row.here == '-' ? Action::kSendDeletion : Action::kSend) : (row.record == 'd' ? Action::kRemove : Action::kTake);
          Check(done.action == wanted && done.question == Question::kNone && done.note.answer, name + ": the answer is carried out, and kept until it is done");
          answered.note().answer->here = VersionOf(row.here == 'A' ? 'B' : 'A');
          Check(answered.Step().question == question && !answered.Step().note.answer, name + ": an answer for another version here is asked again");
          answered.note().answer = EntryAnswer{step.here, VersionOf('C'), 7, use_here};
          Check(answered.Step().question == question && !answered.Step().note.answer, name + ": and for another record");
          answered.note().answer = EntryAnswer{step.here, step.record, 6, use_here};
          Check(answered.Step().question == question && !answered.Step().note.answer, name + ": and for the same version that was written again since");
          answered.note().answer = EntryAnswer{step.here, step.record, 0, use_here};
          answered.record().seq = 0;
          Check(answered.Step().question == question && !answered.Step().note.answer, name + ": and while the row's number is not known");
        }
      }
      // While the file cannot be used nothing is planned, and with a command on its way nothing is done.
      Scene unusable = scene;
      unusable.input.usable = false;
      Check(PlanEntries(Provider().table(), unusable.input).empty(), name + ": an unusable file");
      if (row.record != '-') {
        Scene waiting = scene;
        waiting.record().waiting = kTry;
        const EntryStep held = waiting.Step();
        Scene noted = waiting;
        noted.note().sent = EntrySent{kTry, VersionOf('A'), step.record, 7, 0, false};
        if (row.record != '?') Check(noted.Step().note.sent && noted.Step().note.sent->queued, name + ": a command that is seen waiting was made");
        for (const char* other : {"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee.2", "?"}) {
          noted.record().waiting = other;
          Check(noted.Step().note.sent && !noted.Step().note.sent->queued && noted.Step().reason == held.reason && noted.Step().action == Action::kNone, name + ": another command that waits says nothing of it");
        }
        Check(held.action == Action::kNone && held.question == Question::kNone && held.reason == (want == 'u' ? kEntryNewerRecord : kEntryOnItsWay) && held.note.base == (was_here ? std::string(kEntryUnsure) : VersionOf(bases[i])),
              name + ": a command waits");
        // What the caller did not fill in is not known, and is never "none".
        Scene vague = scene;
        vague.record().waiting.reset();
        const EntryStep unknown = vague.Step();
        const bool same = row.here == row.record || (row.here == '-' && row.record == 'd');
        Check(unknown.action == Action::kNone && unknown.question == (want == 'u' || same ? Question::kNone : row.here == '-' ? Question::kGone : Question::kDiffers) && !unknown.synced,
              name + ": whether a command waits is not known: asked");
        vague.note().sent = EntrySent{kTry, VersionOf('A'), step.record, 7, 0, false};
        vague.note().answer = EntryAnswer{step.here, step.record, 7, true};
        Check(vague.Step().action == Action::kNone && vague.Step().note.sent == vague.note().sent && vague.Step().note.answer == vague.note().answer, name + ": and nothing is concluded");
        if (want != 'u' && same && row.record != '-') {
          const std::string was = vague.note().base;
          Check(vague.Step().note.base == (was == step.record || (was.empty() && row.here == '-') ? was : std::string(kEntryUnsure)), name + ": but that the two were the same is noted");
        }
        vague = scene;
        vague.record().unseen.reset();
        const bool over_base = want == 'r' || (want == 't' && bases[i] != '-');  // what would replace, or bring back, a version that may have been lost
        Check(vague.Step().action == (over_base ? Action::kNone : action) && vague.Step().question == (over_base ? (row.here == '-' ? Question::kGone : Question::kDiffers) : question),
              name + ": whether it was replaced unseen is not known: asked");
      }
    }
  }
}

// A command is asked about before it is taken, whatever is here. All else is as for every kind.
void TestCommands() {
  g_section = "commands";
  const std::string key = "cfg.cmd.user.x";
  const std::string a = R"({"title":"A","url":"https://a.example/"})", b = R"({"title":"B","url":"https://b.example/"})", c = R"({"title":"C","url":"https://c.example/"})";
  Check(EntryAsksFirst(EntryKind::kCommand) && !EntryAsksFirst(EntryKind::kRule) && !EntryAsksFirst(EntryKind::kMode), "which kinds ask first");
  const auto value_of = [&](char what) { return what == 'A' ? a : what == 'B' ? b : c; };
  const auto version_of = [&](char what) { return what == 'A' || what == 'B' || what == 'C' ? Hash(value_of(what)) : VersionOf(what); };
  const auto scene_of = [&](char here, char base, char record) {
    EntryPlanInput input;
    input.usable = true;
    if (here != '-') input.here[key] = EntryHere{value_of(here), ""};
    if (base != '-') input.notes[key].base = version_of(base);
    if (record == '-') return input;
    input.records[key] = record == 'd' ? Read(key, CanonicalJson(*EntryDeletionRow(Hash(c)))) : Read(key, CanonicalJson(*EntryRow(value_of(record))));
    input.records[key].seq = 7;
    Scene::Known(&input.records[key]);
    return input;
  };
  const auto step_of = [&](const EntryPlanInput& input) {
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    Check(steps.size() == 1, "one step");
    return steps.empty() ? EntryStep() : steps.front();
  };
  // As in TestTable, with `n` for what arrived and is asked.
  struct Row {
    char here, record;
    const char* by_base;
  };
  const Row rows[] = {{'A', '-', "ssssss"}, {'A', 'A', "======"}, {'A', 'B', "?ns???"}, {'A', 'd', "?r??s?"}, {'-', 'A', "ngggng"}, {'-', 'B', "ngggng"}};
  const char bases[] = {'-', 'A', 'B', 'C', 'd', 'u'};
  for (const Row& row : rows) {
    for (size_t i = 0; i < 6; ++i) {
      const EntryPlanInput input = scene_of(row.here, bases[i], row.record);
      const EntryStep step = step_of(input);
      const std::string name = std::string("here ") + row.here + ", base " + bases[i] + ", record " + row.record;
      const char want = row.by_base[i];
      const Question question = want == '?' ? Question::kDiffers : want == 'g' ? Question::kGone : want == 'n' ? Question::kArrived : Question::kNone;
      Check(step.action == (want == 's' ? Action::kSend : want == 'r' ? Action::kRemove : Action::kNone) && step.question == question && step.reason.empty() && step.synced == (want == '='), name + ": what is done");
      if (question == Question::kNone) continue;
      const EntryAnswer take{step.here, step.record, 7, false, false}, here{step.here, step.record, 7, true, false}, leave{step.here, step.record, 7, false, true};
      const auto with = [&](EntryAnswer answer, const std::optional<EntryLeft>& left = std::nullopt) {
        EntryPlanInput now = input;
        now.notes[key].answer = std::move(answer);
        now.notes[key].left = left;
        return now;
      };
      const EntryStep taken = step_of(with(take));
      Check(taken.action == (row.record == 'd' ? Action::kRemove : Action::kTake) && taken.question == Question::kNone && !taken.note.answer && !taken.note.left, name + ": taken, and said for this plan alone");
      EntryPlanInput later = input;
      later.notes[key] = taken.note;
      Check(step_of(later).question == question, name + ": when it was not done it is asked again");
      for (const auto& [here_then, record_then, seq] : {std::tuple(Hash(c), step.record, int64_t{7}), std::tuple(step.here, Hash(c), int64_t{7}), std::tuple(step.here, step.record, int64_t{6}), std::tuple(step.here, step.record, int64_t{0})}) {
        for (const bool leaves : {false, true}) {
          if (leaves && here_then == step.here && record_then == step.record) continue;  // below
          const EntryStep other = step_of(with(EntryAnswer{here_then, record_then, seq, false, leaves}));
          Check(other.action == Action::kNone && other.question == question && !other.note.answer && !other.note.left, name + ": an answer to another card does nothing");
        }
      }
      const EntryStep left = step_of(with(leave));
      const EntryStep kept = step_of(with(here));
      if (want == 'n') {
        for (const int64_t seq : {int64_t{6}, int64_t{0}}) {
          const EntryStep again = step_of(with(EntryAnswer{step.here, step.record, seq, false, true}));
          Check(again.reason == kEntryLeftOut && again.note.left == EntryLeft{step.here, step.record}, name + ": to leave it is said of the two versions, whoever wrote the row again");
        }
        Check(left.action == Action::kNone && left.question == Question::kNone && left.reason == kEntryLeftOut && !left.note.answer && left.note.left == EntryLeft{step.here, step.record} && left.note.base == step.note.base, name + ": left out");
        Check(kept.question == question && kept.action == Action::kNone && !kept.note.answer, name + ": no answer to it sends anything");
        EntryPlanInput again = input;
        again.notes[key] = left.note;
        again.records[key].seq = 9;
        Check(step_of(again).reason == kEntryLeftOut && step_of(again).question == Question::kNone, name + ": not asked again, also when the same is written again");
        again.records[key] = Read(key, CanonicalJson(*EntryRow(c)));
        again.records[key].seq = 10;
        Scene::Known(&again.records[key]);
        const EntryStep changed = step_of(again);
        Check(changed.action == Action::kNone && changed.question != Question::kNone && !changed.note.left, name + ": but when it changes");
        again.notes[key] = left.note;
        again.records = input.records;
        again.here[key] = EntryHere{c, ""};
        Check(step_of(again).question != Question::kNone && !step_of(again).note.left, name + ": or when this one does");
        again.here[key] = EntryHere{value_of(row.record), ""};
        Check(step_of(again).synced && !step_of(again).note.left, name + ": the same written by hand is in step");
        // Somebody presses Add on a card of the time before it was left out.
        again = with(take, left.note.left);
        Check(step_of(again).action == Action::kTake && !step_of(again).note.left, name + ": taken after all");
      } else {
        Check(left.question == question && !left.note.left, name + ": what differs cannot be left");
        Check(kept.action == (row.here == '-' ? Action::kSendDeletion : Action::kSend) && kept.note.answer, name + ": this computer's");
      }
      for (const bool waits : {false, true}) {  // while a command waits, or it is not known whether one does
        EntryPlanInput busy = with(take);
        if (waits) busy.records[key].waiting = kTry;
        if (!waits) busy.records[key].waiting.reset();
        const EntryStep held = step_of(busy);
        Check(held.action == Action::kNone && !held.note.answer, name + ": a press meanwhile is not kept for later");
      }
    }
  }
  {  // What is here and never travels: nothing is asked for its name, and nothing is done.
    for (const char* const problem : {kEntryNamesProgram, kEntryStaysHere, kEntryHoldsSecret, kEntryRunsOwn, kEntryForeignSite, kEntryAddressWord}) {
      for (const char base : {'-', 'A', 'B', 'C', 'd'}) {
        for (const char record : {'B', 'd'}) {
          for (const bool pressed : {false, true}) {
            EntryPlanInput input = scene_of('A', base, record);
            input.here[key].problem = problem;
            if (pressed) input.notes[key].answer = EntryAnswer{Hash(a), input.records[key].version, 7, false, false};
            const EntryStep step = step_of(input);
            const std::string name = std::string(problem) + ", base " + base + ", record " + record;
            const bool gone = record == 'd' && (base != 'd' || pressed) && std::string(problem) == kEntryNamesProgram;
            Check(step.action == Action::kNone && step.question == Question::kNone && !step.note.answer && !step.note.left, name + ": what stays here is never a question, a change or a removal");
            Check(step.reason == (gone ? std::string(kEntryProgramStays) : std::string(problem)), name + ": and says why: " + step.reason);
          }
        }
      }
    }
  }
  {  // Left as it is, and then the row's history is made anew from a snapshot, or the base is not known any more: these two versions are not asked again.
    for (const auto& [here, base] : {std::pair('A', 'A'), std::pair('A', 'C'), std::pair('A', 'u'), std::pair('-', 'u'), std::pair('-', 'A')}) {
      EntryPlanInput input = scene_of(here, base, 'B');
      input.records[key].seen.clear();
      input.records[key].unseen.reset();
      const std::string name = std::string("history made anew, here ") + here + ", base " + base;
      Check(step_of(input).question == (here == '-' ? Question::kGone : Question::kDiffers), name + ": it would be asked");
      const EntryLeft left{here == '-' ? std::string() : Hash(a), Hash(b)};
      input.notes[key].left = left;
      Check(step_of(input).question == Question::kNone && step_of(input).action == Action::kNone && step_of(input).reason == kEntryLeftOut && step_of(input).note.left == left, name + ": but it was left");
      input.records[key] = Read(key, CanonicalJson(*EntryRow(R"({"title":"D","url":"https://d.example/"})")));  // (not the base again: then the change here is the only one)
      input.records[key].seq = 8;
      Scene::Known(&input.records[key]);
      Check(step_of(input).question != Question::kNone && !step_of(input).note.left, name + ": and is asked when it changes");
    }
  }
  {  // Both changed, and the one here can never be sent: it can be taken or left, and "Use this computer's" is not offered.
    const std::string large = R"({"title":"A","url":"https://a.example/)" + std::string(20000, 'a') + R"("})";
    for (const char* const problem : {kEntryNamesHome, kEntryHasMistake, kEntryTooMany, kEntryTooLarge}) {
      EntryPlanInput input = scene_of('A', 'C', 'B');
      const bool too_large = std::string(problem) == kEntryTooLarge;
      input.here[key] = too_large ? EntryHere{large, ""} : EntryHere{a, problem};
      const std::string version = Hash(input.here[key].value);
      const EntryStep step = step_of(input);
      Check(step.question == Question::kArrived && step.action == Action::kNone && step.reason == problem, std::string(problem) + ": it can be left, and says why no more: " + step.reason);
      input.notes[key].answer = EntryAnswer{version, Hash(b), 7, true, false};
      Check(step_of(input).question == Question::kArrived && !step_of(input).note.answer, std::string(problem) + ": what cannot be done does not close the question");
      input.notes[key].answer = EntryAnswer{version, Hash(b), 7, false, true};
      Check(step_of(input).reason == kEntryLeftOut && step_of(input).note.left == EntryLeft{version, Hash(b)}, std::string(problem) + ": left as it is");
      input.notes[key].answer = EntryAnswer{version, Hash(b), 7, false, false};
      Check(step_of(input).action == Action::kTake, std::string(problem) + ": or changed");
    }
  }
  {  // Removed by the others, and what it was made into here can never be sent.
    for (const char base : {'-', 'B', 'C', 'u'}) {
      EntryPlanInput input = scene_of('A', base, 'd');
      input.here[key].problem = kEntryNamesHome;
      const std::string name = std::string("removed there, cannot be sent, base ") + base;
      const EntryStep step = step_of(input);
      Check(step.question == Question::kArrived && step.action == Action::kNone && step.reason == kEntryNamesHome, name + ": it can be removed or left: " + step.reason);
      input.notes[key].answer = EntryAnswer{Hash(a), kEntryDeleted, 7, true, false};
      Check(step_of(input).question == Question::kArrived && !step_of(input).note.answer, name + ": and not sent");
      input.notes[key].answer = EntryAnswer{Hash(a), kEntryDeleted, 7, false, false};
      Check(step_of(input).action == Action::kRemove, name + ": removed here too");
      input.notes[key].answer = EntryAnswer{Hash(a), kEntryDeleted, 7, false, true};
      const EntryStep left = step_of(input);
      Check(left.reason == kEntryLeftOut && left.action == Action::kNone && left.note.left == EntryLeft{Hash(a), kEntryDeleted}, name + ": left as it is");
      input.notes[key] = left.note;
      Check(step_of(input).reason == kEntryLeftOut && step_of(input).question == Question::kNone, name + ": and not asked again");
      input.here[key] = EntryHere{c, ""};
      Check(step_of(input).reason != kEntryLeftOut && !step_of(input).note.left, name + ": until it is changed here");
      input = scene_of('A', base, 'B');
      input.here[key].problem = kEntryNamesHome;
      input.notes[key].left = left.note.left;
      Check(!step_of(input).note.left && step_of(input).reason != kEntryLeftOut, name + ": or there is one again");
    }
  }
  {  // One that can still be replaced, and is not sent.
    EntryPlanInput input = scene_of('A', '-', '-');
    input.here[key].problem = kEntryNamesHome;
    Check(step_of(input).action == Action::kNone && step_of(input).reason == kEntryNamesHome, "held with a reason");
  }
  {  // A secret in what arrives is not asked, since the card would show it.
    EntryPlanInput input = scene_of('-', '-', 'A');
    input.records[key] = Read(key, CanonicalJson(*EntryRow(R"({"title":"ghp_0123456789abcdefghijklmnopqrstuvwxyz","url":"https://a.example/"})")));
    input.records[key].seq = 7;
    Scene::Known(&input.records[key]);
    Check(step_of(input).question == Question::kNone && step_of(input).action == Action::kNone && step_of(input).reason == kEntryHoldsSecret, "a secret that arrives");
    input.here[key] = EntryHere{value_of('A'), kEntryNamesProgram};
    Check(step_of(input).reason == kEntryNamesProgram, "and what is here says first why it stays");
  }
  {  // A name that no row can have.
    EntryPlanInput input;
    input.usable = true;
    input.here["cfg.cmd.user." + std::string(55, 'x')] = EntryHere{"", kEntryNameTooLong};
    const EntryStep step = step_of(input);
    Check(step.reason == kEntryNameTooLong && step.note == EntryNote() && step.action == Action::kNone, "a name that is too long");
  }
}

void TestPlanMore() {
  g_section = "plan";
  {  // An entry that is there and has no value.
    for (const char record : {'-', 'A', 'd'}) {
      for (const char base : {'-', 'A', 'd'}) {
        Scene scene('A', base, record);
        scene.input.here[kKey] = EntryHere{};
        const EntryStep step = scene.Step();
        Check(step.action == Action::kNone && step.question == Question::kNone && step.reason == kEntryHasMistake && step.note.base == (base == '-' ? kEntryUnsure : VersionOf(base)), "it is held, and is not gone");
      }
    }
  }
  {  // An id that looks like a secret: the key of the row would say it. It is held in both directions, of every kind, also after an answer, and nothing is asked.
    const std::string token = "ghp_0123456789abcdefghijklmnopqrstuvwxyz";
    for (const std::string& key : {"cfg.rule." + token, "cfg.menu." + token, "cfg.menu.work." + token, "cfg.panel." + token, "cfg.widget." + token, "cfg.mode." + token}) {
      for (const char here : {'-', 'A', 'B'}) {
        for (const char record : {'-', 'A', 'd'}) {
          for (const bool answered : {false, true}) {
            Scene scene(here, 'B', record);
            EntryPlanInput input;
            input.usable = true;
            if (here != '-') input.here[key] = scene.input.here[kKey];
            if (record != '-') input.records[key] = scene.input.records[kKey];
            input.notes[key].base = VersionOf('B');
            if (answered) input.notes[key].answer = EntryAnswer{here == '-' ? "" : VersionOf(here), VersionOf(record), 7, true};
            const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
            Check(steps.size() == 1 && steps[0].action == Action::kNone && steps[0].question == Question::kNone && (steps[0].reason == kEntryHoldsSecret) == (here != '-' || record == 'A'), "a secret in the id: " + key);
          }
        }
      }
    }
  }
  {  // Removed on the others, and by now it starts a program here: only the person takes it out.
    Scene scene('A', 'A', 'd');
    Check(scene.Step().action == Action::kRemove, "a removal");
    scene.input.here[kKey].problem = kEntryNamesProgram;
    Check(scene.Step().action == Action::kNone && scene.Step().question == Question::kNone && scene.Step().reason == kEntryProgramStays && scene.Step().note.base == VersionOf('A'), "is held for a program");
    scene.note().answer = EntryAnswer{VersionOf('A'), VersionOf('d'), 7, false};
    Check(scene.Step().action == Action::kNone && scene.Step().reason == kEntryProgramStays && !scene.Step().note.answer, "also when the person had said so before it was one");
  }
  // What is this computer's alone is never asked about, removed or replaced by what another one did, whatever is known of the row, and also with an answer from before.
  for (const char* const problem : {kEntryNamesProgram, kEntryStaysHere, kEntryHoldsSecret}) {
    for (const char base : {'-', 'A', 'B', 'C', 'd', 'u'}) {
      for (const char record : {'-', 'A', 'B', 'd'}) {
        for (const int more : {0, 1, 2}) {  // 1: an answer for the others'. 2: whether a command waits is not known
          Scene scene('A', base, record);
          scene.input.here[kKey].problem = problem;
          if (more == 1) scene.note().answer = EntryAnswer{VersionOf('A'), VersionOf(record), 7, false};
          if (more == 2 && record != '-') scene.input.records[kKey].waiting.reset();
          const EntryStep step = scene.Step();
          const std::string name = std::string(problem) + ", base " + base + ", record " + record + ", " + std::to_string(more);
          Check(step.question == Question::kNone && step.action != Action::kRemove && step.action != Action::kSend, name + ": no question, no removal, and not sent");
          Check(step.action != Action::kTake || (base == 'A' && record == 'B' && more == 0), name + ": and only a newer version of the very same comes");
          Check(record == 'A' || step.action == Action::kTake || step.reason == (record == 'd' && more != 2 && (base != 'd' || more == 1) && problem == std::string(kEntryNamesProgram) ? kEntryProgramStays : problem), name + ": held with its reason: " + step.reason);
        }
      }
    }
  }
  {  // One the reader refuses: it is not sent, and a record can still replace it.
    Scene scene('A', 'B', 'B');
    scene.input.here[kKey].problem = kEntryHoldsSecret;
    Check(scene.Step().action == Action::kNone && scene.Step().reason == kEntryHoldsSecret, "not sent, with its reason");
    Scene both('A', 'C', 'B');
    both.input.here[kKey].problem = kEntryHasMistake;
    Check(both.Step().question == Question::kDiffers, "both changed: asked");
    both.note().answer = EntryAnswer{Hash(kA), Hash(kB), 7, true};
    Check(both.Step().action == Action::kNone && both.Step().reason == kEntryHasMistake, "this computer's cannot be used");
    both.note().answer->use_here = false;
    Check(both.Step().action == Action::kTake, "the others' can");
  }
  {  // The size and the cap.
    Scene scene('A', '-', '-');
    scene.input.here[kKey].value = R"({"a":")" + std::string(4100, 'x') + "\"}";
    Check(scene.Step().action == Action::kNone && scene.Step().reason == kEntryTooLarge, "too large");
    Scene full('A', '-', '-');
    full.input.size.entry_bytes = kMaxEntryVaultBytes - 10;
    Check(full.Step().action == Action::kNone && full.Step().reason == kEntryVaultFull && full.Step().value.empty(), "past the cap");
    Scene removal('-', 'B', 'B');
    removal.input.size.entry_bytes = kMaxEntryVaultBytes + 10;
    removal.note().answer = EntryAnswer{"", Hash(kB), 7, true};
    Check(removal.Step().action == Action::kSendDeletion, "a deletion goes past the cap");
    Scene smaller('A', 'B', 'B');
    smaller.input.size.entry_bytes = kMaxEntryVaultBytes + 5000;
    smaller.input.size.state_bytes = kStateBudget + 5000;
    smaller.record().bytes = EntryRowBytes(kKey, *EntryRow(kA)) + 1;
    Check(smaller.Step().action == Action::kSend, "what makes a row smaller goes past the cap and the budget");
    smaller.record().bytes -= 2;
    Check(smaller.Step().action == Action::kNone && smaller.Step().reason == kEntryVaultFull, "what makes it larger does not");
  }
  {  // A version another command replaced without having seen it is asked for, not lost.
    Scene lost('A', 'A', 'B');
    // The hash of a deletion says what its writer deleted. It is compared with nothing (SPEC 6.15): the unchanged base goes whatever it is, and the base and what was seen protect an edit.
    for (const std::string& hash : {Hash(kA), Hash(kB), Hash(kC), std::string(64, '0')}) {
      Scene here('A', 'A', 'd');
      here.record() = Read(kKey, CanonicalJson(*EntryDeletionRow(hash)));
      here.record().seq = 7;
      Scene::Known(&here.record());
      Check(here.Step().action == Action::kRemove, "the unchanged base is removed, whatever version the deletion names");
      here.note().base = Hash(kB);
      Check(here.Step().question == Question::kDiffers, "an edit is asked about, whatever version the deletion names");
      here.note().base = Hash(kA);
      here.record().unseen = std::set<std::string>{Hash(kA)};
      Check(here.Step().question == Question::kDiffers, "and so is a base that was replaced unseen");
    }
    lost.record().unseen = std::set<std::string>{Hash(kA)};
    Check(lost.Step().question == Question::kDiffers, "an edit that was replaced unseen is asked about");
    lost.record().unseen = std::set<std::string>{Hash(kC)};
    Check(lost.Step().action == Action::kTake, "another version's is not this computer's");
    Scene back('-', 'd', 'B');
    back.record().unseen = std::set<std::string>{kEntryDeleted};
    Check(back.Step().question == Question::kGone, "a deletion that was replaced unseen is not undone");
    // The whole story is not known, but this much is: a version whose writer had been seen is followed, and any other is asked.
    lost.record().unseen.reset();
    lost.record().seen = {Hash(kA)};
    Check(lost.Step().action == Action::kTake && lost.Step().question == Question::kNone, "a version that is known to have been seen is followed");
    lost.record().seen = {Hash(kC)};
    Check(lost.Step().question == Question::kDiffers, "another one says nothing of it");
    lost.record().unseen = std::set<std::string>{Hash(kA)};
    lost.record().seen = {Hash(kA)};
    Check(lost.Step().question == Question::kDiffers, "what is known whole goes before");
  }

  // What became of a command.
  auto sent = [](Scene scene, char version, char over, bool confirmed, int64_t over_seq = 7) {
    scene.note().sent = EntrySent{kTry, VersionOf(version), VersionOf(over), over_seq, 100, confirmed};
    scene.input.size.state_bytes = 100;
    return scene;
  };
  // The state holds as much as it may, and the entry would make it larger.
  auto full = [](Scene scene) {
    scene.input.size.state_budget = scene.input.size.state_bytes;
    if (const auto row = scene.input.records.find(kKey); row != scene.input.records.end() && row->second.bytes > 0) row->second.bytes = 1;
    return scene;
  };
  {
    EntryStep step = sent(Scene('A', 'B', 'A'), 'A', 'B', false).Step();
    Check(step.synced && step.note == EntryNote{Hash(kA)}, "it is there: in step");
    step = sent(Scene('B', 'B', 'A'), 'A', 'B', true).Step();
    Check(step.action == Action::kSend && step.value == kB && step.note == EntryNote{Hash(kA)}, "the answer was lost and the edit was put back since: that is an edit, and it is sent");
    step = sent(Scene('B', 'B', 'A'), 'A', 'B', false).Step();
    Check(step.question == Question::kDiffers && step.note == EntryNote{kEntryUnsure}, "it is not known that the command was made: the record may be another computer's, and is asked about");
    step = sent(Scene('-', 'B', 'A'), 'A', 'B', false).Step();
    Check(step.question == Question::kGone, "the same for one that is gone here");
    step = sent(Scene('A', 'B', 'B'), 'A', 'B', false).Step();
    Check(step.action == Action::kSend && !step.note.sent, "it never went: sent again");
    step = full(sent(Scene('A', 'B', 'B'), 'A', 'B', true)).Step();
    Check(step.action == Action::kNone && step.reason == kEntryVaultFull && step.note.sent, "it arrived and was dropped: not sent again");
    Scene room = full(sent(Scene('A', 'B', 'B'), 'A', 'B', true));
    const int64_t growth = EntryRowBytes(kKey, *EntryRow(kA)) - room.record().bytes;
    room.input.size.state_budget = 100 + growth - 1;
    Check(room.Step().reason == kEntryVaultFull, "one byte short");
    room.input.size.state_bytes = 99;
    Check(room.Step().action == Action::kSend, "until there is room");
    room.input.size.state_bytes = 120;
    room.note() = room.Step().note;
    room.input.size.state_bytes = 119;
    Check(room.Step().reason == kEntryVaultFull, "smaller than it was is not yet room");
    // With room it was not dropped for want of it. It was taken back, and what said so is lost: it is sent again, whatever the state's size was then.
    for (const char here : {'A', 'C'}) {
      Scene lost = sent(Scene(here, 'B', 'B'), here, 'B', true);
      Check(lost.Step().action == Action::kSend && lost.Step().reason.empty() && lost.Step().note.sent, "with room it is never said that the vault is full");
    }
    step = sent(Scene('A', 'B', 'B'), 'C', 'B', true).Step();
    Check(step.action == Action::kSend && !step.note.sent, "or an edit");
    Scene fresh('A', '-', '-');
    fresh.record() = EntryRecord();
    step = sent(fresh, 'A', '-', true, 0).Step();
    Check(step.action == Action::kNone && step.reason == kEntryOnItsWay && step.note.sent, "sent, no row, and nothing said of a command: it may be on its way");
    Check(sent(Scene('A', '-', '-'), 'A', '-', false, 0).Step().reason == kEntryOnItsWay, "also with no record at all");
    Scene::Known(&fresh.record());
    step = full(sent(fresh, 'A', '-', true, 0)).Step();
    Check(step.action == Action::kNone && step.reason == kEntryVaultFull, "the same for one that was new");
    Check(sent(fresh, 'A', '-', true, 0).Step().action == Action::kSend, "which is sent where there is room");
    Scene removal = full(sent(Scene('-', 'B', 'B'), 'd', 'B', true));
    removal.note().answer = EntryAnswer{"", Hash(kB), 7, true};
    Check(removal.Step().action == Action::kNone && removal.Step().reason == kEntryVaultFull && removal.Step().note.answer, "and for a deletion");
    for (const int64_t seq : {int64_t{0}, int64_t{8}}) {
      step = sent(Scene('A', 'B', 'B'), 'A', 'B', true, seq).Step();
      Check(step.question == Question::kDiffers && step.note == EntryNote{kEntryUnsure}, "the record is the one from before, and may have been written again: asked");
    }
    Scene loaded = sent(Scene('A', 'B', 'B'), 'A', 'B', true, 0);
    loaded.record().seq = 0;
    Check(loaded.Step().question == Question::kDiffers, "two numbers that are not known are not the same number");
    step = sent(Scene('A', 'B', 'd'), 'A', 'B', false).Step();
    Check(step.question == Question::kDiffers, "another version came: asked");
    step = sent(Scene('-', 'B', 'A'), 'd', 'B', false).Step();
    Check(step.question == Question::kGone, "the same after a deletion: still gone, and asked");
    step = sent(Scene('-', '-', 'B'), 'A', '-', false).Step();
    Check(step.question == Question::kGone, "one that was sent and then removed here is not brought back");
    step = sent(Scene('A', 'B', '?'), 'A', 'B', false).Step();
    Check(step.reason == kEntryNewerRecord && step.note.sent, "a record of a newer build says nothing about it");
  }
  {
    Scene asked('A', '-', 'B');
    const EntryNote after = asked.Step().note;
    asked = Scene('-', '-', 'B');
    asked.note() = after;
    Check(asked.Step().question == Question::kGone, "taken out while the question was open: the record is not put in its place");
    // The same while something held it: a record of a newer build, a command on its way, a mistake here.
    for (const char* hold : {"newer", "waiting", "mistake", "no row, and the vault is full"}) {
      Scene held('A', '-', hold == std::string("newer") ? '?' : hold[0] == 'n' ? '-' : 'B');
      if (hold == std::string("waiting")) held.record().waiting = "?";
      if (hold[0] == 'n') held.input.size.entry_bytes = kMaxEntryVaultBytes;
      if (hold == std::string("mistake")) held.input.here[kKey] = EntryHere{};
      const EntryStep first = held.Step();
      Check(first.action == Action::kNone && first.question == Question::kNone && !first.reason.empty(), std::string("held: ") + hold);
      Scene later('-', '-', 'B');
      later.note() = first.note;
      Check(later.Step().question == Question::kGone, std::string("taken out while it was held, it does not come back: ") + hold);
    }
  }
  Check(PlanEntries(nullptr, Scene('A', '-', '-').input).empty(), "a failure plans nothing");
}

// ============================================================================
// 3. The notes
// ============================================================================

EntryNotes Sample() {
  EntryNotes notes;
  notes.id = std::string(32, 'e');
  notes.count = 7;
  notes.attempts = 1;
  notes.vault = "vault-1";
  notes.device = "device-1";
  notes.config_folder = "/config";
  notes.marker = RecordMarker{std::string(32, 'a'), 4};
  notes.entries["cfg.set.peek.dim"].base = Hash("\"off\"");
  notes.entries["cfg.rule.gone"].base = kEntryDeleted;
  EntryNote& busy = notes.entries["cfg.rule.busy"];
  busy.sent = EntrySent{kTry, Hash(kA), Hash(kB), 12, 345, true};
  busy.answer = EntryAnswer{Hash(kA), kEntryDeleted, 12, true};
  notes.entries["cfg.cmd.user.a"].left = EntryLeft{"", Hash(kB)};
  notes.intents["layout.toml"] = EntryIntent{"", Hash("new"), ".crescent-tmp-0123456789abcdef", {{"cfg.panel.focus", Hash(kA)}, {"cfg.widget.other", kEntryDeleted}}, "", "13.35", "/config", "1.7"};
  return notes;
}

void TestNotes() {
  g_section = "notes";
  const EntryNotes notes = Sample();
  const std::string text = WriteEntryNotes(notes);
  const std::string a = Hash(kA), b = Hash(kB);
  Check(text == R"({"attempts":1,"configFolder":"/config","count":7,"device":"device-1","entries":{"cfg.cmd.user.a":{"base":"","left":{"here":"","record":")" + b + R"("}},"cfg.rule.busy":{"answer":{"here":")" + a + R"(","record":"deleted","recordSeq":12,"useHere":true},"base":"","sent":{"attempt":")" + kTry + R"(","over":")" + b +
                    R"(","overSeq":12,"queued":true,"stateBytes":345,"version":")" + a + R"("}},"cfg.rule.gone":{"base":"deleted"},"cfg.set.peek.dim":{"base":")" + Hash("\"off\"") +
                    R"("}},"id":")" + std::string(32, 'e') + R"(","intents":[{"entries":{"cfg.panel.focus":")" + a + R"(","cfg.widget.other":"deleted"},"file":"layout.toml","folder":"/config","folderId":"1.7","from":"","fromFile":"","temp":".crescent-tmp-0123456789abcdef","to":")" + Hash("new") +
                    R"(","toFile":"13.35"}],"marker":{"folder":")" + std::string(32, 'a') + R"(","generation":4},"v":1,"vault":"vault-1"})",
        "the file, to the byte");
  EntryNotes back;
  Check(ReadEntryNotes(text, &back) == EntryNotesRead::kOk && back == notes, "read back as it was");
  EntryNotes empty;
  Check(ReadEntryNotes(WriteEntryNotes(empty), &back) == EntryNotesRead::kOk && back == empty, "empty notes too");

  // Every text cut short, and every member taken out, given another type or doubled up with an unknown one, is damaged: never notes, and never empty ones.
  for (size_t length = 0; length < text.size(); ++length) {
    back = notes;
    if (ReadEntryNotes(text.substr(0, length), &back) != EntryNotesRead::kDamaged || !(back == EntryNotes())) Check(false, "cut short at " + std::to_string(length));
  }
  int damaged = 0;
  std::function<void(Json*, const Json*)> each = [&](Json* at, const Json* root) {
    if (at->is_object()) {
      const Json whole = *at;
      const bool by_key = !whole.members().empty() && whole.members().front().first.compare(0, 4, "cfg.") == 0;  // a map from keys: fewer of them are other notes, not damaged ones
      for (const Json::Member& member : whole.members()) {
        const bool optional = member.first == "sent" || member.first == "answer" || member.first == "left";
        if (!by_key && !optional) {
          at->Erase(member.first);
          Check(ReadEntryNotes(CanonicalJson(*root), &back) == EntryNotesRead::kDamaged, "without " + member.first);
          *at = whole;
        }
        at->Set(member.first, Json::MakeArray());
        const bool list = member.first == "intents";  // an empty list is one
        Check(ReadEntryNotes(CanonicalJson(*root), &back) == (list ? EntryNotesRead::kOk : EntryNotesRead::kDamaged), "another type of " + member.first);
        *at = whole;
        each(at->Get(member.first), root);
        *at = whole;
        damaged += 2;
      }
      at->Set("unknown", 1);
      Check(ReadEntryNotes(CanonicalJson(*root), &back) == EntryNotesRead::kDamaged, "an unknown member");
      *at = whole;
    } else if (at->is_array()) {
      for (Json& item : at->items()) each(&item, root);
    }
  };
  Json root = ParseJson(text);
  each(&root, &root);
  Check(damaged > 40, "every member was tried");
  Json twice = root;
  twice.Get("intents")->Push(twice.Get("intents")->items().front());
  Check(ReadEntryNotes(CanonicalJson(twice), &back) == EntryNotesRead::kDamaged, "two intents for one file");
  for (const char* base : {"DELETED", "ab", " "}) {
    Json bad = root;
    bad.Get("entries")->Get("cfg.rule.gone")->Set("base", base);
    Check(ReadEntryNotes(CanonicalJson(bad), &back) == EntryNotesRead::kDamaged, "a base that is no version");
  }
  Json strange = root;
  strange.Get("entries")->Set("theme.x", *strange.Get("entries")->Get("cfg.rule.gone"));
  Check(ReadEntryNotes(CanonicalJson(strange), &back) == EntryNotesRead::kDamaged, "a key of another kind of row");
  Json later = root;
  later.Get("entries")->Set("cfg.later.x", *later.Get("entries")->Get("cfg.rule.gone"));
  Check(ReadEntryNotes(CanonicalJson(later), &back) == EntryNotesRead::kOk && back.entries.count("cfg.later.x"), "a kind of a later build is kept");
  // Numbers count something, a file beside has a name Crescent gives, and an intent holds the entries of its own file.
  for (const char* number : {"overSeq", "stateBytes"}) {
    Json bad = root;
    bad.Get("entries")->Get("cfg.rule.busy")->Get("sent")->Set(number, -1);
    Check(ReadEntryNotes(CanonicalJson(bad), &back) == EntryNotesRead::kDamaged, std::string("below 0: ") + number);
  }
  Json below = root;
  below.Get("entries")->Get("cfg.rule.busy")->Get("answer")->Set("recordSeq", -1);
  Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, "below 0: recordSeq");
  for (const auto& [member, bad] : {std::pair("record", ""), std::pair("record", "x"), std::pair("here", "x")}) {
    below = root;
    below.Get("entries")->Get("cfg.cmd.user.a")->Get("left")->Set(member, bad);
    Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, std::string("what was left out is a version: ") + member + " " + bad);
  }
  below = root;
  below.Get("entries")->Get("cfg.cmd.user.a")->Get("left")->Set("record", "deleted");
  Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kOk && back.entries.at("cfg.cmd.user.a").left == EntryLeft{"", kEntryDeleted}, "a deletion can be left too");
  for (const char* number : {"count", "attempts"}) {
    below = root;
    below.Set(number, -1);
    Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, std::string("below 0: ") + number);
  }
  for (const std::string& id : {std::string("x"), std::string(32, 'E'), std::string(33, 'e')}) {
    below = root;
    below.Set("id", id);
    Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, "no id: " + id);
  }
  below = root;
  below.Get("entries")->Get("cfg.rule.busy")->Get("sent")->Set("attempt", "");
  Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, "a command without a name");
  below = root;
  below.Get("marker")->Set("generation", -1);
  Check(ReadEntryNotes(CanonicalJson(below), &back) == EntryNotesRead::kDamaged, "below 0: generation");
  for (const char* temp : {"", "settings.toml", "../x", ".crescent-tmp-1", ".crescent-tmp-0123456789ABCDEF", ".crescent-tmp-0123456789abcdef0", "/.crescent-tmp-0123456789abcdef"}) {
    Json bad = root;
    bad.Get("intents")->items().front().Set("temp", temp);
    Check(!IsEntryTempName(temp) && ReadEntryNotes(CanonicalJson(bad), &back) == EntryNotesRead::kDamaged, std::string("no name of a file beside: ") + temp);
  }
  for (const char* key : {"cfg.set.peek.dim", "cfg.rule.x", "cfg.menu.x", "cfg.mode.x"}) {
    Json bad = root;
    bad.Get("intents")->items().front().Get("entries")->Set(key, "deleted");
    Check(ReadEntryNotes(CanonicalJson(bad), &back) == EntryNotesRead::kDamaged, std::string("an entry of another file: ") + key);
  }
  Json own = root;
  own.Get("intents")->items().front().Get("entries")->Set("cfg.later.x", "deleted");
  Check(ReadEntryNotes(CanonicalJson(own), &back) == EntryNotesRead::kOk, "of a kind of a later build nothing is known");
  Check(EntryFileName({EntryKind::kSetting, "peek.dim"}) == "settings.toml" && EntryFileName({EntryKind::kRule, "a"}) == "rules.toml" && EntryFileName({EntryKind::kMenu, "a"}) == "menus.toml" &&
            EntryFileName({EntryKind::kMode, "focus"}) == "modes/focus.toml",
        "the file of each kind");
  // The size is looked at before anything is parsed: a text that would be read back is refused for its length alone.
  Check(ReadEntryNotes(text + std::string(kMaxEntryNotesBytes - text.size(), ' '), &back) == EntryNotesRead::kOk, "as long as notes may be");
  Check(ReadEntryNotes(text + std::string(kMaxEntryNotesBytes - text.size() + 1, ' '), &back) == EntryNotesRead::kDamaged && back == EntryNotes(), "a byte more");
  Json newer = root;
  newer.Set("v", 2);
  newer.Set("more", true);
  back = notes;
  Check(ReadEntryNotes(CanonicalJson(newer), &back) == EntryNotesRead::kNewer && back == EntryNotes(), "a later format is told apart, and gives nothing");
  newer.Set("v", 0);
  Check(ReadEntryNotes(CanonicalJson(newer), &back) == EntryNotesRead::kDamaged, "there was no earlier one");
  EntryNotes unwritable = notes;
  unwritable.config_folder = "\xff";
  Check(WriteEntryNotes(unwritable).empty(), "text that is not UTF-8 is not written");
  unwritable = notes;
  unwritable.entries["cfg.rule.gone"].base = "x";
  Check(WriteEntryNotes(unwritable).empty(), "and nothing that would not be read back");

  // Another place.
  EntryNotes bound = notes;
  std::vector<std::string> left;
  Check(!BindEntryNotes(&bound, "vault-1", "device-1", "/config", &left) && bound == notes, "the same place changes nothing");
  Check(BindEntryNotes(&bound, "vault-2", "device-1", "/config", &left) && bound.entries.empty() && bound.vault == "vault-2", "another vault forgets every base");
  Check(bound.intents.size() == 1 && bound.intents.begin()->second.entries.empty() && !bound.intents.begin()->second.temp.empty(), "the write that was cut short is still to be put right");
  bound = notes;
  Check(BindEntryNotes(&bound, "vault-1", "device-2", "/config", &left) && bound.entries.empty(), "another device too");
  Check(left.empty(), "and there is nothing to tell");
  bound = notes;
  Check(BindEntryNotes(&bound, "vault-1", "device-1", "/other", &left) && bound.entries.empty() && bound.intents.empty() && bound.marker.empty(), "another folder has no such write");
  Check(left == std::vector<std::string>{"/config/.crescent-tmp-0123456789abcdef"}, "and the person can be told where its file may be");
  Check(!EntryFolderChanged(notes, notes.marker) && !EntryFolderChanged(notes, RecordMarker{notes.marker.folder, 5}), "the folder's own marker");
  Check(EntryFolderChanged(notes, std::nullopt) && EntryFolderChanged(notes, RecordMarker{notes.marker.folder, 3}) && EntryFolderChanged(notes, RecordMarker{std::string(32, 'b'), 4}),
        "a folder without one, with an older one or another's");
  Check(!EntryFolderChanged(empty, std::nullopt), "nothing to forget");

  // Notes that are missing or old, against what is kept elsewhere.
  const std::string fresh_id(32, 'f');
  const std::vector<std::string> rows = {"cfg.rule.only_a_row", "cfg.set.peek.dim", "theme.x"};
  auto check = [&](const EntryNotes& from, const std::optional<EntryCheckpoint>& checkpoint, bool known) {
    EntryNotes now = from;
    const EntryNotesCheck answer = CheckEntryNotes(checkpoint, known ? std::optional(rows) : std::nullopt, fresh_id, &now);
    return std::pair(answer, now);
  };
  const EntryCheckpoint newest{notes.id, 7};
  for (const int64_t count : {5, 7}) Check(check(notes, EntryCheckpoint{notes.id, count}, false) == std::pair(EntryNotesCheck::kGood, notes), "the notes are as new as the checkpoint, or newer: a stop came between the two");
  EntryNotes first = empty;
  first.id = fresh_id;
  Check(check(empty, std::nullopt, false) == std::pair(EntryNotesCheck::kFirstUse, first), "no notes and no checkpoint: the first use");
  for (const auto& [name, from, checkpoint] : {std::tuple(std::string("missing"), empty, std::optional(newest)), std::tuple(std::string("older"), notes, std::optional(EntryCheckpoint{notes.id, 8})),
                                               std::tuple(std::string("others"), notes, std::optional(EntryCheckpoint{std::string(32, 'a'), 1})), std::tuple(std::string("not known elsewhere"), notes, std::optional<EntryCheckpoint>())}) {
    Check(check(from, checkpoint, false) == std::pair(EntryNotesCheck::kNotYet, from), name + ": without the rows nothing can be said");
    auto [answer, lost] = check(from, checkpoint, true);
    Check(answer == EntryNotesCheck::kLost && lost.id == fresh_id && lost.vault.empty() && lost.marker.empty() && lost.entries.count("theme.x") == 0, name + ": lost");
    Check(lost.entries.count("cfg.rule.only_a_row") == 1 && lost.entries.size() == (from == empty ? 2u : 5u) && lost.intents.size() == from.intents.size(), name + ": what there is a row or a note of");
    for (const auto& [key, note] : lost.entries) Check(note == EntryNote{kEntryUnsure}, name + ": " + key + " is unsure");
    for (const auto& [file, intent] : lost.intents) Check(intent.entries.empty() && !intent.temp.empty(), name + ": the write is still to be put right");
    const EntryNoteMap unsure = lost.entries;
    EntryNotes elsewhere = lost;
    left.clear();
    Check(BindEntryNotes(&elsewhere, "vault-1", "device-1", "/other", &left) && elsewhere.intents.empty() && elsewhere.entries == unsure && left.size() == from.intents.size(), name + ": they know which folder the write was in");
    left.clear();
    Check(BindEntryNotes(&lost, "vault-1", "device-1", "/config", &left) && left.empty() && lost.intents.size() == from.intents.size() && lost.vault == "vault-1" && lost.entries == unsure && !EntryFolderChanged(lost, std::nullopt), name + ": and taking a place forgets nothing");
  }
  {  // What the person took out while there were notes is asked about after they are lost, and does not come back.
    Scene scene('-', '-', 'B');
    EntryNotes lost;
    CheckEntryNotes(newest, std::vector<std::string>{kKey}, fresh_id, &lost);
    scene.input.notes = lost.entries;
    Check(scene.Step().question == Question::kGone, "gone here, and the notes are lost: asked");
  }

  // A command's outcomes.
  EntryNotes sends;
  sends.id = std::string(32, 'e');
  EntryStep step = Scene('A', 'B', 'B').Step();
  NoteEntryPlan({step}, &sends);
  Check(NoteEntrySend(step, 50, &sends) == kTry && sends.entries[kKey] == EntryNote{Hash(kB), EntrySent{kTry, Hash(kA), Hash(kB), 7, 50, false}}, "a command is noted before it is made");
  NoteEntrySent(step, kTry, true, &sends);
  Check(sends.entries[kKey].sent->queued && sends.entries[kKey].base == Hash(kB), "it was made: the base still waits for the row");
  const EntryNotes made = sends;
  NoteEntrySent(step, kTry, true, &sends);
  NoteEntrySent(step, kTry, false, &sends);
  Check(sends == made, "said twice, and then otherwise: it was made");
  const std::string second = NoteEntrySend(step, 50, &sends);
  Check(second != kTry && !sends.entries[kKey].sent->queued, "another attempt has another name");
  const EntryNotes waits = sends;
  for (const bool queued : {false, true}) NoteEntrySent(step, kTry, queued, &sends);
  Check(sends == waits, "a late answer to the first says nothing of the second");
  NoteEntrySent(step, second, false, &sends);
  Check(!sends.entries[kKey].sent, "refused: nothing was queued");
  step.note.sent = EntrySent{kTry, Hash(kA), Hash(kB), 7, 90, true};  // one that was dropped, and is sent again now that there is room
  NoteEntrySent(step, NoteEntrySend(step, 50, &sends), false, &sends);
  Check(sends.entries[kKey].sent == step.note.sent, "a second try that was refused leaves what is known of the first");
  Check(NoteEntrySend(Scene('A', 'A', 'B').Step(), 50, &sends).empty(), "a step that sends nothing is no attempt");
  step = Scene('A', '-', '-').Step();
  EntryNotes fresh;
  NoteEntryPlan({step}, &fresh);
  Check(fresh.entries == EntryNoteMap{{kKey, EntryNote{kEntryUnsure}}}, "that it is here is noted before anything is sent");
}

// ============================================================================
// 4. A write that was cut short
// ============================================================================

void TestSettle() {
  g_section = "settle";
  const std::string from = Hash("old text"), to = Hash("new text"), other = Hash("other text");
  EntryNotes notes;
  notes.entries["cfg.rule.x"].base = Hash(kB);
  notes.entries["cfg.rule.y"].base = Hash(kB);
  notes.entries["cfg.rule.z"].base = Hash(kC);
  notes.intents["rules.toml"] = EntryIntent{from, to, "t", {{"cfg.rule.x", Hash(kA)}, {"cfg.rule.y", kEntryDeleted}}};
  notes.entries["cfg.menu.m"].base = Hash(kC);
  auto settle = [&](const std::string& text, EntryCut cut, const std::map<std::string, std::string>& here) {
    EntryNotes copy = notes;
    SettleEntryIntent("rules.toml", text, cut, here, &copy);
    Check(copy.intents.empty() && copy.entries["cfg.menu.m"].base == Hash(kC), "the intent is dropped, and another file's entries stay");
    Check(copy.entries["cfg.rule.z"].base == (cut == EntryCut::kAskAll ? kEntryUnsure : Hash(kC)), "an entry it does not name is left alone, unless all are asked");
    return copy;
  };
  using enum EntryCut;
  EntryNotes done = settle(to, kNotKnown, {});
  Check(done.entries["cfg.rule.x"].base == Hash(kA) && done.entries["cfg.rule.y"].base == kEntryDeleted, "the new text is there: its entries are the base");
  done = settle(from, kNotMade, {{"cfg.rule.x", Hash(kB)}, {"cfg.rule.y", Hash(kB)}});
  Check(done.entries["cfg.rule.x"].base == Hash(kB) && done.entries["cfg.rule.y"].base == Hash(kB), "the exchange was not made: the old bases stay");
  done = settle(other, kNotMade, {{"cfg.rule.x", Hash(kC)}});
  Check(done.entries["cfg.rule.x"].base == Hash(kB), "also under a file that was saved meanwhile");
  done = settle(from, kNotKnown, {{"cfg.rule.x", Hash(kB)}, {"cfg.rule.y", Hash(kB)}});
  Check(done.entries["cfg.rule.x"].base == kEntryUnsure && done.entries["cfg.rule.y"].base == kEntryUnsure, "the old text again, and it is not known whether by a person: asked");
  done = settle(other, kNotKnown, {{"cfg.rule.x", Hash(kA)}, {"cfg.rule.y", ""}});
  Check(done.entries["cfg.rule.x"].base == Hash(kA) && done.entries["cfg.rule.y"].base == kEntryUnsure, "another text: what is as it was written is the base, and one with no version is not gone");
  done = settle("", kNotKnown, {});
  Check(done.entries["cfg.rule.x"].base == kEntryUnsure && done.entries["cfg.rule.y"].base == kEntryDeleted, "the file is gone: the person is asked about what may have been in it");
  for (const std::string& text : {to, from, other}) {
    done = settle(text, kAskAll, {{"cfg.rule.x", Hash(kA)}, {"cfg.rule.new", Hash(kA)}});
    for (const char* key : {"cfg.rule.x", "cfg.rule.y", "cfg.rule.new"}) Check(done.entries[key].base == kEntryUnsure, "two saves: every entry of the file is asked if it differs");
  }
  // Unsure once, and unsure whatever is found of the write afterwards.
  EntryNotes copy = notes;
  DistrustEntryFile("rules.toml", {"cfg.rule.new"}, &copy);
  Check(copy.intents.at("rules.toml").temp == "t" && copy.entries["cfg.rule.new"].base == kEntryUnsure && copy.entries["cfg.menu.m"].base == Hash(kC), "the file beside is still to be put right");
  for (const std::string& text : {to, from, other}) {
    EntryNotes later = copy;
    SettleEntryIntent("rules.toml", text, kNotKnown, {{"cfg.rule.x", Hash(kA)}}, &later);
    Check(later.intents.empty() && later.entries == copy.entries, "what is unsure stays unsure");
  }
  copy = notes;
  SettleEntryIntent("settings.toml", to, kNotKnown, {}, &copy);
  Check(copy == notes, "another file's intent is not touched");
}

// ============================================================================
// 5. The simulation
// ============================================================================

// ============================================================================
// Menus: a group and what is in it, and where a version came from
// ============================================================================

void TestGroups() {
  const Crypto crypto(Provider().table());
  const std::string group = "{\"title\":\"Work\"}", row = "{\"command\":\"tab.archive\"}";
  // Everything is here and in step, and then the others deleted `deleted`.
  const auto plan = [&](const std::map<std::string, std::string>& here, const std::vector<std::string>& deleted, const std::function<void(EntryPlanInput*)>& more = nullptr) {
    EntryPlanInput input;
    input.usable = true;
    int64_t seq = 10;
    for (const auto& [key, value] : here) {
      input.here[key].value = value;
      const bool gone = std::find(deleted.begin(), deleted.end(), key) != deleted.end();
      EntryRecord record = ReadEntryRow(crypto, key, gone ? *EntryDeletionRow(Hash(value)) : *EntryRow(value), "all");
      record.seq = ++seq;
      record.waiting.emplace();
      record.unseen.emplace();
      input.records[key] = record;
      input.notes[key].base = Hash(value);
    }
    if (more) more(&input);
    std::map<std::string, EntryStep> steps;
    for (EntryStep& step : PlanEntries(Provider().table(), input)) steps[step.key] = std::move(step);
    return steps;
  };
  const std::map<std::string, std::string> all = {{"cfg.menu.work", group}, {"cfg.menu.work.ci", row}, {"cfg.menu.worker", row}};
  auto steps = plan(all, {"cfg.menu.work", "cfg.menu.work.ci"});
  Check(steps["cfg.menu.work"].action == Action::kRemove && steps["cfg.menu.work.ci"].action == Action::kRemove && steps["cfg.menu.worker"].synced, "a group goes with what is in it");
  steps = plan(all, {"cfg.menu.work"});
  Check(steps["cfg.menu.work"].action == Action::kNone && steps["cfg.menu.work"].question == Question::kDiffers && steps["cfg.menu.work"].note.base == Hash(group), "a group with a row that stays is asked about");
  Check(steps["cfg.menu.work.ci"].synced && steps["cfg.menu.worker"].synced, "and the row stays");
  steps = plan(all, {"cfg.menu.work", "cfg.menu.work.ci"}, [&](EntryPlanInput* input) { input->here["cfg.menu.work.ci"].value = "{\"command\":\"tab.close\"}"; });
  Check(steps["cfg.menu.work"].question == Question::kDiffers && steps["cfg.menu.work.ci"].question == Question::kDiffers, "a row that was edited here is asked about together with its group");
  steps = plan(all, {"cfg.menu.work"}, [&](EntryPlanInput* input) {
    input->notes["cfg.menu.work"].answer = EntryAnswer{Hash(group), kEntryDeleted, input->records["cfg.menu.work"].seq, true};
  });
  Check(steps["cfg.menu.work"].action == Action::kSend && steps["cfg.menu.work"].value == group, "this computer's: the group is sent again");
  steps = plan(all, {"cfg.menu.work"}, [&](EntryPlanInput* input) {
    input->notes["cfg.menu.work"].answer = EntryAnswer{Hash(group), kEntryDeleted, input->records["cfg.menu.work"].seq, false};
  });
  Check(steps["cfg.menu.work"].action == Action::kRemove, "the others': the group goes, if the file lets it");
  steps = plan({{"cfg.menu.tab.archive", "{\"hidden\":true}"}, {"cfg.menu.user.jira", "{\"title\":\"J\"}"}, {"cfg.menu.user.jira.board", "{\"title\":\"B\"}"}}, {"cfg.menu.user.jira"});
  Check(steps["cfg.menu.user.jira"].action == Action::kRemove && steps["cfg.menu.user.jira.board"].synced, "an override is no group");
  steps = plan({{"cfg.rule.a", "{\"site\":\"a.b\"}"}, {"cfg.rule.a-b", "{\"site\":\"a.b\"}"}}, {"cfg.rule.a"});
  Check(steps["cfg.rule.a"].action == Action::kRemove, "and neither is a rule");
}

void TestArrivals() {
  const std::string key = "cfg.menu.work", rule = "cfg.rule.a", one = Hash("1"), two = Hash("2");
  const auto wrote = [&](const std::string& version) {
    EntryNotes notes;
    notes.id = std::string(32, 'a');
    notes.intents["menus.toml"] = EntryIntent{"", Hash("new"), ".crescent-tmp-0123456789abcdef", {{key, version}}, "", "13.35", "/config", "1.7"};
    return notes;
  };
  const auto step = [&](const std::string& here, const std::string& base) {
    EntryStep one_step;
    one_step.key = key;
    one_step.here = here;
    one_step.note.base = base;
    return one_step;
  };
  EntryNotes notes = wrote(one);
  Check(EntryArrived(notes, key, one) && !EntryArrived(notes, key, two), "a write that is not settled counts already");
  FinishEntryIntent("menus.toml", &notes);
  Check(EntryArrived(notes, key, one) && !EntryArrived(notes, key, two) && !EntryArrived(notes, "cfg.menu.other", one) && !EntryArrived(notes, rule, one), "what sync wrote has arrived");
  EntryNotes back;
  Check(ReadEntryNotes(WriteEntryNotes(notes), &back) == EntryNotesRead::kOk && back == notes, "the notes keep it");
  Check(WriteEntryNotes(EntryNotes()).find("arrived") == std::string::npos, "and are as they were where nothing arrived");
  for (const char* bad : {R"({"cfg.menu.work":1})", R"({"cfg.menu.work":""})", R"({"cfg.menu.work":"deleted"})", R"({"other":"unsure"})", "[]"}) {
    std::string text = WriteEntryNotes(notes);
    const size_t from = text.find("\"arrived\":") + 10;
    text.replace(from, text.find('}', from) + 1 - from, bad);
    Check(ReadEntryNotes(text, &back) == EntryNotesRead::kDamaged, std::string("no notes: ") + bad);
  }

  NoteEntryPlan({step(one, one)}, &notes);
  Check(EntryArrived(notes, key, one), "a plan that finds it as it came changes nothing");
  EntryNotes edited = notes;
  NoteEntryPlan({step(two, one)}, &edited);
  Check(!EntryArrived(edited, key, two) && !EntryArrived(edited, key, one), "one that was edited is this computer's");
  EntryNotes gone = notes;
  NoteEntryPlan({step("", one)}, &gone);
  Check(EntryArrived(gone, key, one), "one that is gone from the file only: it can be put back");
  NoteEntryPlan({step("", kEntryDeleted)}, &gone);
  Check(gone.arrived.empty(), "one that is gone everywhere is forgotten");
  EntryNotes removed = wrote(kEntryDeleted);
  removed.arrived[key] = one;
  FinishEntryIntent("menus.toml", &removed);
  Check(removed.arrived.empty(), "and so is one that sync took out");

  std::vector<std::string> left;
  EntryNotes moved = notes;
  moved.vault = "v";
  Check(BindEntryNotes(&moved, "other", "device", "/config", &left) && moved.entries.empty() && EntryArrived(moved, key, one), "another vault does not make it this computer's own");

  EntryNotes lost = notes;
  Check(CheckEntryNotes(EntryCheckpoint{std::string(32, 'b'), 3}, std::vector<std::string>{key, "cfg.menu.more", rule}, std::string(32, 'c'), &lost) == EntryNotesCheck::kLost, "lost notes");
  Check(EntryArrived(lost, key, two) && EntryArrived(lost, "cfg.menu.more", one) && lost.arrived.count(rule) == 0, "then every row counts as arrived");
  NoteEntryPlan({step(two, kEntryUnsure)}, &lost);
  Check(EntryArrived(lost, key, two) && !EntryArrived(lost, key, one), "as it is at the next plan, and not after an edit");

  EntryNotes only = notes;  // the vault was changed: where the node came from is known, and no base is
  only.entries.clear();
  Check(CheckEntryNotes(EntryCheckpoint{std::string(32, 'b'), 3}, std::vector<std::string>(), std::string(32, 'c'), &only) == EntryNotesCheck::kLost && EntryArrived(only, key, two),
        "nor is one forgotten that is not in the vault");

  EntryNotes distrusted = notes;
  DistrustEntryFile("menus.toml", {"cfg.menu.more"}, &distrusted);
  Check(EntryArrived(distrusted, key, two) && EntryArrived(distrusted, "cfg.menu.more", one), "two saves, and nobody knows the later");
  for (const auto& [now, arrived] : {std::pair(one, true), std::pair(two, false)}) {
    EntryNotes cut = wrote(one);
    SettleEntryIntent("menus.toml", Hash("text"), EntryCut::kNotKnown, {{key, now}}, &cut);
    Check(EntryArrived(cut, key, now) == arrived, "a write that was cut short, and the file has another text now");
  }
  EntryNotes not_made = wrote(one);
  not_made.arrived[key] = two;
  SettleEntryIntent("menus.toml", Hash("text"), EntryCut::kNotMade, {{key, two}}, &not_made);
  Check(EntryArrived(not_made, key, two) && !EntryArrived(not_made, key, one), "one that was not made leaves what was");
}

using Texts = std::map<std::string, std::string>;  // a file: row key -> canonical value

struct Crash {};
const char kFolder[] = "/config";
// Half of the runs are over menu nodes: a group, two rows in it and a node beside it. There the group that would go while something in it stays is asked about, and where each version of the
// file came from has to be known.
bool g_menus = false;
std::string FileInRun() { return g_menus ? "menus.toml" : "layout.toml"; }

struct HubEntry {
  int device = 0;
  int64_t base_seq = 0;
  std::string key, version, attempt;  // kEntryDeleted for a deletion
  Json row;
  bool dropped = false;  // the state was full: every computer drops it
  bool back = false;     // it was taken back: it still uses its number, and has no effect
};
struct Row {
  Json value;
  std::string version;
  int64_t seq = 0;
  int device = 0;
  // What the replica says of the versions before (entry_rows.h), written out a second time: every writer had seen all of them; else the ones that are known to have been seen, 8 at most.
  bool whole = false;
  std::vector<std::string> seen;
};

// One file: its entries, and what the referee knows of it.
struct Paper : Texts {
  int id = 0;                                // which file it is: every save makes another one (a program that writes into the same file changes its time)
  int save = 0;                              // the last of the person's saves that it holds, with what arrived since; 0: none
  std::map<std::string, std::string> truth;  // while it is beside: what Computer::truth is when it has the name
  bool stray = false;                        // no notes ever named it
};
std::string FileId(const Paper& paper) { return std::to_string(paper.id) + ".0"; }

std::string TextOf(const Texts& file) {
  std::string text = "file\n";
  for (const auto& [key, value] : file) text += key + "=" + value + "\n";
  return text;
}
std::string HashOf(const std::optional<Texts>& file) { return file ? Hash(TextOf(*file)) : std::string(); }

const std::vector<std::string>& Keys() {
  static const std::vector<std::string>* const keys = new std::vector<std::string>{"cfg.panel.a", "cfg.panel.b", "cfg.panel.c", "cfg.panel.d"};
  static const std::vector<std::string>* const menus = new std::vector<std::string>{"cfg.menu.a", "cfg.menu.a.b", "cfg.menu.a.c", "cfg.menu.d"};
  return g_menus ? *menus : *keys;
}
// An older build does not know the field "b", nor the last key. A value with "!" is a mistake for every build.
bool Knows(int build, const std::string& key) { return build > 0 || key != Keys().back(); }
bool Reads(int build, const std::string& value) { return value.find('!') == std::string::npos && (build > 0 || value.find("\"b\"") == std::string::npos); }

const char kHere[] = "here";
constexpr int kStranger = 99;  // the device of a computer that is not simulated, only its commands

// What a row counts for (SPEC 6.8), written out a second time.
int64_t BytesOf(const std::string& key, const Json& row) { return static_cast<int64_t>(key.size() + CanonicalJson(row).size() + 3 + 32); }

struct Computer {
  int id = 0, build = 1;
  // On the disk.
  std::optional<Paper> file;            // the config file; none: it is not there
  std::map<std::string, Paper> beside;  // the files beside it, by name
  std::optional<std::string> notes_file;
  std::vector<std::string> old_notes;         // what a copy of the disk from before would bring back
  std::optional<EntryCheckpoint> checkpoint;  // in another file
  std::vector<HubEntry> queue;
  std::map<std::string, Row> rows;
  int64_t cursor = 0;
  bool all_read = true;                    // every write since the vault began, by this disk: a row it has none of is new then
  std::map<std::string, int64_t> numbers;  // rows whose number was not kept at a restart: the one of the state they were loaded with, or 0, until they are written again
  // In memory.
  bool running = false;
  EntryNotes notes;
  std::string saved;
  struct Mail {
    EntryStep step;
    std::string attempt;
    bool queued;
  };
  std::vector<Mail> mail;  // answers to commands that were not read yet
  // The referee's: what this computer's file and the vault really had in common last, whatever the notes say; kHere when only that both had the entry. A plan to send is no agreement:
  // only a command that was made (`made`) counts, and that history outlives a restart.
  std::map<std::string, std::string> truth;
  // Every save of the person's that they have not replaced themselves. Each must be in the file, beside it with notes that name it, or in saves/ (`set_aside`), whatever stops and fails.
  std::set<int> saves, set_aside;
  std::set<std::string> orphans;  // files beside whose notes were lost
  std::set<std::string> doubt;    // entries that differ between two saves of which nobody knows the later: they stay unsure until the person or the vault says
  struct Said {
    EntryAnswer answer;
    int64_t seq;  // the number the row really had when the person looked at it
  };
  std::map<std::string, Said> answers;
  std::map<std::string, int> edits;                // counts what the person did to an entry
  struct Made {
    std::string attempt, version, over;
    int64_t over_seq, noted_seq;  // the row's, and what the notes were given for it
    int edits;
    int64_t bytes;  // the most the state has held since
    bool told;      // the notes on the disk say that it was made. Without that, also for a second try that was noted and not made, it may be sent once more
    bool back;      // it was taken back, so it is sent once more if the row is still as it was
  };
  std::map<std::string, Made> made;  // the last command
  std::map<std::string, std::pair<std::string, int>> came;  // what sync wrote into the file last, by entry, and `edits` then
  // Over the real transport only.
  std::set<std::string> taken_back;  // entries whose last command was taken back
  struct Line {
    int lose_at = -1, seen = 0;  // the request that is lost, counted from the start of the call
    Net::Fate fate = Net::Fate::kPass;
    bool stops = false;       // the computer stops at that request
    std::optional<Json> disk;  // it stopped, with this on the disk
    std::function<void(const HttpRequest&)> watch;
  } line;
};

class World {
 public:
  // `net`: the real vault; none: the model of it.
  World(unsigned seed, int computers, bool old_build, std::shared_ptr<Net> net = nullptr) : random_(seed), seed_(seed), net_(std::move(net)) {
    for (int i = 0; i < computers; ++i) {
      Computer computer;
      computer.id = i;
      computer.build = old_build && i == 0 ? 0 : 1;
      computers_.push_back(std::move(computer));
    }
    if (!net_) return;
    first_ = seed % 4 == 0 ? 0 : 1;  // now and then one of them is the Hub's own computer
    base_ = net_->Head();
    const EntryVaultSize size = net_->Vault(0).size;
    other_ = size.state_bytes - size.entry_bytes;
    for (Computer& computer : computers_) {
      if (!IsHub(computer)) net_->computers[At(computer)].tap = [this, id = computer.id](const HttpRequest& request) { return Tap(computers_[static_cast<size_t>(id)], request); };
    }
  }

  void Run() {
    for (int turn = 0; turn < 160; ++turn) {
      Computer& computer = computers_[Pick(computers_.size())];
      switch (Pick(15)) {
        case 12:
          Stranger();
          break;
        case 13:
          ReadMail(computer);
          break;
        case 14:
          if (Chance(15)) LoseNotes(computer);
          break;
        case 0: case 1: case 2:
          PersonEdits(computer);
          break;
        case 3:
          PersonAnswers(computer);
          break;
        case 4:
          if (Chance(30)) away_ = !away_;
          if (Chance(20)) refuses_ = !refuses_;
          Fill();
          if (net_ && Chance(25)) Compact();
          break;
        case 5:
          Deliver(computer);
          break;
        case 6:
          if (Chance(30)) Restart(computer);
          break;
        default:
          crash_in_ = Chance(35) ? static_cast<int>(Pick(14)) : -1;
          vague_ = Chance(20);
          TryPass(computer);
          crash_in_ = -1;
          vague_ = false;
          break;
      }
      FindSaves(computer);
    }
    Rest();
    if (net_) AllTheSame();
  }

  int commands = 0, writes = 0, questions = 0, crashes = 0, lates = 0, drops = 0, put_backs = 0, settles = 0, unproven = 0, held_first = 0, rewrites = 0, losses = 0, late_answers = 0, both_kept = 0, too_full = 0, arrivals = 0, groups_asked = 0;
  int refusals = 0, lost_requests = 0, stops = 0, snapshots = 0, older_builds = 0, waited = 0, taken_back = 0, taken_at_once = 0;

 private:
  size_t Pick(size_t n) { return static_cast<size_t>(random_() % n); }
  bool Chance(unsigned percent) { return random_() % 100 < percent; }
  void Say(bool ok, const Computer& computer, const std::string& key, const std::string& what) const {
    ++g_checks;
    if (!ok) {
      --g_checks;
      Check(false, "seed " + std::to_string(seed_) + ", computer " + std::to_string(computer.id) + ", " + key + ": " + what);
    }
  }
  // With CRESCENT_TRACE set, what happened, for a run with one seed.
  static void Trace(const std::string& what, const Computer& computer, const std::string& more) {
    static const bool on = std::getenv("CRESCENT_TRACE") != nullptr;
    if (!on) return;
    std::fprintf(stderr, "%d %s %s | file %s", computer.id, what.c_str(), more.c_str(), computer.file ? "" : "none ");
    for (const auto& [key, value] : computer.file.value_or(Paper())) std::fprintf(stderr, "%s=%.6s ", key.c_str(), Hash(value).c_str());
    std::fprintf(stderr, "| rows ");
    for (const auto& [key, row] : computer.rows) std::fprintf(stderr, "%s=%.6s#%d ", key.c_str(), row.version.c_str(), static_cast<int>(row.seq));
    std::fprintf(stderr, "| ");
    for (const auto& [key, note] : computer.notes.entries) std::fprintf(stderr, "%s:%.6s%s ", key.c_str(), note.base.c_str(), note.sent ? "+sent" : "");
    std::fprintf(stderr, "| true ");
    for (const auto& [key, version] : computer.truth) std::fprintf(stderr, "%s:%.6s ", key.c_str(), version.c_str());
    std::fprintf(stderr, "\n");
  }
  void Tick() {
    if (crash_in_ < 0) return;
    if (crash_in_-- == 0) throw Crash();
  }

  static std::string VersionIn(const std::optional<Texts>& file, const std::string& key) {
    if (!file) return std::string();
    const auto found = file->find(key);
    return found == file->end() ? std::string() : Hash(found->second);
  }
  static std::string RowVersion(const std::map<std::string, Row>& rows, const std::string& key) {
    const auto found = rows.find(key);
    return found == rows.end() ? std::string() : found->second.version;
  }
  // The row's number, as this computer knows it. 0 when there is no row, or it is not known.
  int64_t NumberOf(const Computer& computer, const std::string& key) const {
    const auto row = computer.rows.find(key);
    const auto number = computer.numbers.find(key);
    return row == computer.rows.end() ? 0 : number == computer.numbers.end() ? base_ + row->second.seq : number->second;
  }
  static bool SameState(const std::string& a, const std::string& b) { return a == b || ((a.empty() || a == kEntryDeleted) && (b.empty() || b == kEntryDeleted)); }

  // ---- The size ----
  // The vault holds other things too, and mostly there is room for them all. Now and then there is almost none, of the state or of what entries may take.
  void Fill() {
    if (net_) return;  // (16 MiB over a real Hub take a minute: entry_rows_test.cc fills one)
    other_ = 1000000;
    elsewhere_ = 0;
    if (Chance(35)) other_ = kStateBudget - Total(hub_rows_) - static_cast<int64_t>(Pick(400));
    if (Chance(25)) elsewhere_ = kMaxEntryVaultBytes - Total(hub_rows_) - static_cast<int64_t>(Pick(400)), other_ = std::min(other_, kStateBudget - 2 * kMaxEntryVaultBytes);
  }
  static int64_t Total(const std::map<std::string, Row>& rows) {
    int64_t bytes = 0;
    for (const auto& [key, row] : rows) bytes += BytesOf(key, row.value);
    return bytes;
  }
  int64_t Growth(const std::map<std::string, Row>& rows, const std::string& key, const Json& row) const {
    const auto now = rows.find(key);
    return BytesOf(key, row) - (now == rows.end() ? 0 : BytesOf(key, now->second.value));
  }
  bool Fits(const std::map<std::string, Row>& rows, const std::string& key, const Json& row) const {
    const int64_t growth = Growth(rows, key, row), entries = elsewhere_ + Total(rows);
    return growth <= 0 || (other_ + entries + growth <= kStateBudget && (row.Has("deleted") || entries + growth <= kMaxEntryVaultBytes));
  }

  // ---- The people ----
  // Whatever had the name is replaced by this file, and the person knows it.
  void Replace(Computer& computer, std::optional<Paper> file) {
    if (computer.file) computer.saves.erase(computer.file->save);
    computer.file = std::move(file);
    if (!computer.file) return;
    computer.file->id = computer.file->save = ++papers_;
    computer.saves.insert(papers_);
  }
  // The person saves an old text once more.
  void SaysAgain(Computer& computer, const std::optional<Paper>& text) {
    if (!text) return;
    for (const std::string& key : Keys()) computer.edits[key] += VersionIn(computer.file, key) != VersionIn(text, key);
    Replace(computer, text);
  }
  // No save of the person's is lost, or hidden: beside the file it counts only while the notes on the disk name it. (Where the notes were lost it stays in the folder, and nobody is told.)
  void FindSaves(const Computer& computer) {
    std::set<int> found = computer.set_aside;
    if (computer.file) found.insert(computer.file->save);
    EntryNotes notes;
    if (!computer.beside.empty() && computer.notes_file) ReadEntryNotes(*computer.notes_file, &notes);
    for (const auto& [name, paper] : computer.beside) {
      const auto intent = notes.intents.find(FileInRun());
      if (computer.orphans.count(name) || (intent != notes.intents.end() && intent->second.temp == name)) found.insert(paper.save);
    }
    for (const int save : computer.saves) Say(found.count(save) != 0, computer, "", "a save of the person's is gone, or hidden");
  }
  void PersonEdits(Computer& computer) {
    if (computer.file && Chance(2)) {  // the whole file goes
      for (const std::string& key : Keys()) ++computer.edits[key];
      return Replace(computer, std::nullopt);
    }
    const std::string key = Keys()[Pick(Keys().size())];
    if (!Knows(computer.build, key)) return;
    Replace(computer, computer.file.value_or(Paper()));
    ++computer.edits[key];
    Trace("edits", computer, key);
    if (Chance(20)) {
      computer.file->erase(key);
      return;
    }
    // A few values, so that people put old ones back and two computers make the same one.
    std::string value = "{\"a\":" + std::to_string(Pick(5));
    if (computer.build > 0 && Chance(20)) value += ",\"b\":1";
    if (Chance(5)) value += ",\"c\":\"!\"";
    if (Chance(25)) value += ",\"d\":\"" + std::string(100 * Pick(3), 'x') + "\"";
    (*computer.file)[key] = value + "}";
  }
  void PersonAnswers(Computer& computer, unsigned percent = 60) {
    if (!computer.running) return;
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), InputOf(computer));
    for (const EntryStep& step : steps) {
      if (step.question == Question::kNone || !Chance(percent)) continue;
      const EntryAnswer answer{step.here, step.record, step.record_seq, Chance(50)};
      computer.notes.entries[step.key].answer = answer;
      computer.answers[step.key] = {answer, computer.rows.count(step.key) ? computer.rows[step.key].seq : 0};
      ++computer.edits[step.key];
      ++questions;
    }
    Save(computer);
  }

  // Whether the person said this, for the write of the row that is there.
  static bool SaidSo(const Computer& computer, const EntryStep& step, const std::string& here, bool use_here) {
    const auto said = computer.answers.find(step.key);
    const auto row = computer.rows.find(step.key);
    return said != computer.answers.end() && row != computer.rows.end() && said->second.answer.here == here && said->second.answer.record == step.record && said->second.answer.use_here == use_here &&
           said->second.seq == row->second.seq;
  }

  // ---- The Hub ----
  void Append(HubEntry entry) {
    entry.dropped = entry.back || (Growth(hub_rows_, entry.key, entry.row) > 0 && other_ + elsewhere_ + Total(hub_rows_) + Growth(hub_rows_, entry.key, entry.row) > kStateBudget);
    drops += entry.dropped && !entry.back;
    journal_.push_back(entry);
    const int64_t seq = static_cast<int64_t>(journal_.size());
    if (!entry.dropped) Remember(entry, seq);
    const auto row = hub_rows_.find(entry.key);
    Land(entry, seq, row == hub_rows_.end() ? 0 : row->second.seq, true, &hub_rows_);
    if (net_ && IsHub(computers_[0])) Arrive(computers_[0]);  // the Hub's computer reads what its Hub was sent
  }
  // The referee's own story of a row: of each write, every version that its writer's row came from, over writers who had each seen the one before. It is told from the numbers of the
  // journal alone, and is exact where a replica only knows less.
  struct Write {
    int64_t seq;
    int device;
    std::string version;
    std::set<std::string> behind;
  };
  void Remember(const HubEntry& entry, int64_t seq) {
    std::vector<Write>& writes = story_[entry.key];
    Write write{seq, entry.device, entry.version, {}};
    const auto had = std::find_if(writes.rbegin(), writes.rend(), [&entry](const Write& one) { return one.seq <= entry.base_seq || one.device == entry.device; });
    if (had != writes.rend()) {
      write.behind = had->behind;
      write.behind.insert(had->version);
    }
    writes.push_back(std::move(write));
  }
  // Whoever wrote the row that is there had this version before them.
  bool HadSeen(const std::string& key, const Row& row, const std::string& version) const {
    const std::vector<Write>& writes = story_.at(key);
    const auto write = std::find_if(writes.begin(), writes.end(), [&row](const Write& one) { return one.seq == row.seq; });
    return write != writes.end() && (write->version == version || write->behind.count(version) != 0);
  }
  // Another computer of the person's, which sees every row when it writes: it writes another value and then the one from before, so the row is as it was under a new number. Or it writes a new
  // row. Now and then its command waited, and it had seen nothing since it was here last: no build of this one looks at it again, as an older one would not.
  void Stranger() {
    const bool late = !resting_ && Chance(30);
    const std::string key = Keys()[Pick(Keys().size())];
    const auto now = hub_rows_.find(key);
    std::vector<std::string> values = {"{\"a\":" + std::to_string(Pick(5)) + "}"};
    if (now != hub_rows_.end()) {
      const Json* old = now->second.value.Get("value");
      if (!old) return;
      if (!late) values.push_back(CanonicalJson(*old));
      rewrites += !late;
    } else if (Chance(50)) {
      return;
    }
    for (const std::string& value : values) {
      if (net_) Say((late || Level(net_->OldSync())) && net_->OldWrites({entry_test::Put(key, *EntryRow(value))}) && Level(net_->OldSync()), computers_[0], key, "the older computer writes a row");
      HubEntry entry;
      entry.device = kStranger;
      entry.base_seq = late ? stranger_cursor_ : static_cast<int64_t>(journal_.size());
      entry.key = key;
      entry.version = Hash(value);
      entry.row = *EntryRow(value);
      Append(std::move(entry));
      stranger_cursor_ = static_cast<int64_t>(journal_.size());
    }
  }
  // `number`: the row's last write, as this replica knows it.
  static void Land(const HubEntry& entry, int64_t seq, int64_t number, bool all_read, std::map<std::string, Row>* rows) {
    if (entry.dropped) return;
    const bool first = rows->count(entry.key) == 0;
    Row& row = (*rows)[entry.key];
    auto forget = [&row](const std::string& version) { row.seen.erase(std::remove(row.seen.begin(), row.seen.end(), version), row.seen.end()); };
    if (first) {
      row.whole = all_read;
    } else if (number > entry.base_seq && row.device != entry.device) {
      row.whole = false;
      row.seen.clear();
    } else if (!row.whole) {
      forget(row.version);
      row.seen.push_back(row.version);
    }
    forget(entry.version);
    if (row.seen.size() > 8) row.seen.erase(row.seen.begin());
    row.value = entry.row;
    row.version = entry.version;
    row.seq = seq;
    row.device = entry.device;
  }
  // The commands of a computer that it has not seen in the journal: those that did not leave, and those that arrived since it looked.
  std::vector<HubEntry> Pending(const Computer& computer) const {
    std::vector<HubEntry> pending = computer.queue;
    for (size_t i = static_cast<size_t>(computer.cursor); i < journal_.size(); ++i) {
      if (journal_[i].device == computer.id) pending.push_back(journal_[i]);
    }
    return pending;
  }
  int64_t KnownNumber(const Computer& computer, const std::string& key) const {
    const auto row = computer.rows.find(key);
    const auto number = computer.numbers.find(key);
    if (row == computer.rows.end()) return 0;
    return net_ && number != computer.numbers.end() ? number->second - base_ : row->second.seq;
  }
  // After a pull and before the queue is sent: a command whose row was written since, that has no room any more, or whose name was lost, is taken back.
  void SettleQueue(Computer& computer) {
    for (HubEntry& entry : computer.queue) {
      if (entry.back || (entry.attempt != "?" && KnownNumber(computer, entry.key) <= entry.base_seq && Fits(computer.rows, entry.key, entry.row))) continue;
      entry.back = true;
      if (const auto made = computer.made.find(entry.key); made != computer.made.end()) made->second.back = true;
      computer.taken_back.insert(entry.key);
      ++taken_back;
      Trace("takes back", computer, entry.key + " " + entry.version.substr(0, 6));
    }
  }
  bool Pull(Computer& computer) {
    if (net_) return RealSync(computer, false);
    if (away_) return false;
    Arrive(computer);
    return true;
  }
  // The Hub has only the state it was compacted with.
  void TakeSnapshot(Computer& computer) {
    computer.rows = compacted_rows_;
    computer.cursor = compacted_;
    computer.numbers.clear();
    ForgetStories(computer);
    ++snapshots;
  }
  // The journal up to its head, as far as the replica reads it.
  void Arrive(Computer& computer) {
    if (computer.cursor < compacted_) TakeSnapshot(computer);
    for (; computer.cursor < static_cast<int64_t>(journal_.size()); ++computer.cursor) {
      const HubEntry& entry = journal_[static_cast<size_t>(computer.cursor)];
      Land(entry, computer.cursor + 1, KnownNumber(computer, entry.key), computer.all_read, &computer.rows);
      if (entry.dropped) continue;
      computer.numbers.erase(entry.key);
      computer.taken_back.erase(entry.key);
    }
  }
  void ForgetStories(Computer& computer) const {
    computer.all_read = false;
    for (auto& [key, row] : computer.rows) {
      computer.numbers[key] = base_ + computer.cursor;
      row.device = -1;
      row.whole = false;
      row.seen.clear();
    }
  }
  bool Deliver(Computer& computer) {
    if (net_) return RealSync(computer, true);
    if (away_ || refuses_) return false;
    Arrive(computer);
    SettleQueue(computer);
    if (!resting_ && !computer.queue.empty() && Chance(30)) Stranger();  // between that look and the arrival
    LandAll(computer);
    return true;
  }
  void LandAll(Computer& computer) {
    for (; !computer.queue.empty(); computer.queue.erase(computer.queue.begin())) {
      const HubEntry entry = computer.queue.front();
      const auto row = hub_rows_.find(entry.key);
      if (row != hub_rows_.end() && row->second.seq > entry.base_seq && row->second.device != entry.device) ++lates;
      Append(entry);
      const bool dropped = journal_.back().dropped;
      if (!dropped) {
        computer.truth[entry.key] = entry.version;
        for (auto& [name, paper] : computer.beside) paper.truth[entry.key] = entry.version;
      }
      Trace(dropped ? "dropped" : "landed", computer, entry.key + " " + entry.version.substr(0, 6));
    }
  }

  // ---- The same over the real thing ----
  size_t At(const Computer& computer) const { return static_cast<size_t>(computer.id + first_); }
  bool IsHub(const Computer& computer) const { return At(computer) == 0; }
  static bool Level(const Json& synced) {
    const Json* complete = synced.Get("complete");
    return entry_test::Ok(synced) && complete && complete->is_bool() && complete->as_bool();
  }
  // Asked before each request of a joined computer. What arrives, and whose answer comes back, is what the model does.
  Net::Fate Tap(Computer& computer, const HttpRequest& request) {
    Computer::Line& line = computer.line;
    if (line.disk) return Net::Fate::kLostBefore;
    if (line.watch) line.watch(request);
    const bool ops = request.target.rfind("/v2/ops", 0) == 0, sends = ops && request.method == "POST";
    if (sends) SettleQueue(computer);  // on what the pull before it brought, and whatever becomes of this request
    Net::Fate fate = away_ || (refuses_ && sends) ? Net::Fate::kLostBefore : Net::Fate::kPass;
    if (line.seen++ == line.lose_at && fate == Net::Fate::kPass) {
      fate = line.fate;
      ++lost_requests;
      if (line.stops) line.disk = net_->computers[At(computer)].store->Dump();
    }
    if (fate == Net::Fate::kLostBefore) return fate;
    if (sends) LandAll(computer);
    // A cursor that is before the compaction gets a refusal, then the snapshot, and then the rest.
    if (fate == Net::Fate::kPass && ops && !sends && computer.cursor >= compacted_) Arrive(computer);
    if (fate == Net::Fate::kPass && request.target.rfind("/v2/bootstrap", 0) == 0) TakeSnapshot(computer);
    return fate;
  }
  void Faults(Computer& computer, unsigned lose, unsigned stop) {
    computer.line.seen = 0;
    computer.line.lose_at = Chance(lose + stop) ? static_cast<int>(Pick(6)) : -1;
    computer.line.fate = Chance(50) ? Net::Fate::kLostBefore : Net::Fate::kLostAfter;
    computer.line.stops = Pick(lose + stop + 1) < stop;
  }
  bool RealSync(Computer& computer, bool push) {
    if (IsHub(computer)) {
      LandAll(computer);
      Arrive(computer);
      Say(net_->Sync(0), computer, "", "the Hub's computer is level");
      return true;
    }
    if (resting_) {
      computer.line.lose_at = -1;
    } else {
      Faults(computer, 10, 0);
    }
    const bool level = push ? net_->Sync(At(computer)) : net_->Pull(At(computer));
    const bool whole = !away_ && !(refuses_ && push && !computer.queue.empty()) && computer.line.lose_at < 0;
    Say(level || !whole, computer, "", "a sync with nothing in its way");
    computer.line.lose_at = -1;
    return level;
  }
  bool RealCommand(Computer& computer, const EntryPlanInput& input, const EntryStep& step, const std::string& attempt) {
    std::string args;
    Say(EntryCommandArguments(step, net_->VaultId(), attempt, &args), computer, step.key, "the step has a command");
    Tick();
    bool made = false;
    // The moment it is made is between two requests: the replica says so at the next one.
    auto look = [&] {
      if (made) return;
      const EntryVault vault = net_->Vault(At(computer));
      const auto record = vault.records.find(step.key);
      if (record == vault.records.end() || record->second.waiting != attempt) return;
      made = true;
      Say(RefusalOf(computer, step).empty(), computer, step.key, "it was made, and had to be refused: " + RefusalOf(computer, step));
      Queue(computer, input, step, attempt);
    };
    EntryCommandResult result;
    if (IsHub(computer)) {
      LandAll(computer);
      Arrive(computer);
      const std::string refusal = RefusalOf(computer, step);
      result = ReadEntryCommandAnswer(net_->Text(0, "entryCommand", args));
      Say(result.made == refusal.empty() && result.error == refusal && result.confirmed == refusal.empty(), computer, step.key, "the Hub's computer answers " + result.error + ", and not " + refusal);
      if (refusal.empty()) {
        Queue(computer, input, step, attempt);
        LandAll(computer);
        Arrive(computer);
        made = true;
      }
    } else {
      if (resting_) {
        computer.line.lose_at = -1;
      } else {
        Faults(computer, 25, crash_in_ >= 0 ? 40 : 0);
      }
      const bool faulty = computer.line.lose_at >= 0;
      computer.line.watch = [&](const HttpRequest& request) {
        look();
        if (resting_ || request.target.rfind("/v2/ops", 0) != 0) return;
        if (request.method != "POST") return made && Chance(40) ? Stranger() : void();  // before the pull that comes right before it is sent
        if (!Chance(20)) return;
        if (Chance(50)) return Stranger();  // somebody is faster
        Computer& other = computers_[Pick(computers_.size())];
        if (other.id != computer.id) Deliver(other);
      };
      result = ReadEntryCommandAnswer(net_->Text(At(computer), "entryCommand", args));
      computer.line.watch = nullptr;
      computer.line.lose_at = -1;
      if (computer.line.disk) {
        ++stops;
        throw Crash();
      }
      look();
      const auto is_back = [&attempt](const HubEntry& entry) { return entry.attempt == attempt && entry.back; };
      if (made && (std::any_of(computer.queue.begin(), computer.queue.end(), is_back) || std::any_of(journal_.begin(), journal_.end(), is_back))) {
        made = false;
        ++taken_at_once;
        Say(result.made == false && result.error == "STALE_RECORD", computer, step.key, "it was taken back before it left: " + result.error);
        ++refusals;
        Tick();
        return false;
      }
      Say(result.made == made, computer, step.key, "the answer says whether it was made: " + result.error);
      if (made) {
        waited += !result.confirmed;
        Say(result.confirmed == Pending(computer).empty() || faulty, computer, step.key, "the answer says whether it is back");
      } else if (result.error == "NOT_CONNECTED") {
        Say(away_ || faulty, computer, step.key, "it could not reach the Hub, with nothing in its way");
      } else {
        Say(result.error == RefusalOf(computer, step), computer, step.key, "refused for " + result.error + ", and not for " + RefusalOf(computer, step));
      }
    }
    refusals += !made;
    Tick();
    return made;
  }
  // Everything is compacted away, behind computers that have been silent for too long.
  void Compact() {
    if (IsHub(computers_[0])) {
      LandAll(computers_[0]);
      Arrive(computers_[0]);
    }
    Say(net_->Compact(), computers_[0], "", "the journal is compacted");
    compacted_ = static_cast<int64_t>(journal_.size());
    compacted_rows_ = hub_rows_;
  }
  // The computer's disk is opened again, and now and then by an older build before.
  void Reopen(Computer& computer) {
    const size_t at = At(computer);
    if (computer.line.disk) net_->computers[at].store->Load(*computer.line.disk);
    computer.line = Computer::Line();
    if (!IsHub(computer) && Chance(25)) {
      net_->computers[at].replica.reset();
      std::unique_ptr<DeviceCore> core;
      std::unique_ptr<HubClient> client;
      net_->OpenBare(net_->computers[at].store.get(), &core, &client);
      const bool writes = computer.cursor < static_cast<int64_t>(journal_.size());
      Say(Level(client->Sync(false)), computer, "", "an older build pulls");
      Arrive(computer);
      if (writes) {  // else it left the disk as it was, and everything is known still
        ForgetStories(computer);
        computer.taken_back.clear();
        for (HubEntry& entry : computer.queue) entry.attempt = "?";
        ++older_builds;
      }
    }
    Say(net_->Open(at), computer, "", "it opens again");
    InputOf(computer);  // which compares
  }
  // What the replica says is what the model says, and it is what the plan is made from.
  void Compare(const Computer& computer, EntryPlanInput* input) const {
    const EntryVault vault = net_->Vault(At(computer), computer.notes.entries);
    Say(net_->Head() == base_ + static_cast<int64_t>(journal_.size()), computer, "", "the journal has every command once");
    Say(vault.size.entry_bytes == input->size.entry_bytes && vault.size.state_bytes == input->size.state_bytes, computer, "", "the sizes");
    for (const std::string& key : Keys()) {
      const auto real = vault.records.find(key);
      const auto model = input->records.find(key);
      if (real == vault.records.end() || model == input->records.end()) {
        Say(real == vault.records.end() ? model == input->records.end() : !Knows(computer.build, key), computer, key, "both have a record of it");
        continue;
      }
      EntryRecord told = real->second;
      EntryRecord& record = model->second;
      Say(told.kind == record.kind && told.version == record.version && told.value == record.value && told.bytes == record.bytes && told.seq == record.seq, computer, key,
          "the row: " + std::to_string(told.seq) + " and " + std::to_string(record.seq) + ", " + told.version + " and " + record.version);
      Say(told.waiting == record.waiting, computer, key, "what waits: " + told.waiting.value_or("none") + " and " + record.waiting.value_or("none"));
      Say(told.unseen == record.unseen && told.seen == record.seen, computer, key, "what is known of the versions before");
      Say(told.taken_back == record.taken_back, computer, key, "whether the last command was taken back");
      record = std::move(told);
    }
  }
  void AllTheSame() {
    Say(Level(net_->OldSync()) && net_->Sync(0), computers_[0], "", "all are level");
    const std::string hash = net_->HashOf(0);
    Say(!hash.empty() && entry_test::S(net_->old_core->StateHash(false), "hash") == hash, computers_[0], "", "the older computer has kept every row as it is");
    for (Computer& computer : computers_) {
      Pull(computer);
      Say(net_->HashOf(At(computer)) == hash, computer, "", "the same state");
    }
    Say(net_->broken.empty(), computers_[0], "", net_->broken);
    net_->broken.clear();
  }

  // ---- The computer ----
  void Save(Computer& computer, const std::function<void()>& on_disk = [] {}) {
    if (WriteEntryNotes(computer.notes) == computer.saved) return on_disk();
    ++computer.notes.count;
    const std::string text = WriteEntryNotes(computer.notes);
    if (text.empty()) Check(false, "the notes can be written");
    Tick();
    computer.old_notes.push_back(text);
    computer.notes_file = text;
    computer.saved = text;
    on_disk();
    Tick();
    computer.checkpoint = EntryCheckpoint{computer.notes.id, computer.notes.count};
  }
  void ReadMail(Computer& computer) {
    if (!computer.running || computer.mail.empty()) return;
    const size_t at = Pick(computer.mail.size());
    const Computer::Mail mail = computer.mail[at];
    if (!Chance(30)) computer.mail.erase(computer.mail.begin() + static_cast<std::ptrdiff_t>(at));  // else it comes once more
    const EntryNotes before = computer.notes;
    NoteEntrySent(mail.step, mail.attempt, mail.queued, &computer.notes);
    late_answers += before == computer.notes;
    Save(computer);
  }
  // The notes are gone, or are the ones of some time ago; or what is kept elsewhere is gone.
  void LoseNotes(Computer& computer) {
    if (!computer.checkpoint || !computer.notes_file) return;
    ++losses;
    Trace("loses the notes of", computer, "");
    Restart(computer);
    EntryNotes left;
    const size_t way = Pick(3);
    if (way == 0) {
      computer.notes_file.reset();
    } else if (way == 1) {
      ReadEntryNotes(computer.old_notes[Pick(computer.old_notes.size())], &left);
      if (left.id == computer.checkpoint->id && left.count >= computer.checkpoint->count) return;
      computer.notes_file = WriteEntryNotes(left);
    } else {
      ReadEntryNotes(*computer.notes_file, &left);
      computer.checkpoint.reset();
    }
    for (const auto& [name, paper] : computer.beside) {
      if (left.intents.empty() || left.intents.begin()->second.temp != name) computer.orphans.insert(name);  // no notes name it any more: it stays on the disk for good
    }
    computer.doubt.clear();  // what there is a row or a note of is unsure all the same
    for (auto& [key, made] : computer.made) made.told = false;
    // That an entry was here which never had a row, only the notes knew. The next look notes it again if it is still here.
    const std::vector<HubEntry> pending = Pending(computer);
    auto forget = [&](std::map<std::string, std::string>* truth) {
      for (auto entry = truth->begin(); entry != truth->end();) {
        const bool sent = std::any_of(pending.begin(), pending.end(), [&entry](const HubEntry& one) { return one.key == entry->first && !one.back; });
        const bool known = sent || computer.rows.count(entry->first) || left.entries.count(entry->first);
        entry = known ? std::next(entry) : truth->erase(entry);
      }
    };
    forget(&computer.truth);
    for (auto& [name, paper] : computer.beside) forget(&paper.truth);
  }
  void Restart(Computer& computer) {
    computer.running = false;
    computer.notes = EntryNotes();
    computer.saved.clear();
    computer.mail.clear();
    if (net_) return Reopen(computer);
    // The numbers are kept beside the state, or the rows get the one of the state they were loaded with, or a careless caller has none.
    const size_t way = Pick(3);
    if (way == 0) return;
    for (const auto& [key, row] : computer.rows) computer.numbers[key] = way == 1 ? computer.cursor : 0;
  }
  EntryPlanInput InputOf(const Computer& computer) const {
    EntryPlanInput input;
    input.usable = true;
    if (computer.file) {
      for (const auto& [key, value] : *computer.file) {
        if (Knows(computer.build, key)) input.here[key] = EntryHere{value, Reads(computer.build, value) ? "" : kEntryHasMistake};
      }
    }
    input.size.entry_bytes = elsewhere_ + Total(computer.rows);
    input.size.state_bytes = other_ + input.size.entry_bytes;
    for (const auto& [key, row] : computer.rows) {
      if (!Knows(computer.build, key)) continue;
      EntryRecord record = ReadEntryRow(Crypto(Provider().table()), key, row.value, "all");
      record.seq = NumberOf(computer, key);
      if (!vague_ || net_) {
        if (row.whole) record.unseen.emplace();
        record.seen = {row.seen.begin(), row.seen.end()};
      }
      input.records[key] = std::move(record);
    }
    if (!vague_ || net_) {
      for (const auto& [key, note] : computer.notes.entries) {
        if (Knows(computer.build, key)) input.records[key];  // also one that has no row
      }
      for (auto& [key, record] : input.records) {
        record.waiting.emplace();
        if (net_ && record.kind == Kind::kNone) record.unseen.emplace();
      }
      for (const HubEntry& entry : Pending(computer)) {
        if (entry.back) continue;
        EntryRecord& record = input.records[entry.key];
        record.waiting = entry.attempt;
        if (net_ && record.kind == Kind::kNone) record.unseen.emplace();
      }
      for (auto& [key, record] : input.records) record.taken_back = computer.taken_back.count(key) != 0;
    }
    if (net_) Compare(computer, &input);
    for (auto& [key, record] : input.records) {
      if (record.kind == Kind::kLive && !Reads(computer.build, record.value)) record.kind = Kind::kUnsupported;
      if (record.kind == Kind::kUnsupported) record.version.clear();
      if (!vague_ || !net_) continue;
      record.waiting.reset();
      record.unseen.reset();
      record.seen.clear();
    }
    for (const auto& [key, note] : computer.notes.entries) {
      if (Knows(computer.build, key)) input.notes[key] = note;
    }
    return input;
  }

  // What entry_files.cc does, over maps.
  static bool IsFile(const Paper& paper, const std::string& hash, const std::string& file) { return HashOf(paper) == hash && FileId(paper) == file; }
  // The two change names, and with the text goes what it has in common with the vault.
  static void Exchange(Computer& computer, const std::string& temp) {
    Paper& other = computer.beside.at(temp);
    std::swap(*computer.file, other);
    other.truth = std::exchange(computer.truth, computer.file->truth);
  }
  void Settle(Computer& computer) {
    const auto found = computer.notes.intents.find(FileInRun());
    if (found == computer.notes.intents.end()) return;
    ++settles;
    const EntryIntent intent = found->second;
    const auto beside = computer.beside.find(intent.temp);
    const bool there = beside != computer.beside.end();
    auto is_new = [&intent](const Paper& paper) { return IsFile(paper, intent.to, intent.to_file); };
    auto is_save = [&] { return there && !is_new(beside->second) && !IsFile(beside->second, intent.from, intent.from_file); };
    if (is_save() && computer.file && is_new(*computer.file)) {
      Exchange(computer, intent.temp);  // a save that was displaced and not put back
      ++put_backs;
      Tick();
    }
    const EntryCut cut = there && is_new(beside->second) ? EntryCut::kNotMade : is_save() ? EntryCut::kAskAll : EntryCut::kNotKnown;
    std::map<std::string, std::string> here;
    if (computer.file) {
      for (const auto& [key, value] : *computer.file) here[key] = Hash(value);
    }
    if (cut == EntryCut::kAskAll) {  // two saves: both are kept
      ++both_kept;
      for (auto& [key, made] : computer.made) made.told = false;  // the notes forget the commands too, so each may be sent once more
      std::set<std::string> keys;
      for (const auto& [key, version] : here) keys.insert(key);
      for (const auto& [key, value] : beside->second) keys.insert(key);
      DistrustEntryFile(FileInRun(), keys, &computer.notes);
      Save(computer);
    }
    if (there) {
      const Paper moved = beside->second;
      computer.beside.erase(beside);
      const bool known = computer.orphans.erase(intent.temp) == 0;  // else notes from long ago came back
      if (cut == EntryCut::kAskAll) {
        Say(!known || !computer.saves.count(moved.save) || !computer.file || computer.saves.count(computer.file->save), computer, "", "a save was set aside, and there is no other one for it");
        for (const std::string& key : Keys()) {
          if (VersionIn(computer.file, key) != VersionIn(moved, key)) computer.doubt.insert(key);
        }
        computer.set_aside.insert(moved.save);
      }
      Tick();
    }
    SettleEntryIntent(FileInRun(), HashOf(computer.file), cut, here, &computer.notes);
    Save(computer, [&] {
      for (const auto& [key, version] : intent.entries) {
        const auto note = computer.notes.entries.find(key);
        if (note == computer.notes.entries.end() || note->second.base != version) continue;
        const bool has = SameState(VersionIn(computer.file, key), version);  // also when the person typed what was about to come
        Say(has || computer.truth[key] == version, computer, key, "the notes are certain of what never was");
        if (has) computer.truth[key] = version;
      }
    });
  }

  void WriteFile(Computer& computer, const std::optional<Paper>& seen, const std::vector<EntryStep>& steps) {
    Paper next = seen.value_or(Paper());
    next.truth = computer.truth;
    EntryIntent intent;
    for (const EntryStep& step : steps) {
      if (step.action == Action::kTake) {
        next[step.key] = step.value;
        intent.entries[step.key] = Hash(step.value);
      } else if (step.action == Action::kRemove) {
        next.erase(step.key);
        intent.entries[step.key] = kEntryDeleted;
      }
    }
    if (intent.entries.empty()) return;
    for (const auto& [key, version] : intent.entries) next.truth[key] = version;
    if (!resting_ && Chance(10)) PersonEdits(computer);  // a save between the look and the write
    if (!resting_ && Chance(3)) SaysAgain(computer, seen);
    char temp[40];
    std::snprintf(temp, sizeof(temp), ".crescent-tmp-%016x", static_cast<unsigned>(++papers_));
    next.id = papers_;
    next.stray = true;
    computer.beside[temp] = next;
    intent.from = HashOf(seen);
    intent.to = HashOf(next);
    intent.temp = temp;
    intent.from_file = computer.file ? FileId(*computer.file) : std::string();
    intent.to_file = FileId(next);
    intent.folder = kFolder;
    computer.notes.intents[FileInRun()] = intent;
    // A stop before the notes name it: it stays on the disk, and nothing ever looks at it (a known limit: no file is removed for its name).
    Save(computer, [&] { computer.beside[temp].stray = false; });
    auto give_up = [&] {
      computer.beside.erase(temp);
      Tick();
      computer.notes.intents.erase(FileInRun());
      Save(computer);
    };
    if (!resting_ && Chance(3)) SaysAgain(computer, seen);
    if (HashOf(computer.file) != intent.from) return give_up();
    const int judged = computer.file ? computer.file->id : 0;
    computer.beside[temp].save = computer.file ? computer.file->save : 0;  // it has that text, but for what arrived
    if (!resting_ && Chance(10)) PersonEdits(computer);  // and one after the last look
    if (!resting_ && Chance(3)) SaysAgain(computer, seen);
    if (computer.file.has_value() != seen.has_value()) return give_up();  // it is gone, or one appeared: a new one never replaces it
    const bool as_judged = !computer.file || computer.file->id == judged;
    if (as_judged) {
      for (const EntryStep& step : steps) {
        if (step.action != Action::kTake && step.action != Action::kRemove) continue;
        const std::string was = VersionIn(computer.file, step.key);
        const bool said = SaidSo(computer, step, was, false);
        const auto row = computer.rows.find(step.key);
        const bool lost = !HadSeen(step.key, row->second, was.empty() ? std::string(kEntryDeleted) : was) && computer.truth[step.key] != "";
        Say(said || (SameState(was, computer.truth[step.key]) && !lost), computer, step.key, "a change of the person's was replaced without a question");
      }
    }
    if (computer.file) {
      Exchange(computer, temp);
    } else {
      computer.file = computer.beside[temp];
      computer.truth = computer.file->truth;
      computer.beside.erase(temp);
    }
    if (as_judged) {
      for (const auto& [key, version] : intent.entries) computer.came[key] = {version, computer.edits[key]};
    }
    Tick();
    if (!as_judged) {
      auto stop = [&] {  // here more often than elsewhere: a save is beside the file, or two are there
        if (!resting_ && Chance(20)) throw Crash();
      };
      stop();
      if (!resting_ && Chance(30)) PersonEdits(computer);  // one more, over the new text
      if (!resting_ && Chance(30)) SaysAgain(computer, Chance(70) ? seen : std::optional<Paper>(next));
      if (!computer.file) return Settle(computer);
      Exchange(computer, temp);
      stop();
      if (computer.beside[temp].id != next.id) Exchange(computer, temp);  // the later save keeps the name
      Tick();
      return Settle(computer);
    }
    computer.beside.erase(temp);
    ++writes;
    Trace("wrote", computer, "");
    Tick();
    FinishEntryIntent(FileInRun(), &computer.notes);
    Save(computer);
  }

  // The `entryCommand` of docs 1.4: why it is refused, right after a pull.
  std::string RefusalOf(const Computer& computer, const EntryStep& step) const {
    if (!Pending(computer).empty()) return "QUEUE_BUSY";
    if (RowVersion(computer.rows, step.key) != step.record || NumberOf(computer, step.key) != step.record_seq) return "STALE_RECORD";
    return Fits(computer.rows, step.key, RowOf(step)) ? "" : "VAULT_FULL";
  }
  static Json RowOf(const EntryStep& step) { return step.action == Action::kSend ? *EntryRow(step.value) : *EntryDeletionRow(step.record); }
  // The command is made, and the referee looks at it.
  void Queue(Computer& computer, const EntryPlanInput& input, const EntryStep& step, const std::string& attempt) {
    const Row* row = computer.rows.count(step.key) ? &computer.rows[step.key] : nullptr;
    HubEntry entry;
    entry.device = computer.id;
    entry.base_seq = computer.cursor;
    entry.key = step.key;
    entry.attempt = attempt;
    entry.row = RowOf(step);
    entry.version = step.action == Action::kSend ? step.here : std::string(kEntryDeleted);
    computer.taken_back.erase(step.key);
    const bool said = SaidSo(computer, step, step.here, true);
    Say(said || (step.action == Action::kSend && (step.record.empty() || SameState(step.record, computer.truth[step.key]))), computer, step.key,
        "a change of the others' was replaced, or an entry deleted, without a question");
    const int64_t seq = row ? row->seq : 0;
    const auto made = computer.made.find(step.key);
    Say(made == computer.made.end() || !made->second.told || made->second.version != entry.version || made->second.over != step.record || made->second.over_seq != seq || made->second.edits != computer.edits[step.key] ||
            input.size.state_bytes < made->second.bytes || made->second.back,
        computer, step.key, "sent twice without a change");
    computer.made[step.key] = Computer::Made{attempt, entry.version, step.record, seq, step.record_seq, computer.edits[step.key], input.size.state_bytes, false, false};
    computer.queue.push_back(std::move(entry));
    ++commands;
  }
  bool Command(Computer& computer, const EntryPlanInput& input, const EntryStep& step, const std::string& attempt) {
    Say(EntryOpsAllowed(*EntryCommand(step.key, RowOf(step)).Get("ops")), computer, step.key, "the guard lets it through");
    if (net_) return RealCommand(computer, input, step, attempt);
    if (!Pull(computer) || !RefusalOf(computer, step).empty()) return false;
    Tick();
    Queue(computer, input, step, attempt);
    Tick();
    const int64_t other = other_, elsewhere = elsewhere_;
    if (!resting_ && Chance(15)) Fill();
    if (Chance(15)) {  // another computer is faster, or the connection drops
      Deliver(computers_[Pick(computers_.size())]);
      if (Chance(50)) return true;
    }
    if (Deliver(computer)) Pull(computer);
    if (!journal_.empty() && journal_.back().dropped && Chance(50)) other_ = other, elsewhere_ = elsewhere;  // there is room again before anybody saw that there was none
    Tick();
    return true;
  }

  void Pass(Computer& computer) {
    if (!computer.running) {
      computer.notes = EntryNotes();
      if (computer.notes_file) Say(ReadEntryNotes(*computer.notes_file, &computer.notes) == EntryNotesRead::kOk, computer, "", "the notes are read back");
      computer.saved = computer.notes_file.value_or("");
      std::vector<std::string> row_keys;
      for (const auto& [key, row] : computer.rows) row_keys.push_back(key);
      for (const HubEntry& entry : Pending(computer)) {
        if (!entry.back) row_keys.push_back(entry.key);
      }
      std::string fresh_id;
      std::vector<std::string> left_behind;
      while (fresh_id.size() < 32) fresh_id += "0123456789abcdef"[Pick(16)];
      if (CheckEntryNotes(computer.checkpoint, row_keys, fresh_id, &computer.notes) != EntryNotesCheck::kGood) Save(computer);
      if (BindEntryNotes(&computer.notes, "vault", "device", kFolder, &left_behind)) Save(computer);
      Say(left_behind.empty(), computer, "", "the folder is the same one");
      computer.running = true;
    }
    Settle(computer);
    for (const std::string& key : computer.doubt) Say(computer.notes.entries.count(key) && computer.notes.entries[key].base == kEntryUnsure, computer, key, "two saves, and one of them is taken for the later");
    Pull(computer);
    const std::optional<Paper> seen = computer.file;
    const EntryPlanInput input = InputOf(computer);
    Trace("pass", computer, "");
    for (auto& [key, made] : computer.made) {  // what the notes say before this pass changes them. Notes that forgot the command change nothing here
      const auto note = input.notes.find(key);
      if (note != input.notes.end() && note->second.sent) made.told = note->second.sent->attempt == made.attempt && note->second.sent->queued;
    }
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    for (const EntryStep& step : steps) {
      if (step.action == Action::kSend) Say(Fits(computer.rows, step.key, *EntryRow(step.value)), computer, step.key, "a command that does not fit");
      if (step.action == Action::kSendDeletion) Say(Fits(computer.rows, step.key, *EntryDeletionRow(step.record)), computer, step.key, "a deletion that does not fit");
      too_full += step.reason == kEntryVaultFull;
      if (g_menus && step.key == "cfg.menu.a" && step.action == Action::kRemove && !step.note.answer) {
        const bool alone = std::all_of(steps.begin(), steps.end(), [&](const EntryStep& other) { return other.key.rfind("cfg.menu.a.", 0) != 0 || input.here.count(other.key) == 0 || other.action == Action::kRemove; });
        Say(alone, computer, step.key, "a group goes, and something in it stays");
      }
      groups_asked += g_menus && step.key == "cfg.menu.a" && step.question == Question::kDiffers && step.record == kEntryDeleted && step.here == step.note.base;
      if (step.reason == kEntryVaultFull) {
        const auto here = input.here.find(step.key);
        Say(!Fits(computer.rows, step.key, here != input.here.end() ? *EntryRow(here->second.value) : *EntryDeletionRow(step.record)), computer, step.key, "it is said that the vault is full, and there is room");
      }
    }
    for (auto& [key, made] : computer.made) made.bytes = std::max(made.bytes, input.size.state_bytes);
    NoteEntryPlan(steps, &computer.notes);
    for (const EntryStep& step : steps) {
      if (step.action != Action::kNone || step.note.base != kEntryUnsure) computer.doubt.erase(step.key);  // it was answered, or is as in the vault
    }
    // What was found to be in step is known from the moment it is on the disk.
    Save(computer, [&] {
      for (const EntryStep& step : steps) {
        const Row* row = computer.rows.count(step.key) ? &computer.rows[step.key] : nullptr;
        if (row && !step.record.empty() && SameState(step.here, step.record)) computer.truth[step.key] = row->version;  // also when the planner could conclude nothing
        // Another computer wrote the very version this one had sent: it was here then, so the two had it in common.
        const auto note = input.notes.find(step.key);
        const auto made = computer.made.find(step.key);
        if (row && note != input.notes.end() && note->second.sent && note->second.sent->version == step.record && !step.note.sent) {
          const EntrySent& sent = *note->second.sent;
          if (made != computer.made.end() && made->second.version == sent.version && made->second.over == sent.over && made->second.noted_seq == sent.over_seq) {
            computer.truth[step.key] = step.record;
          } else {
            ++unproven;
          }
        }
        if (input.here.count(step.key) && computer.truth[step.key].empty()) {  // also when nobody has a row of it yet
          computer.truth[step.key] = kHere;
          held_first += !step.reason.empty();
        }
      }
    });
    WriteFile(computer, seen, steps);
    for (const EntryStep& step : steps) {
      if (step.action != Action::kSend && step.action != Action::kSendDeletion) continue;
      const std::string attempt = NoteEntrySend(step, input.size.state_bytes, &computer.notes);
      Save(computer);
      const bool queued = Command(computer, input, step, attempt);
      if (Chance(50)) {
        NoteEntrySent(step, attempt, queued, &computer.notes);
        Save(computer);
      } else if (Chance(80)) {  // else it never comes
        computer.mail.push_back({step, attempt, queued});
      }
    }
  }
  // Nothing that came from another computer passes for this one's own, whatever stopped or was lost: not one edit was made to it since.
  void CameStays(const Computer& computer) {
    for (const auto& [key, came] : computer.came) {
      const std::string now = VersionIn(computer.file, key);
      const auto edits = computer.edits.find(key);
      if (!g_menus || now.empty() || now != came.first || (edits != computer.edits.end() && edits->second != came.second)) continue;
      Say(EntryArrived(computer.notes, key, now), computer, key, "what arrived is taken for this computer's own");
      ++arrivals;
    }
  }
  void TryPass(Computer& computer) {
    try {
      Pass(computer);
      CameStays(computer);
    } catch (const Crash&) {
      ++crashes;
      Trace("crash", computer, "");
      Restart(computer);
    }
  }

  // No more edits, a Hub that answers, and a vault that is smaller than it ever was: what was dropped is sent again only then, or after an edit. People answer what is asked, and the computers come to rest.
  void Rest() {
    away_ = refuses_ = false;
    if (!net_) other_ = elsewhere_ = 0;
    resting_ = true;
    for (Computer& computer : computers_) {
      for (auto& [key, number] : computer.numbers) number = number == 0 ? computer.cursor : number;
    }
    int quiet = 0, rounds = 0;
    for (; quiet < 3 && rounds < 60; ++rounds) {
      const int before = commands + writes + questions;
      for (Computer& computer : computers_) {
        Deliver(computer);
        TryPass(computer);
        PersonAnswers(computer, 100);
      }
      quiet = commands + writes + questions == before ? quiet + 1 : 0;
    }
    Say(quiet == 3, computers_[0], "", "the computers did not come to rest");
    for (Computer& computer : computers_) {
      FindSaves(computer);
      const bool left = std::any_of(computer.beside.begin(), computer.beside.end(), [&](const auto& one) { return !one.second.stray && !computer.orphans.count(one.first); });
      Say(Pending(computer).empty() && computer.notes.intents.empty() && !left, computer, "", "nothing is left under way");
      for (const EntryStep& step : PlanEntries(Provider().table(), InputOf(computer))) {
        const Row* row = hub_rows_.count(step.key) ? &hub_rows_[step.key] : nullptr;
        if (step.reason == kEntryNewerRecord || step.reason == kEntryHasMistake) continue;
        Say(step.action == Action::kNone && step.question == Question::kNone && step.reason.empty(), computer, step.key, "at rest nothing is left to do: " + step.reason);
        Say(SameState(VersionIn(computer.file, step.key), row ? row->version : std::string()), computer, step.key, "at rest the file has what the vault has");
      }
    }
  }

  std::mt19937 random_;
  unsigned seed_;
  std::vector<Computer> computers_;
  std::vector<HubEntry> journal_;
  std::map<std::string, Row> hub_rows_;
  std::map<std::string, std::vector<Write>> story_;
  int64_t stranger_cursor_ = 0;
  bool away_ = false, refuses_ = false;
  int64_t other_ = 1000000, elsewhere_ = 0;  // what the vault holds beside these rows: of other kinds, and entries of other files
  bool resting_ = false;
  bool vague_ = false;  // the caller of this pass filled in neither `waiting` nor `unseen`
  int crash_in_ = -1;
  int papers_ = 0;  // the files made so far, of every computer
  // The real thing.
  std::shared_ptr<Net> net_;
  int first_ = 1;            // which computer of `net_` the first one is; 0 is the Hub's own
  int64_t base_ = 0;         // the journal had this many entries before the first one of the model
  int64_t compacted_ = 0;    // up to here the Hub has only the rows below
  std::map<std::string, Row> compacted_rows_;
};

void TestSimulation(unsigned runs) {
  g_section = "simulation";
  long arrivals = 0, groups_asked = 0;
  long commands = 0, writes = 0, questions = 0, crashes = 0, lates = 0, drops = 0, put_backs = 0, settles = 0, unproven = 0, held_first = 0, rewrites = 0, losses = 0, late_answers = 0, both_kept = 0, too_full = 0, taken_back = 0;
  for (unsigned seed = 1; seed <= runs; ++seed) {
    g_menus = seed / 2 % 2 == 1;
    World world(seed, seed % 2 ? 2 : 3, seed % 3 == 0);
    world.Run();
    arrivals += world.arrivals;
    groups_asked += world.groups_asked;
    commands += world.commands;
    writes += world.writes;
    questions += world.questions;
    crashes += world.crashes;
    lates += world.lates;
    drops += world.drops;
    put_backs += world.put_backs;
    settles += world.settles;
    unproven += world.unproven;
    held_first += world.held_first;
    rewrites += world.rewrites;
    losses += world.losses;
    late_answers += world.late_answers;
    both_kept += world.both_kept;
    too_full += world.too_full;
    taken_back += world.taken_back;
  }
  std::printf("simulation: %ld times what arrived was known as such, %ld times a group was asked about for what is in it\n", arrivals, groups_asked);
  if (runs >= 500) Check(arrivals > 1000 && groups_asked > 20, "the runs over menus had what they are for");
  std::printf("simulation: %u runs, %ld commands, %ld writes, %ld answers, %ld crashes, %ld late commands, %ld dropped, %ld writes settled, %ld saves put back, %ld rows like a command that was never made, %ld entries held at the first look, %ld rows written again as they were, %ld notes lost, %ld answers too late, %ld times two saves, %ld entries held for the size, %ld commands taken back\n", runs, commands, writes, questions,
              crashes, lates, drops, settles, put_backs, unproven, held_first, rewrites, losses, late_answers, both_kept, too_full, taken_back);
  if (runs >= 500) Check(commands > 1000 && writes > 1000 && questions > 500 && crashes > 500 && lates > 20 && drops > 50 && settles > 50 && put_backs > 50 && unproven > 0 && held_first > 20 && rewrites > 500 && losses > 100 && late_answers > 100 && both_kept > 100 && too_full > 100 && taken_back > 100, "the simulation met every case");
}

// The vault is made once; each run starts from a copy of its disks. Everybody has read the whole journal in them, as the model takes it: it counts from there, and a computer that is still
// behind that would need the snapshot after a compaction at the very start.
std::shared_ptr<Net> RealNet() {
  static const std::shared_ptr<Net>* const net = [] {
    auto* made = new std::shared_ptr<Net>(std::make_shared<Net>(3));
    bool level = entry_test::Ok((*made)->OldSync());
    for (size_t i = 0; i < (*made)->computers.size(); ++i) level = (*made)->Pull(i) && level;
    Check(level && (*made)->Head() == (*made)->base, "every computer of the vault is level");
    return made;
  }();
  static const std::vector<Json>* const disks = new std::vector<Json>((*net)->Disks());
  for (Net::Computer& computer : (*net)->computers) computer.tap = nullptr;
  (*net)->Restore(*disks);
  return *net;
}

void TestRealSimulation(unsigned runs) {
  g_section = "simulation over the real transport";
  long commands = 0, writes = 0, questions = 0, crashes = 0, lates = 0, rewrites = 0, refusals = 0, lost = 0, stops = 0, snapshots = 0, older = 0, waited = 0, taken_back = 0, taken_at_once = 0;
  for (unsigned seed = 1; seed <= runs; ++seed) {
    g_menus = seed / 2 % 2 == 1;
    World world(seed, seed % 2 ? 2 : 3, seed % 3 == 0, RealNet());
    world.Run();
    commands += world.commands;
    writes += world.writes;
    questions += world.questions;
    crashes += world.crashes;
    lates += world.lates;
    rewrites += world.rewrites;
    refusals += world.refusals;
    lost += world.lost_requests;
    stops += world.stops;
    snapshots += world.snapshots;
    older += world.older_builds;
    waited += world.waited;
    taken_back += world.taken_back;
    taken_at_once += world.taken_at_once;
  }
  std::printf("over the real transport: %u runs, %ld commands, %ld refused, %ld that waited, %ld late, %ld writes, %ld answers, %ld rows written again, %ld requests lost, %ld crashes, %ld of them inside entryCommand, %ld snapshots, %ld older builds in between, %ld commands taken back, %ld of them before they left\n",
              runs, commands, refusals, waited, lates, writes, questions, rewrites, lost, crashes, stops, snapshots, older, taken_back, taken_at_once);
  if (runs >= 20) Check(commands > 50 && refusals > 10 && waited > 5 && lates > 2 && writes > 50 && questions > 20 && rewrites > 20 && lost > 20 && stops > 2 && snapshots > 5 && older > 5 && taken_back > 10 && taken_at_once > 2, "the real simulation reaches what it is for");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 2) {  // one seed
    const unsigned seed = static_cast<unsigned>(std::atoi(argv[2]));
    g_menus = seed / 2 % 2 == 1;
    World(seed, seed % 2 ? 2 : 3, seed % 3 == 0, std::string(argv[1]) == "real" ? RealNet() : nullptr).Run();
    return g_failures == 0 ? 0 : 1;
  }
  TestRows();
  TestTable();
  TestCommands();
  TestPlanMore();
  TestNotes();
  TestSettle();
  TestGroups();
  TestArrivals();
  TestSimulation(argc > 1 ? static_cast<unsigned>(std::atoi(argv[1])) : 1500);
  TestRealSimulation(24);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
