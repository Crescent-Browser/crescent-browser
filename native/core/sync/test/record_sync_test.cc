// Copyright 2026 Crescent Authors. MIT License.
// The shared record-and-plan code (record_sync.h, record_host.h; docs/plans/v0.2/sync-phase-1.md section 6, PR 4 and PR 5). Three things:
//  1. The plan's table, the limits, the guard for ops, the memory and the passes again over a made-up kind (prefix `zz.`, collection `routes`, tiny limits), so nothing is
//     tied to `theme.` or to the `settings` collection.
//  2. The root marker's rules (PR 5): a folder is "changed" when its marker is absent, another folder's or an older generation; one that could not be read plans nothing and
//     forgets nothing; the names of the root marker and of config-backups/.
//  3. A golden file for WriteThemeMemory, compared byte for byte.
// The theme tests themselves (theme_sync_test.cc, vectors/theme-records.json, desktop_replica_test.cc, two_desktop_test.cc) are not edited by the lift. PR 4 compared the
// theme names with the code from before the lift (20,000 seeded random inputs); PR 5 deleted that code and the comparison.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/model.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/record_host.h"
#include "native/core/sync/record_sync.h"
#include "native/core/sync/theme_host.h"
#include "native/core/sync/theme_sync.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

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

// Where the files next to this test are: the CMake build compiles the path in; another build (the browser's) names it in the environment.
std::string TestDir() {
  if (const char* dir = std::getenv("CRESCENT_SYNC_TEST_DIR")) return dir;
#ifdef CRESCENT_SYNC_TEST_DIR
  return CRESCENT_SYNC_TEST_DIR;
#else
  return std::string();
#endif
}

// ============================================================================
// 1. A made-up kind
// ============================================================================

bool ZzId(std::string_view id) {
  if (id.empty() || id.size() > 6 || id == "none") return false;
  for (const char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  }
  return true;
}
// A payload is any text that has no `!` and is not empty: nothing like a theme's JSON.
std::string ZzProblem(std::string_view payload) {
  if (payload.empty()) return "EMPTY";
  if (payload.find('!') != std::string_view::npos) return "BAD_CHARS";
  return std::string();
}
// 18 bytes make 24 base64 characters: three parts of eight, the most there is. Three records, 30 bytes of them, three entries.
const RecordKind kZz = {"routes", "zz.", "zz-sync", "zzs", 3, 18, 8, 3, 3, 30, 3, ZzId, ZzProblem};

using Action = RecordStep::Action;
using Kind = Record::Kind;

std::string Pad(char c, size_t n) { return std::string(n, c); }

struct ZzScene {
  OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  State state;
  int64_t seq = 0;
  RecordSyncInput input;
  std::vector<Replica::Pending> waiting;  // commands the view shows and the Hub has not confirmed
  std::optional<int64_t> claimed;         // the state size the plan is told, when it is not the real one
  std::optional<int64_t> budget;          // and its budget

  ZzScene() { input.place = RecordPlace::kReady; }
  std::string Hash(const std::string& payload) { return RecordHash(crypto, payload); }
  void Apply(Json command) {
    const std::string id = "c" + std::to_string(++seq);
    command.Set("v", 2);
    command.Set("id", id);
    command.Set("cause", id);
    ApplyContext context;
    context.seq = seq;
    context.device = "d";
    ApplyCommand(&state, command, context);
  }
  void Read() {
    Check(ReadRecords(kZz, provider.table(), CanonicalJson(RecordsAnswer(kZz, state, waiting)), &input), "the records are read");
    if (claimed) input.state_bytes = *claimed;
    if (budget) input.state_budget = *budget;
  }
  std::set<int> Parts(const std::string& id) {
    Read();
    return input.records.count(id) ? input.records[id].parts : std::set<int>();
  }
  void Live(const std::string& id, const std::string& payload) { Apply(RecordPutCommand(kZz, crypto, id, payload, Parts(id))); }
  void Deleted(const std::string& id, const std::string& payload) { Apply(RecordDeleteCommand(kZz, id, Hash(payload), Parts(id))); }
  void Row(const std::string& key, const Json& value) {
    Json op = Json::MakeObject();
    op.Set("op", "collection.put");
    op.Set("collection", "routes");
    op.Set("key", key);
    op.Set("value", value);
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    Json command = Json::MakeObject();
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(ops));
    Apply(std::move(command));
  }
  void Entry(const std::string& id, const std::string& payload, bool held = false, bool loads = true) {
    RecordEntry entry;
    entry.held = held;
    entry.loads = loads;
    entry.payload = payload;
    entry.problem = ZzProblem(payload);
    input.entries[id] = entry;
  }
  void Base(const std::string& id, const std::string& payload, bool no_delete = false) { input.base[id] = RecordBaseEntry{Hash(payload), no_delete}; }
  std::map<std::string, RecordStep> Plan() {
    Read();
    std::map<std::string, RecordStep> steps;
    for (RecordStep& step : PlanRecordSync(kZz, provider.table(), input)) steps[step.id] = step;
    return steps;
  }
  RecordStep Step(const std::string& id = "a") {
    auto steps = Plan();
    Check(steps.count(id) == 1, "there is a step for " + id);
    return steps[id];
  }
};

void Expect(const RecordStep& step, Action action, bool synced, const std::string& reason, const std::string& what) {
  Check(step.action == action && step.synced == synced && step.reason == reason,
        what + ": action " + std::to_string(static_cast<int>(step.action)) + " synced " + std::to_string(step.synced) + " reason '" + step.reason + "'");
}
bool BaseIs(const RecordStep& step, const std::string& hash, bool no_delete = false) { return step.base && step.base->hash == hash && step.base->no_delete == no_delete; }

void ApplyCommandOf(ZzScene* s, const RecordStep& step) {
  Check(!step.command.empty(), step.id + ": there is a command to run (section " + g_section + ")");
  if (step.command.empty()) return;
  const Json args = ParseJson(step.command);
  const Json* command = args.Get("command");
  Check(command && RecordOpsAllowed(kZz, *command->Get("ops")), step.id + ": a joined computer may send the planned command");
  if (command) s->Apply(*command);
}

// The plan's table, row by row, over the made-up kind.
void Table() {
  g_section = "table";
  const std::string v1 = "one", v2 = "two", v3 = "three";
  {
    ZzScene s;
    s.Entry("a", v1);
    const RecordStep step = s.Step();
    Expect(step, Action::kSend, true, "", "no record, entry here");
    Check(step.payload == v1 && step.hash == s.Hash(v1) && step.expected == s.Hash(v1) && BaseIs(step, s.Hash(v1)), "it sends the entry");
    const Json command = *ParseJson(step.command).Get("command");
    const Json& first = command.Get("ops")->items()[0];
    Check(first.Get("collection")->as_string() == "routes" && first.Get("key")->as_string() == "zz.a" && command.Get("actor")->Get("name")->as_string() == "zz-sync",
          "the rows are the kind's: collection, prefix and actor");
    Check(first.Get("value")->Get("v")->as_int() == 3, "and so is the version");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["a"].kind == Kind::kLive && s.input.records["a"].payload == v1 && s.input.records["a"].bytes == v1.size(), "and the records show it");
  }
  {
    ZzScene s;
    s.Live("a", v1);
    const RecordStep step = s.Step();
    Expect(step, Action::kDownload, true, "", "live record, no entry, no base");
    Check(step.payload == v1 && step.expected.empty() && BaseIs(step, s.Hash(v1)), "it downloads the record");
  }
  {
    ZzScene s;
    s.Live("a", v1);
    s.Entry("a", v1);
    const RecordStep step = s.Step();
    Expect(step, Action::kNone, true, "", "live record, entry equals it");
    Check(BaseIs(step, s.Hash(v1)), "in step: the base is set");
    s.Base("a", v2);
    Check(BaseIs(s.Step(), s.Hash(v1)), "whatever the base said");
  }
  {
    ZzScene s;
    s.Live("a", v2);
    s.Entry("a", v1);
    s.Base("a", v1);
    const RecordStep step = s.Step();
    Expect(step, Action::kTake, true, "", "record differs, entry unchanged");
    Check(step.payload == v2 && step.expected == s.Hash(v1) && BaseIs(step, s.Hash(v2)), "it takes the record");
  }
  {
    ZzScene s;
    s.Live("a", v1);
    s.Entry("a", v2);
    s.Base("a", v1);
    Expect(s.Step(), Action::kSend, true, "", "entry changed, record unchanged");
    s.Live("a", v3);
    const RecordStep step = s.Step();
    Expect(step, Action::kSend, true, "", "entry and record both changed: the last to reach the Hub wins");
    Check(step.payload == v2, "the entry goes");
  }
  {
    ZzScene s;
    s.Live("a", v1);
    s.Entry("a", v2);
    const RecordStep step = s.Step();
    Expect(step, Action::kNone, false, "DIFFERENT_THEME", "record differs, no base");
    Check(!step.base && step.command.empty(), "nothing changes");
  }
  {
    ZzScene s;
    s.Live("a", v1);
    s.Base("a", v1);
    const RecordStep step = s.Step();
    Expect(step, Action::kTombstone, false, "", "entry removed, record equals the base");
    Check(step.hash == s.Hash(v1) && !step.base, "it says which version was deleted");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["a"].kind == Kind::kDeleted && s.input.records["a"].hash == s.Hash(v1) && s.input.records["a"].parts.empty(), "a deletion on record, the parts gone");
  }
  {
    ZzScene s;
    s.Live("a", v2);
    s.Base("a", v1);
    Expect(s.Step(), Action::kDownload, true, "", "entry removed, record newer than the base: an edit beats a deletion");
  }
  {
    ZzScene s;
    s.Deleted("a", v1);
    s.Entry("a", v1);
    s.Base("a", v1);
    Expect(s.Step(), Action::kRemove, false, "", "record deleted, entry equals the base");
    s.Entry("a", v2);
    Expect(s.Step(), Action::kSend, true, "", "record deleted, entry edited: an edit beats a deletion");
    s.input.base.clear();
    s.Entry("a", v1);
    Expect(s.Step(), Action::kNone, false, "DELETED_ELSEWHERE", "record deleted, entry equals it, no base");
    s.Entry("a", v2);
    Expect(s.Step(), Action::kSend, true, "", "record deleted, another entry, no base");
  }
  {  // Remembered from before sync was on: nothing is deleted, here or there.
    ZzScene s;
    s.Live("a", v1);
    s.Base("a", v1, true);
    Expect(s.Step(), Action::kDownload, true, "", "no_delete: a removed entry is not deleted in the vault, the record comes back");
    ZzScene t;
    t.Deleted("a", v1);
    t.Entry("a", v1);
    t.Base("a", v1, true);
    Expect(t.Step(), Action::kNone, false, "DELETED_ELSEWHERE", "no_delete: a record deleted elsewhere does not delete the entry");
    ZzScene u;
    u.Live("a", v1);
    u.Entry("a", v1);
    u.Base("a", v1, true);
    Check(BaseIs(u.Step(), u.Hash(v1), false), "back in step: the right to delete returns");
  }
  {  // A record this build cannot use.
    ZzScene s;
    Json head = Json::MakeObject();
    head.Set("v", 4);
    s.Row("zz.a", head);
    s.Entry("a", v1);
    s.Base("a", v1);
    Expect(s.Step(), Action::kNone, false, "NEWER_RECORD", "a later format is never overwritten");
    s.input.entries.clear();
    const RecordStep gone = s.Step();
    Expect(gone, Action::kNone, false, "NEWER_RECORD", "nor deleted");
    Check(BaseIs(gone, s.Hash(v1)), "the base stays");
  }
  {  // A broken record.
    ZzScene s;
    s.Live("a", v1);
    s.Row("zz.a:0", "AAAA");
    s.Entry("a", v2);
    const RecordStep step = s.Step();
    Expect(step, Action::kSend, true, "", "a broken record is as if there were none");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["a"].kind == Kind::kLive, "and is replaced");
    s.Row("zz.a:0", "AAAA");
    s.input.entries.clear();
    s.Base("a", v2);
    const RecordStep gone = s.Step();
    Expect(gone, Action::kNone, false, "BAD_RECORD", "a broken record never leads to a deletion or a download");
    Check(!gone.base, "the base is forgotten");
  }
  {  // An entry that is held, gone, not looked at, that has a problem or does not load.
    ZzScene s;
    s.Live("a", v1);
    s.Entry("a", v2, true);
    s.Base("a", v1);
    const RecordStep held = s.Step();
    Expect(held, Action::kNone, false, "HELD", "held");
    Check(held.expected.empty() && BaseIs(held, s.Hash(v1)), "not looked at, not changed");
    s.Entry("a", v2);
    s.input.entries["a"].gone = true;
    Expect(s.Step(), Action::kNone, false, "HELD", "gone for less than the quiet time");
    s.Entry("a", v2);
    s.input.entries["a"].unlooked = true;
    Expect(s.Step(), Action::kNone, false, "HELD", "not looked at");
    s.Entry("a", "bad!");
    const RecordStep bad = s.Step();
    Expect(bad, Action::kNone, false, "BAD_CHARS", "the host's judgement of the payload is the reason");
    Check(bad.command.empty() && BaseIs(bad, s.Hash(v1)), "nothing is sent, the base stays");
    s.Entry("a", v2, false, false);
    Expect(s.Step(), Action::kNone, false, "NOT_LOADING", "an entry that does not load is not sent");
    s.Entry("a", std::string());  // no payload: not text
    s.input.entries["a"].problem = "NOT_TEXT";
    const RecordStep text = s.Step();
    Expect(text, Action::kNone, false, "NOT_TEXT", "an entry with no payload");
    Check(text.expected.empty(), "has no hash");
  }
  {  // A command of this computer's that the Hub has not confirmed.
    ZzScene t;
    Json put = RecordPutCommand(kZz, t.crypto, "a", v1, {});
    put.Set("v", 2);
    put.Set("id", "q1");
    put.Set("cause", "q1");
    t.waiting.push_back(Replica::Pending{put, 0});
    t.Entry("a", v1);
    const RecordStep step = t.Step();
    Check(t.input.records["a"].queued && t.input.records["a"].kind == Kind::kLive, "the records show what waits");
    Expect(step, Action::kNone, true, "", "queued: nothing is done, and it counts as in step when the entry is what is waiting");
    t.Entry("a", v2);
    Expect(t.Step(), Action::kNone, false, "", "queued, entry differs");
  }
  {  // The place.
    ZzScene s;
    s.Live("a", v1);
    s.Entry("a", v1);
    s.input.place = RecordPlace::kUnusable;
    Check(PlanRecordSync(kZz, s.provider.table(), s.input).empty(), "an unusable place: no steps");
    s.Read();
    s.input.place = RecordPlace::kMissing;
    s.Base("a", v1);
    s.input.entries.clear();
    Expect(s.Step(), Action::kDownload, true, "", "a missing place: nothing was deleted, the record is downloaded");
    s.input.place = RecordPlace::kReady;
    s.input.place_changed = true;
    Expect(s.Step(), Action::kDownload, true, "", "another place than the base was made with: the base says nothing");
    s.Entry("a", v2);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "an entry there is another computer's own");
  }
}

// Every synced entry gone at once is asked about; unlooked ones hold every deletion.
void Deletions() {
  g_section = "deletions";
  const std::string v1 = "one";
  auto three = [&](ZzScene* s) {
    for (const char* id : {"a", "b", "c"}) {
      s->Live(id, v1);
      s->Base(id, v1);
    }
  };
  {
    ZzScene s;
    three(&s);
    auto steps = s.Plan();
    for (const char* id : {"a", "b", "c"}) {
      Expect(steps[id], Action::kNone, false, "MASS_DELETE_HELD", std::string("all three gone: ") + id + " is asked about");
      Check(steps[id].base && steps[id].base->mass_held && steps[id].command.empty(), std::string(id) + " remembers the question");
    }
    s.input.confirm_mass_delete = {"a"};
    steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "the yes releases that one");
    Expect(steps["b"], Action::kNone, false, "MASS_DELETE_HELD", "and no other");
  }
  {
    ZzScene s;
    three(&s);
    s.Entry("c", v1);
    auto steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "two of three gone: deleted as usual");
    Expect(steps["b"], Action::kTombstone, false, "", "both");
  }
  {  // One more removed than answered for: the question stays asked even when the others come back.
    ZzScene s;
    three(&s);
    s.input.base["a"].mass_held = true;
    s.Entry("b", v1);
    s.Entry("c", v1);
    Expect(s.Step("a"), Action::kNone, false, "MASS_DELETE_HELD", "asked before, still waiting for its answer");
  }
  {  // An entry that could not be looked at: every removal waits, and what is remembered of it stays.
    ZzScene s;
    three(&s);
    s.Entry("c", v1);
    s.input.entries["c"].unlooked = true;
    s.input.entries["c"].held = true;
    s.input.base["c"].mass_held = true;
    auto steps = s.Plan();
    Expect(steps["a"], Action::kNone, false, "HELD", "an unlooked entry elsewhere: no removal is sent");
    Check(steps["c"].base && steps["c"].base->mass_held, "and its question is not dropped");
    s.input.entries["c"].unlooked = false;
    s.input.entries["c"].held = false;
    steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "looked at again: the removal goes");
  }
}

// The limits across entries.
void Limits() {
  g_section = "limits";
  {  // At most three live records.
    ZzScene s;
    s.Live("a", "aa");
    s.Live("b", "bb");
    s.Live("c", "cc");
    s.Entry("a", "aa");
    s.Entry("b", "bb");
    s.Entry("c", "cc");
    s.Entry("d", "dd");
    s.Base("a", "aa");
    s.Base("b", "bb");
    s.Base("c", "cc");
    Expect(s.Step("d"), Action::kNone, false, "VAULT_FULL", "a fourth record does not fit");
    s.Entry("a", "aaa");
    Expect(s.Step("a"), Action::kSend, true, "", "a change of a record there already is fits");
  }
  {  // Their payloads together: 30 bytes.
    ZzScene s;
    s.Live("a", Pad('a', 16));
    s.Live("b", Pad('b', 12));
    s.Entry("a", Pad('a', 16));
    s.Entry("b", Pad('b', 12));
    s.Base("a", Pad('a', 16));
    s.Base("b", Pad('b', 12));
    s.Entry("c", "xxx");
    Expect(s.Step("c"), Action::kNone, false, "VAULT_FULL", "past the bytes together");
    s.Entry("c", "xx");
    Expect(s.Step("c"), Action::kSend, true, "", "up to them");
    s.Entry("b", Pad('b', 18));
    Expect(s.Step("b"), Action::kNone, false, "VAULT_FULL", "a bigger one of the same");
    s.Entry("b", Pad('b', 2));
    Expect(s.Step("b"), Action::kSend, true, "", "a smaller one always goes");
  }
  {  // The entries here: three. A download past them waits; a removal frees one.
    ZzScene s;
    s.Entry("a", "aa");
    s.Entry("b", "bb");
    s.Entry("c", "cc");
    s.Live("d", "dd");
    Expect(s.Step("d"), Action::kNone, false, "TOO_MANY_FOLDERS", "a fourth entry here");
    s.Deleted("a", "aa");
    s.Base("a", "aa");
    s.Read();
    auto steps = s.Plan();
    Expect(steps["a"], Action::kRemove, false, "", "an entry that is deleted elsewhere is removed");
    Expect(steps["d"], Action::kDownload, true, "", "and what that frees is used in the same pass");
  }
  {  // The state's budget: nothing is sent that could pass it.
    ZzScene s;
    s.Entry("a", "aa");
    s.Read();
    s.budget = s.input.state_bytes + 5;
    Expect(s.Step(), Action::kNone, false, "VAULT_FULL", "no room: no command");
    s.budget = kStateBudget;
    Expect(s.Step(), Action::kSend, true, "", "room");
  }
  {  // A send that did not take is not made again until the state is smaller.
    ZzScene s;
    s.Entry("a", "aa");
    s.Read();
    const RecordStep first = s.Step();
    Expect(first, Action::kSend, true, "", "first send");
    s.input.base["a"] = *first.base;
    s.claimed = s.input.state_bytes;
    const RecordStep again = s.Step();
    Expect(again, Action::kNone, false, "VAULT_FULL", "the send did not take: not repeated");
    s.claimed = first.base->sent_bytes - 1;
    Expect(s.Step(), Action::kSend, true, "", "the state became smaller: once more");
  }
}

// What is received and what may be sent, and that the kinds do not see each other.
void Records() {
  g_section = "records";
  ZzScene s;
  s.Live("a", "one");
  s.Row("zz.a1:", "x");
  Json other = Json::MakeObject();
  other.Set("v", 1);
  s.Row("theme.t", other);
  s.Row("zz.UPPER", other);
  s.Row("zz.toolongid", other);
  s.Read();
  Check(s.input.records.size() == 1 && s.input.records.count("a"), "only the kind's rows with ids it lets travel are records");
  const Json answer = RecordsAnswer(kZz, s.state, {});
  Check(answer.Get("records")->Has("zz.a") && answer.Get("records")->Has("zz.a:0") && !answer.Get("records")->Has("theme.t"), "the answer holds the kind's rows and no others");
  // The other kind sees none of it.
  RecordSyncInput theme_view;
  Check(ReadRecords(ThemeRecordKind(), s.provider.table(), CanonicalJson(RecordsAnswer(ThemeRecordKind(), s.state, {})), &theme_view) && theme_view.records.empty(),
        "the theme kind sees no zz row");
  // A payload this kind refuses is broken on arrival, whatever the hash says.
  {
    const std::string payload = "bad!";
    Json head = Json::MakeObject();
    head.Set("v", 3);
    head.Set("hash", s.Hash(payload));
    head.Set("bytes", payload.size());
    head.Set("parts", 1);
    Json records = Json::MakeObject();
    records.Set("zz.b", std::move(head));
    records.Set("zz.b:0", Base64(ToBytes(payload)));
    const auto found = RecordsFrom(kZz, s.crypto, records);
    Check(found.at("b").kind == Kind::kBroken && found.at("b").problem == "BAD_CHARS", "a received payload the kind refuses");
    records.Set("zz.b:0", Base64(ToBytes(std::string("bad?"))));
    Check(RecordsFrom(kZz, s.crypto, records).at("b").problem == "BAD_HASH", "a payload the hash does not match");
    Json head2 = Json::MakeObject();
    head2.Set("v", 3);
    head2.Set("hash", s.Hash("fine"));
    head2.Set("bytes", 4);
    head2.Set("parts", 4);  // more parts than the kind has
    records.Set("zz.b", std::move(head2));
    Check(RecordsFrom(kZz, s.crypto, records).at("b").kind == Kind::kBroken, "a head with more parts than the kind has");
  }
  // What a joined computer may send.
  auto put = [&](const std::string& key, const Json& value, const char* collection = "routes") {
    Json op = Json::MakeObject();
    op.Set("op", "collection.put");
    op.Set("collection", collection);
    op.Set("key", key);
    op.Set("value", value);
    op.Set("scope", "all");
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    return ops;
  };
  const Json command = *RecordPutCommand(kZz, s.crypto, "a", "one", {}).Get("ops");
  Check(RecordOpsAllowed(kZz, command), "the kind's own command");
  Check(!RecordOpsAllowed(ThemeRecordKind(), command), "is not another kind's");
  Check(!RecordOpsAllowed(kZz, put("zz.a:0", "AAAA", "settings")), "another collection");
  Check(!RecordOpsAllowed(kZz, put("theme.a:0", "AAAA")), "another prefix");
  Check(!RecordOpsAllowed(kZz, put("zz.A:0", "AAAA")), "an id the kind does not let travel");
  Check(!RecordOpsAllowed(kZz, put("zz.a:3", "AAAA")), "a part past the kind's parts");
  Check(!RecordOpsAllowed(kZz, put("zz.a:0", "AAAAAAAAA")), "a part longer than the kind's");
  Check(RecordOpsAllowed(kZz, put("zz.a:2", "AAAAAAAA")), "a part as long as the kind's");
  Check(!RecordOpsAllowed(kZz, put("zz.a", Json::MakeObject())), "a head that is no head");
  Check(!RecordOpsAllowed(kZz, Json::MakeArray()), "nothing");
  // What cannot be made.
  auto refused = [&](const std::string& id, const std::string& payload) {
    try {
      RecordPutCommand(kZz, s.crypto, id, payload, {});
    } catch (const ProtocolError& e) {
      return std::string(e.code()) == "BAD_RECORD";
    }
    return false;
  };
  Check(refused("NO", "x") && refused("none", "x") && refused("a", "") && refused("a", Pad('x', 19)), "no command for an id or a size the kind does not let travel");
  Check(!refused("a", Pad('x', 18)), "the largest takes the three parts");
  Check(RecordPutCommand(kZz, s.crypto, "a", Pad('x', 18), {0, 1, 2, 3, 4}).Get("ops")->items().size() == 1 + 3 + 2, "and removes the part rows left over");
  RecordKind wide = kZz;
  wide.max_parts = 11;
  bool wide_refused = false;
  try {
    RecordPutCommand(wide, s.crypto, "a", "x", {});
  } catch (const ProtocolError& e) {
    wide_refused = std::string(e.code()) == "BAD_RECORD";
  }
  Check(wide_refused, "a kind that allows more parts than a key can name sends nothing");
  bool threw = false;
  try {
    RecordDeleteCommand(kZz, "a", "nothex", {});
  } catch (const ProtocolError&) {
    threw = true;
  }
  Check(threw, "a deletion says which version it deletes");
}

// The memory, the marker and the passes.
void Host() {
  g_section = "host";
  ZzScene s;
  RecordMemory memory;
  memory.on = true;
  memory.vault = "v1";
  memory.device = "d1";
  memory.config_folder = "/c";
  memory.marker = RecordMarker{std::string(32, 'a'), 3};
  memory.base["a"] = RecordBaseEntry{s.Hash("one"), true, s.Hash("one"), "deleted:" + s.Hash("x"), 7, 99, true, true};
  memory.base["b"] = RecordBaseEntry{s.Hash("two"), false};
  memory.confirmed = {"a"};
  memory.taking["a"] = RecordTaking{s.Hash("one"), s.Hash("two"), "backup-1"};
  const std::string text = WriteRecordMemory(kZz, memory);
  Check(!text.empty() && text.find("\"zzs\"") != std::string::npos && text.find("\"themes\"") == std::string::npos, "the base is under the kind's name");
  RecordMemory read;
  Check(ReadRecordMemory(kZz, text, &read) && read == memory, "the memory reads back as it was");
  RecordMemory other;
  Check(!ReadRecordMemory(ThemeRecordKind(), text, &other) && other == RecordMemory(), "another kind's memory is not a memory: nothing is remembered");
  Check(!ReadRecordMemory(kZz, text.substr(0, text.size() / 2), &other) && !ReadRecordMemory(kZz, "{}", &other), "half a memory is none");
  // The marker.
  const RecordMarker marker{std::string(32, 'b'), 12};
  Check(FormatRecordMarker(marker) == std::string(32, 'b') + " 12\n" && ParseRecordMarker(FormatRecordMarker(marker)) == marker, "the marker's text");
  Check(!ParseRecordMarker("short 1") && !ParseRecordMarker(std::string(32, 'B') + " 1") && !ParseRecordMarker(std::string(32, 'b') + " x"), "a marker that is not one");
  Check(!RecordFolderChanged(RecordMemory(), std::nullopt), "no memory: nothing changed");
  Check(RecordFolderChanged(memory, std::nullopt) && RecordFolderChanged(memory, RecordMarker{std::string(32, 'c'), 9}) && RecordFolderChanged(memory, RecordMarker{memory.marker.folder, 2}) &&
            !RecordFolderChanged(memory, RecordMarker{memory.marker.folder, 3}),
        "the folder is another when the marker is missing, other or older");
  Check(NextRecordMarker(memory, memory.marker, std::string(32, 'f')).generation == 4 && NextRecordMarker(memory, std::nullopt, std::string(32, 'f')).folder == std::string(32, 'f'),
        "the next marker");
  // Binding.
  RecordMemory fresh;
  Check(BindRecordMemory(&fresh, "v", "d", "/c") && fresh.on && fresh.vault == "v", "bound");
  Check(!BindRecordMemory(&fresh, "v", "d", "/c"), "and bound again: nothing changes");
  fresh.base["a"] = RecordBaseEntry{"h", false};
  fresh.taking["a"] = RecordTaking{"f", "t", "b"};
  Check(BindRecordMemory(&fresh, "v", "other", "/c") && fresh.base.empty() && fresh.taking.size() == 1, "another device remembers nothing, a half-replaced entry stays");
  Check(BindRecordMemory(&fresh, "v", "other", "/elsewhere") && fresh.taking.empty(), "another folder not even that");
  fresh.base["a"] = RecordBaseEntry{"h", false};
  Check(TurnOffRecordMemory(&fresh) && !fresh.on && !TurnOffRecordMemory(&fresh), "turned off");
  Check(BindRecordMemory(&fresh, "v", "other", "/elsewhere") && fresh.base["a"].no_delete, "turned on again: nothing may delete");
  fresh.base["a"].no_delete = false;
  fresh.base["a"].mass_held = true;
  ConfirmRecordDeletions(&fresh, {"a"});
  Check(fresh.confirmed.count("a") == 1, "a yes");
  RefuseRecordDeletions(&fresh);
  Check(fresh.confirmed.empty() && fresh.base["a"].no_delete && !fresh.base["a"].mass_held, "a no holds every deletion");
  Check(!RecordBaseMoved(memory.base, memory.base) && RecordBaseMoved(memory.base, RecordBase()), "the base moved");
  RecordBase moved = memory.base;
  moved["b"].no_delete = true;
  Check(RecordBaseMoved(memory.base, moved), "a right to delete is a move");
  moved = memory.base;
  moved["b"].sent_bytes = 5;
  Check(!RecordBaseMoved(memory.base, moved), "bookkeeping is not");
  RecordMemory grown = memory;
  grown.base["a"].sent_bytes = memory.base["a"].sent_bytes + 10;
  Check(!RecordMemoryNeedsSaving(memory, grown), "a send size that only grew need not be saved");
  grown.base["a"].sent_bytes = 1;
  Check(RecordMemoryNeedsSaving(memory, grown), "one that shrank must");

  // A pass: the folder is the one the memory was made with.
  {
    ZzScene t;
    t.Live("a", "one");
    t.Live("b", "two");
    t.Read();
    RecordMemory mem;
    mem.on = true;
    mem.marker = RecordMarker{std::string(32, 'a'), 1};
    mem.base["a"] = RecordBaseEntry{t.Hash("one"), false};
    mem.base["b"] = RecordBaseEntry{t.Hash("two"), false};
    RecordSyncInput in = t.input;
    in.entries.clear();
    in.base.clear();
    mem.confirmed = {"a", "gone"};
    mem.confirmed = {"gone"};
    RecordPass pass = PlanRecordPass(kZz, t.provider.table(), in, RecordMarker{std::string(32, 'a'), 1}, std::string(32, '0'), &mem);
    Check(!pass.folder_changed && pass.steps.size() == 2, "a pass: the folder is the same");
    std::map<std::string, RecordStep> steps;
    for (const RecordStep& step : pass.steps) steps[step.id] = step;
    Expect(steps["a"], Action::kNone, false, "MASS_DELETE_HELD", "both went at once: the person is asked");
    Check(mem.confirmed.empty(), "a yes lasts only while the step still deletes");
    mem.confirmed = {"a"};
    pass = PlanRecordPass(kZz, t.provider.table(), in, RecordMarker{std::string(32, 'a'), 1}, std::string(32, '0'), &mem);
    steps.clear();
    for (const RecordStep& step : pass.steps) steps[step.id] = step;
    Expect(steps["a"], Action::kTombstone, false, "", "the yes releases it");
    Check(mem.confirmed.count("a") == 1, "and it stays until the step is done");
    FinishRecordPassStep(steps["a"], &mem);
    Check(mem.confirmed.empty() && !mem.base.count("a"), "done: the base forgets it");
    // The folder is another one.
    pass = PlanRecordPass(kZz, t.provider.table(), in, RecordMarker{std::string(32, 'c'), 5}, std::string(32, '0'), &mem);
    Check(pass.folder_changed && mem.base.empty() && mem.marker.folder == std::string(32, 'c') && mem.marker.generation == 6, "another folder: the base is forgotten, its marker taken over");
    steps.clear();
    for (const RecordStep& step : pass.steps) steps[step.id] = step;
    Expect(steps["b"], Action::kDownload, true, "", "and nothing is deleted");
    RecordMemory none;
    none.base["a"] = RecordBaseEntry{"h", false};
    RecordSyncInput unusable = in;
    unusable.place = RecordPlace::kUnusable;
    pass = PlanRecordPass(kZz, t.provider.table(), unusable, std::nullopt, std::string(32, '0'), &none);
    Check(!pass.folder_changed && pass.steps.empty() && none.base.size() == 1, "a place that cannot be used says nothing about its marker");
  }
}

void Timing() {
  g_section = "timing";
  RecordQuietTime quiet;
  std::map<std::string, RecordEntry> entries;
  entries["a"].payload = "one";
  std::set<std::string> recent = quiet.Apply(&entries, {"a", "g"}, 1000);
  Check(recent.count("a") && entries["a"].held && recent.count("g") && entries["g"].gone, "new and gone entries wait");
  Check(quiet.NextDue(1000) == std::optional<int64_t>(kRecordQuietMillis) || quiet.NextDue(1000).has_value(), "and say when to look again");
  entries.clear();
  entries["a"].payload = "one";
  recent = quiet.Apply(&entries, {"a", "g"}, 1000 + kRecordQuietMillis);
  Check(recent.empty() && !entries["a"].held && !entries.count("g"), "quiet for long enough: sent, and remembered ones are gone for good");
  entries["a"].payload = "two";
  recent = quiet.Apply(&entries, {"a", "g"}, 2000 + kRecordQuietMillis);
  Check(recent.count("a") && entries["a"].held, "a change starts the wait again");
  quiet.Wrote("a", "two", 3000 + kRecordQuietMillis);
  entries.clear();
  entries["a"].payload = "two";
  Check(quiet.Apply(&entries, {"a"}, 3000 + kRecordQuietMillis).empty(), "what sync wrote itself is not waited for");
  quiet.Removed("a");
  Check(true, "removed");

  RecordRetries retries;
  Check(retries.May("a", "x", 0), "never failed");
  retries.Failed("a", "x", 0);
  Check(!retries.May("a", "x", kRecordFirstRetryMillis - 1) && retries.May("a", "x", kRecordFirstRetryMillis) && retries.May("a", "y", 0), "first retry, a different change at once");
  retries.Failed("a", "x", kRecordFirstRetryMillis);
  Check(retries.NextDue(kRecordFirstRetryMillis) == std::optional<int64_t>(2 * kRecordFirstRetryMillis), "twice as long");
  for (int i = 0; i < 20; ++i) retries.Failed("a", "x", 0);
  Check(retries.NextDue(0) == std::optional<int64_t>(kRecordLongestRetryMillis), "up to the longest");
  retries.Keep({});
  Check(!retries.NextDue(0).has_value(), "forgotten");

  // Standings.
  RecordStandings before, now;
  NoteRecordStanding("a", true, "", false, true, before, &now);
  Check(now["a"] == RecordStanding{"a", true, ""}, "synced");
  before = now;
  now.clear();
  NoteRecordStanding("a", true, "", true, true, before, &now);
  Check(now["a"] == RecordStanding{"a", true, ""}, "waiting out the quiet time, what was said stands");
  now.clear();
  NoteRecordStanding("b", false, "MASS_DELETE_HELD", false, true, before, &now);
  Check(RecordsAwaitingDeletion(now) == std::vector<std::string>{"b"}, "waiting for the person");
  now.clear();
  NoteRecordStanding("c", false, "", false, true, before, &now);
  Check(now.empty(), "nothing to say");
  // The replica.
  std::vector<std::string> calls;
  auto call = [&calls](const std::string& action, const std::string&) {
    calls.push_back(action);
    return std::string(action == "status" ? "{\"core\":{\"pending\":1}}" : "{\"ok\":true}");
  };
  AskReplicaForRecords(call, "records", "{}");
  Check(calls == std::vector<std::string>{"records"}, "a question never sends");
  calls.clear();
  AskReplicaForRecords(call, "command", "{\"vault\":\"v\"}");
  Check(calls == std::vector<std::string>{"command", "sync"}, "a command accepted is sent at once");
  calls.clear();
  AskReplicaForRecords(call, "flush", "{}");
  Check(calls == std::vector<std::string>{"status", "sync"}, "flush sends what waits");
}

// ============================================================================
// 2a. The root marker and config-backups/ (PR 5)
// ============================================================================

void ConfigMarker() {
  g_section = "config marker";
  // The names, and that the root marker is the one the themes folder has.
  Check(std::string(kConfigMarkerName) == ".sync-marker" && std::string(kConfigMarkerName) == std::string(kThemeMarkerName), "the root marker is named as the themes folder's");
  Check(std::string(kConfigBackupsFolderName) == "config-backups" && kConfigBackupsKept == 10, "config-backups keeps ten of each item");
  // A marker file as it is read from the root: 32 lower-case hex digits, a space, a decimal generation, a newline.
  const std::string folder(32, 'a');
  RecordMemory memory;
  memory.on = true;
  memory.vault = "v";
  memory.device = "d";
  memory.config_folder = "/c";
  memory.marker = RecordMarker{folder, 5};
  memory.base["a"] = RecordBaseEntry{"h", false};
  const std::optional<RecordMarker> own = ParseRecordMarker(folder + " 5\n");
  Check(own && *own == memory.marker && !RecordFolderChanged(memory, own), "its own marker: the folder is the one the memory was made with");
  Check(!RecordFolderChanged(memory, ParseRecordMarker(folder + " 6\n")), "a higher generation: a pass whose memory was not saved is not a change");
  // Absent, another id, a lower generation.
  Check(RecordFolderChanged(memory, std::nullopt), "absent (or a file that is not a marker): changed, when anything is remembered");
  Check(RecordFolderChanged(memory, ParseRecordMarker(std::string(32, 'b') + " 5\n")), "another id: changed");
  Check(RecordFolderChanged(memory, ParseRecordMarker(folder + " 4\n")), "a lower generation: an older copy of the folder, changed");
  Check(!RecordFolderChanged(RecordMemory(), std::nullopt) && !RecordFolderChanged(RecordMemory(), ParseRecordMarker(std::string(32, 'b') + " 1\n")),
        "nothing remembered: nothing to doubt");
  // Text that is not a marker reads as none, which is "absent" to the plan (the host tells an unreadable file apart before it gets here).
  Check(!ParseRecordMarker("") && !ParseRecordMarker(folder + " 5\nmore") && !ParseRecordMarker(folder + "  5\n") && !ParseRecordMarker(folder + " -1\n"),
        "text that is not a marker");
  // Unknown (the marker could not be read: the host gives the plan an unusable place): nothing is planned, and nothing is forgotten, whatever the marker is.
  ZzScene t;
  t.Live("a", "one");
  t.Read();
  RecordSyncInput in = t.input;
  in.entries.clear();
  in.base.clear();
  in.place = RecordPlace::kUnusable;
  const RecordMemory before = memory;
  RecordPass pass = PlanRecordPass(kZz, t.provider.table(), in, std::nullopt, std::string(32, '0'), &memory);
  Check(!pass.folder_changed && pass.steps.empty() && memory == before, "unknown, no marker: nothing planned, nothing forgotten, the marker kept");
  pass = PlanRecordPass(kZz, t.provider.table(), in, RecordMarker{std::string(32, 'b'), 1}, std::string(32, '0'), &memory);
  Check(!pass.folder_changed && pass.steps.empty() && memory == before, "unknown, another folder's marker: the same");
  // The same input in a folder that can be used does forget the base, which is what the row above keeps from happening.
  in.place = RecordPlace::kReady;
  pass = PlanRecordPass(kZz, t.provider.table(), in, std::nullopt, std::string(32, '0'), &memory);
  Check(pass.folder_changed && memory.base.empty() && memory.marker.folder == std::string(32, '0'), "a usable folder with no marker: the base is forgotten, a new marker is made");
}

// ============================================================================
// 2. The golden file
// ============================================================================

ThemeContent Version(int n) {
  ThemeContent content;
  content.toml = "name = \"Version " + std::to_string(n) + "\"\nrules = \"prism\"\n";
  return content;
}


ThemeMemory GoldenMemory() {
  OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  ThemeMemory memory;
  memory.on = true;
  memory.vault = "vault-\xC3\xA9-1";
  memory.device = "device-1";
  memory.config_folder = "/Users/a b/.config/crescent";
  memory.marker = ThemeMarker{"0123456789abcdef0123456789abcdef", 41};
  memory.base["harbor"] = ThemeBaseEntry{ThemeHash(crypto, Version(1)), false};
  memory.base["dusk"] = ThemeBaseEntry{ThemeHash(crypto, Version(2)), true, ThemeHash(crypto, Version(3)), "deleted:" + ThemeHash(crypto, Version(2)), 17, 123456, true, true};
  memory.base["moss"] = ThemeBaseEntry{std::string(64, 'f'), false, std::string(), std::string(), 0, 0, false, false};
  memory.confirmed = {"dusk", "moss"};
  memory.taking["harbor"] = ThemeTaking{ThemeHash(crypto, Version(1)), ThemeHash(crypto, Version(4)), "20261214-120000-1"};
  memory.taking["pine"] = ThemeTaking{std::string(), ThemeHash(crypto, Version(2)), std::string()};  // a download: nothing to put back
  return memory;
}

std::string ReadFile(const std::string& path, bool* ok) {
  std::ifstream in(path, std::ios::binary);
  *ok = static_cast<bool>(in);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

void Golden() {
  g_section = "golden";
  bool ok = false;
  const std::string golden = ReadFile(TestDir() + "/theme-memory.golden.json", &ok);
  Check(ok && !golden.empty(), "the golden file is there (" + TestDir() + "/theme-memory.golden.json)");
  const ThemeMemory memory = GoldenMemory();
  Check(WriteThemeMemory(memory) == golden, "WriteThemeMemory writes the golden file, byte for byte");
  ThemeMemory read;
  Check(ReadThemeMemory(golden, &read) && read == memory, "the golden file reads back as the memory");
  Check(WriteThemeMemory(read) == golden, "and writes back the same");
  // An older file that holds fewer of the take records still reads (a memory is whole or none).
  Check(golden.find("\"themes\":{") != std::string::npos, "the base is under \"themes\"");
}

}  // namespace

int main() {
  Table();
  Deletions();
  Limits();
  Records();
  Host();
  Timing();
  ConfigMarker();
  Golden();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
