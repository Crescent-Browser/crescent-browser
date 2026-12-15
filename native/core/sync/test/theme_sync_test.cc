// Copyright 2026 Crescent Authors. MIT License.
// Theme sync's pure parts (theme_sync.h, SPEC 6.11): every row of the plan's table, the two rules that delete and when they may not, the limits, what content may
// travel, snapshot plus tail, and the `themeRecords` action. The record bytes and the joined computer's allowed ops are held by vectors/theme-records.json
// (vectors_more.cc); the guard in place is desktop_replica_test.cc; two computers around a Hub are two_desktop_test.cc. The host's part (theme_host.h: marker,
// memory, passes, quiet time and what is said) is here too.
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/model.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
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

using Action = ThemeStep::Action;
using Kind = ThemeRecord::Kind;

ThemeContent Version(int n) {
  ThemeContent content;
  content.toml = "name = \"Version " + std::to_string(n) + "\"\nrules = \"prism\"\n";
  return content;
}

// What the plan is given, built a theme at a time. The records come from the commands a computer would send, applied by the reducer.
struct Scene {
  OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  State state;
  int64_t seq = 0;
  ThemeSyncInput input;
  std::optional<int64_t> claimed;  // the state size the plan is told, when it is not the real one (another computer filled the vault after the read)

  Scene() { input.themes = ThemesDir::kReady; }
  std::string Hash(const ThemeContent& content) { return ThemeHash(crypto, content); }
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
  std::set<int> Parts(const std::string& id) {
    Read();
    return input.records.count(id) ? input.records[id].parts : std::set<int>();
  }
  std::vector<Replica::Pending> waiting;  // commands the view shows and the Hub has not confirmed
  void Read() {
    Check(ReadThemeRecords(provider.table(), CanonicalJson(ThemeRecordsAnswer(state, waiting)), &input), "the records are read");
    if (claimed) input.state_bytes = *claimed;
  }
  void Live(const std::string& id, const ThemeContent& content) { Apply(ThemePutCommand(crypto, id, content, Parts(id))); }
  void Deleted(const std::string& id, const ThemeContent& content) { Apply(ThemeDeleteCommand(id, Hash(content), Parts(id))); }
  void Row(const std::string& key, const Json& value) {
    Json op = Json::MakeObject();
    op.Set("op", "collection.put");
    op.Set("collection", "settings");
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
  void Folder(const std::string& id, const ThemeContent& content, bool held = false, bool loads = true) { input.folders[id] = ThemeFolder{held, loads, content}; }
  void Base(const std::string& id, const ThemeContent& content, bool no_delete = false) { input.base[id] = ThemeBaseEntry{Hash(content), no_delete}; }
  std::map<std::string, ThemeStep> Plan() {
    Read();
    std::map<std::string, ThemeStep> steps;
    for (ThemeStep& step : PlanThemeSync(provider.table(), input)) steps[step.id] = step;
    return steps;
  }
  ThemeStep Step(const std::string& id = "t") {
    auto steps = Plan();
    Check(steps.count(id) == 1, "there is a step for " + id);
    return steps[id];
  }
};

void Expect(const ThemeStep& step, Action action, bool synced, const std::string& reason, const std::string& what) {
  Check(step.action == action && step.synced == synced && step.reason == reason,
        what + ": action " + std::to_string(static_cast<int>(step.action)) + " synced " + std::to_string(step.synced) + " reason '" + step.reason + "'");
}
bool BaseIs(const ThemeStep& step, const std::string& hash, bool no_delete = false) { return step.base && step.base->hash == hash && step.base->no_delete == no_delete; }

void ApplyCommandOf(Scene* s, const ThemeStep& step) {
  Check(!step.command.empty(), step.id + ": there is a command to run (section " + g_section + ")");
  if (step.command.empty()) return;
  const Json args = ParseJson(step.command);
  const Json* command = args.Get("command");
  Check(command && ThemeOpsAllowed(*command->Get("ops")), step.id + ": a joined computer may send the planned command");
  if (command) s->Apply(*command);
}

void Table() {
  g_section = "table";
  const ThemeContent v1 = Version(1), v2 = Version(2), v3 = Version(3);
  {
    Scene s;
    s.Folder("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "no record, folder here");
    Check(step.content == v1 && step.hash == s.Hash(v1) && step.expected == s.Hash(v1) && BaseIs(step, s.Hash(v1)), "it sends the folder");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kLive && s.input.records["t"].content == v1, "and the records show it");
  }
  {
    Scene s;
    s.Live("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kDownload, true, "", "live record, no folder, no base");
    Check(step.content == v1 && step.expected.empty() && BaseIs(step, s.Hash(v1)), "it downloads the record");
  }
  {
    Scene s;
    s.Live("t", v1);
    s.Folder("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, true, "", "live record, folder equals it");
    Check(BaseIs(step, s.Hash(v1)), "in step: the base is set");
    s.Base("t", v2);
    Check(BaseIs(s.Step(), s.Hash(v1)), "whatever the base said");
  }
  {
    Scene s;
    s.Live("t", v2);
    s.Folder("t", v1);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kTake, true, "", "record differs, folder unchanged");
    Check(step.content == v2 && step.expected == s.Hash(v1) && BaseIs(step, s.Hash(v2)), "it takes the record");
  }
  {
    Scene s;
    s.Live("t", v1);
    s.Folder("t", v2);
    s.Base("t", v1);
    Expect(s.Step(), Action::kSend, true, "", "folder changed, record unchanged");
    s.Live("t", v3);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "folder and record both changed: the last to reach the Hub wins");
    Check(step.content == v2, "the folder goes");
  }
  {
    Scene s;
    s.Live("t", v1);
    s.Folder("t", v2);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "DIFFERENT_THEME", "record differs, no base");
    Check(!step.base && step.command.empty(), "nothing changes");
  }
  {
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kTombstone, false, "", "folder removed, record equals the base");
    Check(step.hash == s.Hash(v1) && !step.base, "it says which version was deleted");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kDeleted && s.input.records["t"].hash == s.Hash(v1) && s.input.records["t"].parts.empty(), "a deletion on record, the parts gone");
  }
  {
    Scene s;
    s.Live("t", v2);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kDownload, true, "", "folder removed, record newer than the base: an edit beats a deletion");
    Check(step.content == v2 && BaseIs(step, s.Hash(v2)), "it is downloaded");
  }
  {
    Scene s;
    s.Deleted("t", v1);
    s.Folder("t", v1);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kRemove, false, "", "deleted elsewhere, folder unchanged");
    Check(!step.base && step.expected == s.Hash(v1), "it goes to the backups");
    // The deleted version may be a later one this computer never got: the folder is still only what was in step.
    s.Deleted("t", v2);
    Expect(s.Step(), Action::kRemove, false, "", "deleted after a change this computer never saw");
  }
  {
    Scene s;
    s.Deleted("t", v1);
    s.Folder("t", v2);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "deleted elsewhere, folder changed: an edit beats a deletion");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kLive && s.input.records["t"].content == v2, "it is live again");
  }
  {
    Scene s;
    s.Deleted("t", v1);
    s.Folder("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "DELETED_ELSEWHERE", "deletion, no base, the folder is the deleted version");
    Check(!step.base, "left, unsynced");
    s.Folder("t", v2);
    Expect(s.Step(), Action::kSend, true, "", "deletion, no base, another version");
  }
  {
    Scene s;
    s.Deleted("t", v1);
    s.Base("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "", "deleted on both");
    Check(!step.base, "the base is forgotten");
    s.state = State();
    Check(!s.Step().base, "so is a base with neither folder nor record");
  }
  {
    Scene s;
    s.Folder("t", v1);
    s.Base("t", v1);
    Expect(s.Step(), Action::kSend, true, "", "a record that is missing deletes nothing: the folder is sent");
    s.input.folders.clear();
    Expect(s.Step(), Action::kNone, false, "", "and without the folder there is nothing to do");
  }
}

void Deletions() {
  g_section = "no deletion";
  const ThemeContent v1 = Version(1), v2 = Version(2);
  {  // The first pass after turning sync on.
    Scene s;
    s.Live("kept", v1);
    s.Base("kept", v1);       // removed while sync was off
    s.Deleted("gone", v1);
    s.Folder("gone", v1);     // deleted elsewhere while sync was off
    s.Base("gone", v1);
    HoldThemeDeletions(&s.input.base);
    auto steps = s.Plan();
    Expect(steps["kept"], Action::kDownload, true, "", "first pass: a folder missing here is downloaded, not deleted everywhere");
    Expect(steps["gone"], Action::kNone, false, "DELETED_ELSEWHERE", "first pass: nothing here is removed");
    Check(BaseIs(steps["gone"], s.Hash(v1), true), "and the entry stays held, so the next pass removes nothing either");
    for (const auto& [id, step] : steps) FinishThemeStep(step, &s.input.base);
    s.Folder("kept", v1);
    steps = s.Plan();
    Expect(steps["gone"], Action::kNone, false, "DELETED_ELSEWHERE", "second pass");
    Expect(steps["kept"], Action::kNone, true, "", "the downloaded one is in step");
    // In step again, a removal travels as usual.
    for (const auto& [id, step] : steps) FinishThemeStep(step, &s.input.base);
    s.input.folders.erase("kept");
    Expect(s.Step("kept"), Action::kTombstone, false, "", "a later removal travels");
    s.Folder("gone", v2);
    Expect(s.Step("gone"), Action::kSend, true, "", "an edit of a theme left behind sends it");
  }
  {  // A held download that fails: the entry still may not delete.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    HoldThemeDeletions(&s.input.base);
    Expect(s.Step(), Action::kDownload, true, "", "planned");
    Expect(s.Step(), Action::kDownload, true, "", "planned again when it was not done, never a deletion");
  }
  {  // The themes folder.
    Scene s;
    s.Live("a", v1);
    s.Base("a", v1);
    s.Deleted("b", v1);
    s.Base("b", v1);
    s.Folder("b", v1);
    s.input.themes = ThemesDir::kUnusable;
    Check(s.Plan().empty(), "an unreadable or linked themes folder: nothing at all");
    s.input.themes = ThemesDir::kMissing;
    s.input.folders.clear();
    auto steps = s.Plan();
    Expect(steps["a"], Action::kDownload, true, "", "a missing themes folder deletes nothing: the theme comes back");
    Expect(steps["b"], Action::kNone, false, "", "and a deletion on record has nothing to remove");
  }
  {  // Held: just removed, just changed, linked.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", ThemeContent(), true);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "HELD", "removed less than the quiet time ago: no deletion yet");
    Check(BaseIs(step, s.Hash(v1)), "the base stays");
    s.Folder("t", v1, true);
    s.Live("t", v2);
    Expect(s.Step(), Action::kNone, false, "HELD", "a held folder is not overwritten");
    s.Deleted("t", v2);
    Expect(s.Step(), Action::kNone, false, "HELD", "nor removed");
    s.state = State();
    Expect(s.Step(), Action::kNone, false, "HELD", "nor sent");
  }
  {  // A later format.
    Scene s;
    Json head = Json::MakeObject();
    head.Set("v", 2);
    s.Row("theme.t", head);
    s.Folder("t", v1);
    Expect(s.Step(), Action::kNone, false, "NEWER_RECORD", "a later format is never overwritten");
    s.Base("t", v1);
    s.input.folders.clear();
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "NEWER_RECORD", "nor deleted");
    Check(BaseIs(step, s.Hash(v1)), "the base stays");
  }
  {  // A record that is ignored.
    Scene s;
    s.Live("t", v1);
    s.Row("theme.t:0", "AAAA");
    s.Folder("t", v2);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "a broken record is as if there were none");
    ApplyCommandOf(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kLive, "and is replaced");
    s.Row("theme.t:0", "AAAA");
    s.input.folders.clear();
    s.Base("t", v2);
    const ThemeStep gone = s.Step();
    Expect(gone, Action::kNone, false, "BAD_RECORD", "a broken record never leads to a deletion or a download");
    Check(!gone.base, "the base is forgotten");
  }
}

void Content() {
  g_section = "content";
  OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  ThemeContent none;
  none.light = true;
  Check(ThemeContentProblem(none) == "NO_FILES", "light.mode alone is not a theme");
  ThemeContent nul = Version(1);
  nul.toml->push_back('\0');
  Check(ThemeContentProblem(nul) == "NOT_TEXT" && ThemeHash(crypto, nul).empty(), "a NUL byte");
  ThemeContent latin = Version(1);
  latin.colors = "# \xff\n";
  Check(ThemeContentProblem(latin) == "NOT_TEXT" && ThemeHash(crypto, latin).empty(), "not UTF-8");
  ThemeContent big = Version(1);
  const size_t room = kMaxThemePayloadBytes - ThemePayload(big).size();
  big.toml->append("#" + std::string(room - 1, 'x'));
  Check(ThemePayload(big).size() == kMaxThemePayloadBytes && ThemeContentProblem(big).empty(), "at the limit");
  Check(ThemePutCommand(crypto, "t", big, {}).Get("ops")->items().size() == 1 + kMaxThemeParts, "the largest theme takes every part");
  big.toml->push_back('x');
  Check(ThemeContentProblem(big) == "TOO_LARGE", "one byte over");
  ThemeContent huge = Version(1);
  huge.colors = std::string(200 * 1024, 'a');
  Check(ThemeContentProblem(huge) == "TOO_LARGE", "a huge file");
  ThemeContent toml;
  toml.toml = "name = \n";
  Check(ThemeContentProblem(toml) == "BAD_TOML", "crescent.toml does not parse");
  ThemeContent colors = Version(1);
  colors.colors = "background = \n";
  Check(ThemeContentProblem(colors) == "BAD_PALETTE", "colors.toml does not parse");
  auto refused = [&](const std::string& id, const ThemeContent& content) {
    try {
      ThemePutCommand(crypto, id, content, {});
    } catch (const ProtocolError&) {
      return true;
    }
    return false;
  };
  for (const ThemeContent& bad : {none, nul, big, toml, colors}) Check(refused("t", bad), "no command for content that cannot travel");
  for (const char* id : {"prism", "omarchy", "Harbor", "-a", ""}) Check(refused(id, Version(1)) && !SyncableThemeId(id), std::string("no command for the id ") + id);

  // What is received is checked the same way: a record made by hand with files that do not parse is not taken.
  for (const ThemeContent& bad : {toml, colors}) {
    const std::string payload = ThemePayload(bad);
    Json records = Json::MakeObject();
    Json head = Json::MakeObject();
    head.Set("v", 1);
    head.Set("hash", ThemeHash(crypto, bad));
    head.Set("bytes", payload.size());
    head.Set("parts", 1);
    records.Set("theme.t", std::move(head));
    records.Set("theme.t:0", Base64(ToBytes(payload)));
    Check(ThemeRecordsFrom(crypto, records)["t"].kind == Kind::kBroken, "a received theme that does not parse is refused");
  }
  ThemeSyncInput out;
  out.records["t"].kind = Kind::kLive;
  Check(!ReadThemeRecords(provider.table(), "{\"ok\":false,\"error\":\"NOT_READY\"}", &out) && !ReadThemeRecords(provider.table(), "not json", &out) &&
            !ReadThemeRecords(provider.table(), "{\"ok\":true,\"records\":{}}", &out) && out.records.empty(),
        "an answer that is not one");

  // Only a theme that loads and can travel is sent; being unable to send never stops an unchanged folder from following the others.
  for (const ThemeContent& bad : {nul, toml}) {
    Scene s;
    s.Folder("t", bad);
    const ThemeStep step = s.Step();
    Check(step.action == Action::kNone && !step.synced && !step.base && step.reason == ThemeContentProblem(bad), "content that cannot travel stays here: " + step.reason);
    s.Base("t", Version(1));
    s.Live("t", Version(2));
    const ThemeStep edited = s.Step();
    Check(edited.action == Action::kNone && BaseIs(edited, s.Hash(Version(1))), "a half saved edit is neither sent nor overwritten");
    s.input.base.clear();
    Check(s.Step().reason == "DIFFERENT_THEME", "without a base it is another theme");
  }
  {
    Scene s;
    s.Folder("t", Version(1), false, false);
    Expect(s.Step(), Action::kNone, false, "NOT_LOADING", "a theme that does not load is not sent");
    s.Live("t", Version(1));
    Expect(s.Step(), Action::kNone, true, "", "equal to the record, it is in step (its base theme may still be on the way)");
    s.Base("t", Version(1));
    s.Live("t", Version(2));
    Expect(s.Step(), Action::kTake, true, "", "unchanged, it follows");
  }
  {
    Scene s;
    for (const char* id : {"prism", "omarchy", "Bad"}) {
      s.Folder(id, Version(1));
      s.input.base[id] = ThemeBaseEntry{std::string(64, 'a'), false};
    }
    s.input.records["lumen"].kind = Kind::kLive;
    Check(PlanThemeSync(s.provider.table(), s.input).empty(), "reserved and bad names are never planned, folder, record or base");
  }
}

// A theme of `bytes` or a little more: several parts when large.
ThemeContent Sized(int n, size_t bytes) {
  ThemeContent content = Version(n);
  content.toml->append("#" + std::string(bytes, 'x'));
  return content;
}

// What the host does with a step that runs a command: the Hub applies it (or as much of it as fits), and the step is finished whatever the records then show.
void Run(Scene* s, const ThemeStep& step) {
  ApplyCommandOf(s, step);
  FinishThemeStep(step, &s->input.base);
}

bool Quiet(Scene* s, const std::string& reason) {
  for (int pass = 0; pass < 3; ++pass) {
    const ThemeStep step = s->Step();
    if (step.action != Action::kNone || !step.command.empty() || step.synced || step.reason != reason) {
      std::fprintf(stderr, "pass %d: action %d reason '%s'\n", pass, static_cast<int>(step.action), step.reason.c_str());
      return false;
    }
    FinishThemeStep(step, &s->input.base);
  }
  return true;
}

void FullVault() {
  g_section = "full vault";
  const ThemeContent v1 = Version(1), big = Sized(2, 9000), other = Sized(3, 9000);
  {  // Known to be full: nothing is sent at all.
    Scene s;
    s.state.bytes = kStateBudget;
    s.Folder("t", v1);
    Check(Quiet(&s, "VAULT_FULL") && !s.input.base.count("t"), "a new theme in a full vault");
    s.state.bytes = 0;
    s.Live("t", v1);
    s.state.bytes = kStateBudget;
    s.Base("t", v1);
    s.Folder("t", big);
    Check(Quiet(&s, "VAULT_FULL") && s.input.records["t"].content == v1, "an edit that grows");
    s.input.folders.clear();
    Expect(s.Step(), Action::kTombstone, false, "", "a deletion only shrinks: it goes even then");
  }
  {  // The room needed is what the reducer counts, to the byte.
    Scene s;
    s.Folder("t", big);
    s.claimed = 0;
    Scene copy;
    ApplyCommandOf(&copy, s.Step());
    const int64_t takes = copy.state.bytes;
    s.claimed = kStateBudget - takes;
    Expect(s.Step(), Action::kSend, true, "", "just fits");
    s.claimed = kStateBudget - takes + 1;
    Expect(s.Step(), Action::kNone, false, "VAULT_FULL", "one byte short");
    s.claimed = kStateBudget - takes - 1000;
    s.Folder("u", Version(7));
    auto steps = s.Plan();
    Expect(steps["t"], Action::kSend, true, "", "the first of two");
    Expect(steps["u"], Action::kSend, true, "", "the second fits too");
    s.claimed = kStateBudget - takes;
    steps = s.Plan();
    Expect(steps["t"], Action::kSend, true, "", "the first takes the room");
    Expect(steps["u"], Action::kNone, false, "VAULT_FULL", "the second does not");
  }
  {  // Filled by another computer after the read, a new theme: nothing is written. One attempt.
    Scene s;
    s.state.bytes = kStateBudget;
    s.claimed = 0;
    s.Folder("t", big);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "the plan did not know");
    Run(&s, step);
    s.Read();
    Check(!s.input.records.count("t"), "nothing fitted");
    Check(Quiet(&s, "VAULT_FULL"), "not sent again, though the plan still thinks there is room");
    s.claimed.reset();
    Check(Quiet(&s, "VAULT_FULL"), "nor when it knows better");
    s.claimed = 0;
    s.Folder("t", other);
    const ThemeStep edited = s.Step();
    Expect(edited, Action::kSend, true, "", "the folder changed: one more attempt");
    Run(&s, edited);
    Check(Quiet(&s, "VAULT_FULL"), "and no more");
    s.state.bytes = 0;
    s.claimed.reset();
    s.input.folders.erase("t");
    Check(s.Step().action == Action::kNone && !s.Step().base, "removing a theme that never arrived forgets it");
  }
  {  // The same for an edit of a theme there is, which arrives half: the head, no bigger than the old one, goes in; the larger parts do not.
    const ThemeContent old = Sized(1, 1500);  // the head's length figure has as many digits as the edit's
    Scene s;
    s.Live("t", old);
    s.Base("t", old);
    s.state.bytes = kStateBudget;
    s.claimed = 0;
    s.Folder("t", big);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "the plan did not know");
    Run(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kBroken && s.input.records["t"].hash == s.Hash(big), "half written reads as broken, never as a mix");
    Check(Quiet(&s, "VAULT_FULL"), "this computer does not send it again");

    // The other computers do not take up the sending.
    const ThemeSyncInput mine = s.input;
    s.input.folders = {};
    s.input.base = {};
    s.Folder("t", old);
    s.Base("t", old);
    Check(Quiet(&s, "BAD_RECORD"), "a computer unchanged since the version before");
    s.input.base = {};
    s.Folder("t", other);
    const ThemeStep newcomer = s.Step();
    Expect(newcomer, Action::kSend, true, "", "one with nothing remembered tries once");
    Run(&s, newcomer);
    Check(Quiet(&s, "VAULT_FULL"), "once");
    s.input.folders = mine.folders;
    s.input.base = mine.base;
    Check(Quiet(&s, "BAD_RECORD"), "and the first does not answer it");
    s.state.bytes = 0;
    s.claimed.reset();
    s.Live("t", old);
    Expect(s.Step(), Action::kTake, true, "", "the record changed: the plan acts again");
  }
  {  // A revival that does not fit leaves the deletion on record, and the folder is not removed for it.
    Scene s;
    s.Deleted("t", v1);
    s.Base("t", v1);
    s.Folder("t", big);
    s.state.bytes = kStateBudget;
    s.claimed = 0;
    Run(&s, s.Step());
    s.Read();
    Check(s.input.records["t"].kind == Kind::kDeleted, "still deleted");
    Check(Quiet(&s, "VAULT_FULL"), "the folder stays, and is not sent again");
  }
  {  // The Hub kept none of an edit: the old version does not come back over the folder, and removing the folder still deletes the theme.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", big);
    FinishThemeStep(s.Step(), &s.input.base);  // the command was accepted and changed nothing
    Check(Quiet(&s, "VAULT_FULL"), "neither sent again nor overwritten");
    s.input.folders.clear();
    Expect(s.Step(), Action::kTombstone, false, "", "removed here: deleted");
    s.Folder("t", big);
    HoldThemeDeletions(&s.input.base);
    Check(Quiet(&s, "VAULT_FULL"), "switching sync off and on does not start it again");
    s.Live("t", other);
    Expect(s.Step(), Action::kTake, true, "", "another computer's later version is taken");
    s.Deleted("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "another computer deleted the version the edit was sent over: the edit beats it");
    Check(step.content == big, "the folder goes");
  }
  {  // A row there already is not counted again: an edit of the same size fits in very little room.
    Scene s;
    s.Live("t", Sized(1, 9000));
    s.Base("t", Sized(1, 9000));
    s.Folder("t", Sized(2, 9000));
    s.claimed = kStateBudget - 64;
    Expect(s.Step(), Action::kSend, true, "", "the same size");
  }
  {  // A send that did take is forgotten once the records show it.
    Scene s;
    s.Folder("t", v1);
    Run(&s, s.Step());
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, true, "", "in step");
    Check(step.base && step.base->sent.empty() && step.base->sent_over.empty(), "nothing left of the send");
    FinishThemeStep(step, &s.input.base);
    s.state = State();
    Expect(s.Step(), Action::kSend, true, "", "a record that goes missing is sent again");
  }
  {  // Why the parts are not written before the head: a part replaces its row, so an old head does not keep an old version, in either order.
    const ThemeContent old = Sized(1, 1500);
    Scene s;
    s.Live("t", old);
    const Json command = ThemePutCommand(s.crypto, "t", Sized(2, 8000), {0});
    const std::vector<Json>& ops = command.Get("ops")->items();
    auto only = [&s](const std::vector<Json>& list, const std::vector<Json>& wanted) {
      Json some = Json::MakeArray();
      for (const Json& op : wanted) some.Push(op);
      Json actor = Json::MakeObject();
      actor.Set("type", "user");
      Json partial = Json::MakeObject();
      partial.Set("actor", std::move(actor));
      partial.Set("ops", std::move(some));
      Scene copy;
      copy.state = s.state;
      copy.state.bytes = list.empty() ? 0 : kStateBudget;
      copy.Apply(std::move(partial));
      copy.Read();
      return copy.input.records["t"];
    };
    Check(ops.size() == 4, "a head and three parts");
    Check(only({}, {ops[0]}).kind == Kind::kBroken, "the new head over the old part");
    Check(only({}, {ops[1], ops[2], ops[3]}).kind == Kind::kBroken, "the new parts under the old head");
    const ThemeRecord beyond = only({}, {ops[2], ops[3]});
    Check(beyond.kind == Kind::kLive && beyond.content == old, "rows past the head's count leave the old version");
    Check(only(ops, {ops[0], ops[1], ops[2], ops[3]}).kind == Kind::kBroken, "head first at a full vault");
    Check(only(ops, {ops[1], ops[2], ops[3], ops[0]}).kind == Kind::kBroken, "parts first at a full vault: the head still goes in");
  }
}

// A joined computer: the view shows a command before the Hub has taken it.
void Queued() {
  g_section = "queued";
  const ThemeContent v1 = Version(1), big = Sized(2, 9000);
  Scene s;
  s.Live("t", v1);
  s.Base("t", v1);
  s.Folder("t", big);
  const ThemeStep step = s.Step();
  Expect(step, Action::kSend, true, "", "an edit");
  FinishThemeStep(step, &s.input.base);
  const int64_t used = s.input.state_bytes;
  auto queue = [&s](Json command, const std::string& id) {
    command.Set("v", 2);
    command.Set("id", id);
    command.Set("cause", id);
    s.waiting.push_back({command, s.seq});
  };
  queue(*ParseJson(step.command).Get("command"), "q1");
  s.Read();
  Check(s.input.records["t"].queued && s.input.records["t"].content == big, "the records show what waits");
  Check(s.input.state_bytes > used + 8000, "and it counts in the size");
  const ThemeStep waits = s.Step();
  Expect(waits, Action::kNone, true, "", "nothing is done while it waits");
  Check(waits.base && waits.base->sent == s.Hash(big), "and the send is still remembered");
  FinishThemeStep(waits, &s.input.base);
  s.Folder("t", Version(4));
  Expect(s.Step(), Action::kNone, false, "", "not even for a newer edit");
  s.input.folders.clear();
  Expect(s.Step(), Action::kNone, false, "", "or a removal");
  // The Hub, full by then, keeps none of it.
  s.Folder("t", big);
  s.waiting.clear();
  Check(Quiet(&s, "VAULT_FULL"), "the old version does not come over the edit");

  // A node command that waits adds to the size; it writes no theme.
  Json op = Json::MakeObject();
  op.Set("op", "node.create");
  op.Set("id", "p1");
  op.Set("type", "profile");
  op.Set("parent", "root");
  op.Set("pos", "a");
  Json ops = Json::MakeArray();
  ops.Push(std::move(op));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  s.Read();
  const int64_t before = s.input.state_bytes;
  queue(command, "q2");
  s.Read();
  Check(s.input.state_bytes > before + 64 && !s.input.records["t"].queued, "a node command");
  // A queued command that no longer fits shows as the view has it: not at all, and still waiting.
  s.waiting.clear();
  s.state.bytes = kStateBudget;
  queue(ThemePutCommand(s.crypto, "u", big, {}), "q3");
  s.Read();
  Check(s.input.records["u"].queued && s.input.records["u"].kind == Kind::kNone, "refused in the view");
}

void MassDelete() {
  g_section = "mass delete";
  const ThemeContent v1 = Version(1), v2 = Version(2), v3 = Version(3);
  auto three = [&](Scene* s) {
    int n = 0;
    for (const char* id : {"a", "b", "c"}) {
      const ThemeContent content = Version(++n);
      s->Live(id, content);
      s->Base(id, content);
      s->Folder(id, content);
    }
  };
  auto held = [](std::map<std::string, ThemeStep>& steps, const char* id) {
    const ThemeStep& step = steps[id];
    return step.action == Action::kNone && step.command.empty() && !step.synced && step.reason == "MASS_DELETE_HELD" && step.base.has_value();
  };
  {
    Scene s;
    three(&s);
    s.input.folders.clear();
    auto steps = s.Plan();
    Check(held(steps, "a") && held(steps, "b") && held(steps, "c"), "an empty themes folder deletes nothing");
    for (const auto& [id, step] : steps) FinishThemeStep(step, &s.input.base);
    steps = s.Plan();
    Check(held(steps, "a") && held(steps, "b") && held(steps, "c"), "nor on a later pass");
    s.input.confirm_mass_delete = {"a", "b", "c"};
    steps = s.Plan();
    for (const char* id : {"a", "b", "c"}) Expect(steps[id], Action::kTombstone, false, "", "the person said yes");
    s.input.confirm_mass_delete = {};
    HoldThemeDeletions(&s.input.base);
    steps = s.Plan();
    for (const char* id : {"a", "b", "c"}) Expect(steps[id], Action::kDownload, true, "", "or wants them back");
  }
  {  // Some of them is an ordinary deletion.
    Scene s;
    three(&s);
    s.input.folders.erase("a");
    Expect(s.Step("a"), Action::kTombstone, false, "", "one of three");
    s.input.folders.erase("b");
    auto steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "two of three");
    Expect(steps["b"], Action::kTombstone, false, "", "both go");
  }
  {  // The only synced theme.
    Scene s;
    s.Live("a", v1);
    s.Base("a", v1);
    s.Live("b", v2);   // never here
    s.Deleted("c", v3);
    s.Base("c", v3);   // deleted elsewhere: not one the vault has
    auto steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "the only one the vault has of those remembered");
  }
  {  // Gone at slightly different moments: the second is still inside its quiet time.
    Scene s;
    s.Live("a", v1);
    s.Base("a", v1);
    s.Live("b", v2);
    s.Base("b", v2);
    s.input.folders["b"] = ThemeFolder{true, true, ThemeContent(), true};
    auto steps = s.Plan();
    Check(held(steps, "a"), "a folder just gone counts as going");
    Check(steps["b"].reason == "HELD" && steps["b"].base && steps["b"].base->mass_held, "and it is part of the question already");
    s.input.folders["b"] = ThemeFolder{false, true, v2, true};
    Check(s.Step("b").reason == "HELD" && s.Step("b").action == Action::kNone && s.Step("b").expected.empty(), "gone says held by itself");
    s.Folder("b", v2, true);
    Expect(s.Step("a"), Action::kTombstone, false, "", "one that is there but held does not");
    s.input.folders.clear();
    s.Folder("new", v3);  // the folder was replaced by another one
    steps = s.Plan();
    Check(held(steps, "a") && held(steps, "b"), "new themes beside them change nothing");
    Expect(steps["new"], Action::kSend, true, "", "and are sent");
  }
  {  // Another themes folder than the one remembered: nothing remembered counts.
    Scene s;
    three(&s);
    s.input.folders.erase("a");
    s.Deleted("b", v2);
    s.Folder("c", v1);  // c: an older copy than the record
    s.Live("d", v1);
    s.Folder("d", v1);
    s.Base("d", v2);
    s.input.themes_folder_changed = true;
    s.input.confirm_mass_delete = {"a"};
    auto steps = s.Plan();
    Expect(steps["a"], Action::kDownload, true, "", "nothing is deleted in the vault: the theme comes back");
    Expect(steps["b"], Action::kNone, false, "DELETED_ELSEWHERE", "nor here");
    Expect(steps["c"], Action::kNone, false, "DIFFERENT_THEME", "an older version is not pushed over a newer one");
    Expect(steps["d"], Action::kNone, true, "", "an identical folder is in step again");
    Check(!steps["b"].base && !steps["c"].base && BaseIs(steps["d"], s.Hash(v1)), "only what is in step is remembered");
    // The limits' refusal does not bring the old entry back either.
    s.state.bytes = kStateBudget;
    s.input.records.clear();
    s.Folder("e", v1);
    s.Base("e", v2);
    Check(s.Step("e").reason == "VAULT_FULL" && !s.Step("e").base, "a send that cannot be made remembers nothing");
    s.state.bytes = 0;
    s.input.themes_folder_changed = false;
    s.input.confirm_mass_delete = {};
    steps = s.Plan();
    Expect(steps["b"], Action::kRemove, false, "", "the same folder: a removal again");
  }
}

// The themes the person confirmed are released, and no others.
// A remembered theme that could not be looked at (the file system answered with an error, not "not there") may be removed too: no deletion is sent while any is in that
// state, and the question about deleting every theme is not skipped because that one was missing from the count.
void UnlookedThemes() {
  g_section = "unlooked";
  const ThemeContent v1 = Version(1), v2 = Version(2);
  auto two = [&](Scene* s) {
    s->Live("a", v1);
    s->Base("a", v1);
    s->Live("b", v2);
    s->Base("b", v2);
  };
  {  // The one that cannot be looked at is held, and not known to be gone: the other one's removal waits.
    Scene s;
    two(&s);
    ThemeFolder cannot;
    cannot.held = true;
    cannot.unlooked = true;
    s.input.folders["b"] = cannot;
    auto steps = s.Plan();
    Expect(steps["a"], Action::kNone, false, "HELD", "removed, while the other cannot be looked at");
    Check(steps["a"].command.empty() && steps["a"].base && steps["a"].base->hash == s.Hash(v1), "nothing is sent and it is still remembered");
    Expect(steps["b"], Action::kNone, false, "HELD", "the one that cannot be looked at");
    Check(steps["b"].base && steps["b"].base->hash == s.Hash(v2) && !steps["b"].base->mass_held, "and it is still remembered");
    // The same with the other one merely held (a changed folder, a link): an ordinary deletion, as before.
    s.Folder("b", v2, /*held=*/true);
    steps = s.Plan();
    Expect(steps["a"], Action::kTombstone, false, "", "the other is only held: an ordinary deletion");
    // And once it can be looked at, and is gone too, the question is asked, not the deletions sent.
    s.input.folders.erase("b");
    steps = s.Plan();
    Check(steps["a"].reason == "MASS_DELETE_HELD" && steps["b"].reason == "MASS_DELETE_HELD", "both gone and looked at: the person is asked");
  }
  {  // The count of three: two gone, one cannot be looked at: neither deletion goes.
    Scene s;
    for (const char* id : {"a", "b", "c"}) {
      const ThemeContent content = Version(id[0] - 'a' + 1);
      s.Live(id, content);
      s.Base(id, content);
    }
    ThemeFolder cannot;
    cannot.held = true;
    cannot.unlooked = true;
    s.input.folders["c"] = cannot;
    auto steps = s.Plan();
    Check(steps["a"].action == Action::kNone && steps["b"].action == Action::kNone && steps["a"].reason == "HELD" && steps["b"].reason == "HELD", "two of three gone: none is sent");
  }
  {  // A theme that only the records have is not remembered: it does not hold anything back.
    Scene s;
    s.Live("a", v1);
    s.Base("a", v1);
    s.Live("z", v2);
    ThemeFolder cannot;
    cannot.held = true;
    cannot.unlooked = true;
    s.input.folders["z"] = cannot;
    Expect(s.Step("a"), Action::kTombstone, false, "", "not remembered: an ordinary deletion");
  }
  {  // `unlooked` implies `held`, even where the host left `held` false: nothing is done with the theme, and it keeps no version to compare.
    Scene s;
    two(&s);
    ThemeFolder bare;
    bare.unlooked = true;
    s.input.folders["b"] = bare;
    auto steps = s.Plan();
    Expect(steps["b"], Action::kNone, false, "HELD", "unlooked alone is held");
    Check(steps["b"].expected.empty() && steps["b"].command.empty() && steps["b"].base && steps["b"].base->hash == s.Hash(v2), "with no version, nothing sent, and still remembered");
    Expect(steps["a"], Action::kNone, false, "HELD", "and the other's removal waits");
  }
  {  // A theme that could not be looked at is never "back": the question asked about it stays asked. Both removed and asked about; one is restored and the other cannot be looked at;
     // when it can be, and is still gone, its deletion must not go out without the question.
    Scene s;
    two(&s);
    auto finish = [&s](std::map<std::string, ThemeStep>& steps) {
      for (auto& [id, step] : steps) {
        Check(step.action != Action::kTombstone, "no deletion is sent while the question is open");
        FinishThemeStep(step, &s.input.base);
      }
    };
    auto steps = s.Plan();
    Check(steps["a"].reason == "MASS_DELETE_HELD" && steps["b"].reason == "MASS_DELETE_HELD", "both gone: the person is asked");
    finish(steps);
    Check(s.input.base["a"].mass_held && s.input.base["b"].mass_held, "and the question is remembered for both");
    s.Folder("a", v1);  // restored
    ThemeFolder cannot;
    cannot.held = true;
    cannot.unlooked = true;
    s.input.folders["b"] = cannot;
    steps = s.Plan();
    finish(steps);
    Check(!s.input.base["a"].mass_held, "the restored one is not asked about any more");
    Check(s.input.base["b"].mass_held && s.input.base["b"].hash == s.Hash(v2) && !s.input.base["b"].no_delete, "the one that could not be looked at is asked about still, and as it was");
    s.input.folders.erase("b");  // the error is gone and it is still missing
    steps = s.Plan();
    Expect(steps["b"], Action::kNone, false, "MASS_DELETE_HELD", "still gone: its deletion waits for the person's answer");
    Check(steps["b"].command.empty(), "and nothing is sent");
  }
}

void Confirmation() {
  g_section = "confirmation";
  Scene s;
  for (const char* id : {"a", "b", "c"}) {
    s.Live(id, Version(1));
    s.Base(id, Version(1));
  }
  auto finish = [&s](std::map<std::string, ThemeStep>& steps) {
    for (auto& [id, step] : steps) {
      if (step.action == Action::kTombstone) ApplyCommandOf(&s, step);
      FinishThemeStep(step, &s.input.base);
    }
  };
  auto steps = s.Plan();
  finish(steps);
  Check(s.input.base["a"].mass_held && s.input.base["b"].mass_held && s.input.base["c"].mass_held, "the question is remembered");
  s.input.confirm_mass_delete = {"a", "b"};  // c came to the question later: the answer does not cover it
  steps = s.Plan();
  Expect(steps["a"], Action::kTombstone, false, "", "confirmed");
  Expect(steps["b"], Action::kTombstone, false, "", "confirmed too");
  Expect(steps["c"], Action::kNone, false, "MASS_DELETE_HELD", "not confirmed");
  finish(steps);
  s.input.confirm_mass_delete = {};
  steps = s.Plan();
  Expect(steps["c"], Action::kNone, false, "MASS_DELETE_HELD", "held although it is now the only one");
  finish(steps);

  // Back, then removed by itself: an ordinary deletion again.
  s.Folder("c", Version(1));
  steps = s.Plan();
  finish(steps);
  Check(!s.input.base["c"].mass_held, "back: forgotten");
  s.input.folders.clear();
  Expect(s.Step("c"), Action::kTombstone, false, "", "the only synced theme");
  // A folder that is back while something keeps it from being synced is not waiting for the answer either.
  s.input.base["c"].mass_held = true;
  s.Folder("c", Version(1), true);
  Check(!s.Step("c").base->mass_held, "there, though held");

  // One of the held themes comes back: the others stay held.
  Scene r;
  for (const char* id : {"a", "b"}) {
    r.Live(id, Version(1));
    r.Base(id, Version(1));
  }
  steps = r.Plan();
  for (auto& [id, step] : steps) FinishThemeStep(step, &r.input.base);
  r.Folder("a", Version(1));
  steps = r.Plan();
  Expect(steps["b"], Action::kNone, false, "MASS_DELETE_HELD", "one restored does not delete the rest everywhere");
  // "No, bring them back."
  HoldThemeDeletions(&r.input.base);
  Check(!r.input.base["b"].mass_held, "the answer is no");
  Expect(r.Step("b"), Action::kDownload, true, "", "and it comes back");

  // Held, then edited elsewhere: it is downloaded, and the entry of the download is an ordinary one.
  Scene d;
  for (const char* id : {"a", "b"}) {
    d.Live(id, Version(1));
    d.Base(id, Version(1));
  }
  d.Live("b", Version(2));
  steps = d.Plan();
  Expect(steps["a"], Action::kNone, false, "MASS_DELETE_HELD", "all gone");
  Expect(steps["b"], Action::kDownload, true, "", "the newer one comes");
  Check(!steps["b"].base->mass_held, "not held");

  // Both gone, then both back, and the edit of one has to wait for room: removing that one alone later is an ordinary deletion, not the old question.
  Scene f;
  for (const char* id : {"a", "b"}) {
    f.Live(id, Version(1));
    f.Base(id, Version(1));
  }
  steps = f.Plan();
  for (auto& [id, step] : steps) FinishThemeStep(step, &f.input.base);
  Check(f.input.base["a"].mass_held && f.input.base["b"].mass_held, "both asked about");
  f.Folder("a", Sized(2, 9000));
  f.Folder("b", Version(1));
  f.claimed = kStateBudget;
  steps = f.Plan();
  Expect(steps["a"], Action::kNone, false, "VAULT_FULL", "the edit waits for room");
  for (auto& [id, step] : steps) FinishThemeStep(step, &f.input.base);
  Check(!f.input.base["a"].mass_held && !f.input.base["b"].mass_held, "back: the question is over for both");
  f.claimed.reset();
  f.input.folders.erase("a");
  Expect(f.Step("a"), Action::kTombstone, false, "", "removed by itself later: deleted, not held");
}

void UnreadableRecord() {
  g_section = "unreadable record";
  const ThemeContent v1 = Version(1), v2 = Version(2);
  Scene s;
  // A newer build wrote something this one cannot read: here, a payload with a member it does not know.
  const std::string payload = "{\"image\":\"a\",\"toml\":\"\"}";
  Json head = Json::MakeObject();
  head.Set("v", 1);
  head.Set("hash", Hex(s.crypto.Sha256(ToBytes(payload))));
  head.Set("bytes", payload.size());
  head.Set("parts", 1);
  s.Row("theme.t", head);
  s.Row("theme.t:0", Base64(ToBytes(payload)));
  s.Folder("t", v1);
  s.Base("t", v1);
  s.Read();
  Check(s.input.records["t"].kind == Kind::kBroken, "it reads as broken");
  Check(Quiet(&s, "BAD_RECORD") && s.input.base["t"].hash == s.Hash(v1), "an unchanged folder does not undo it");
  s.Folder("t", v2);
  Expect(s.Step(), Action::kSend, true, "", "an edit here goes over it");
  s.input.base.clear();
  s.Folder("t", v1);
  Expect(s.Step(), Action::kSend, true, "", "and so does a folder with nothing remembered");
}

// A send into a vault another computer has filled since the records were read: the plan was told there was room.
ThemeStep SendIntoFull(Scene* s, const std::string& id = "t") {
  s->state.bytes = kStateBudget;
  s->claimed = 0;
  const ThemeStep step = s->Step(id);
  Run(s, step);
  s->claimed.reset();
  return step;
}

void Pass(Scene* s, const std::string& id = "t") { FinishThemeStep(s->Step(id), &s->input.base); }

// A first send that never arrived says nothing about another computer's theme of the same name.
void FirstSend() {
  g_section = "first send";
  const ThemeContent mine = Sized(2, 9000), theirs = Version(3), v4 = Version(4);
  {
    Scene s;
    s.Folder("t", mine);
    const ThemeStep sent = SendIntoFull(&s);
    Expect(sent, Action::kSend, true, "", "first send");
    s.state.bytes = 0;
    s.Live("t", theirs);
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "DIFFERENT_THEME", "another computer's own theme of the same name takes nothing");
    Check(!step.base && step.command.empty(), "and nothing is remembered");
    FinishThemeStep(step, &s.input.base);
    s.Folder("t", v4);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "an edit here does not go over it either");
  }
  {  // The same with an edit made before the other theme was seen.
    Scene s;
    s.Folder("t", mine);
    SendIntoFull(&s);
    s.state.bytes = 0;
    s.Live("t", theirs);
    s.Folder("t", v4);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "edited since the send: still not the same theme");
  }
  {  // Sent twice, never arrived: still nothing in common.
    Scene s;
    s.Folder("t", mine);
    SendIntoFull(&s);
    s.Folder("t", v4);
    SendIntoFull(&s);
    s.state.bytes = 0;
    s.Live("t", theirs);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "two sends that did not arrive");
  }
  {  // Retried when there was room, and not arrived that time either.
    Scene s;
    s.Folder("t", mine);
    SendIntoFull(&s);
    Pass(&s);
    s.state.bytes = 1000;
    const ThemeStep retry = s.Step();
    Expect(retry, Action::kSend, true, "", "the retry");
    Check(retry.base && retry.base->only_sent, "still only sent");
    s.state.bytes = kStateBudget;
    s.claimed = 1000;
    Run(&s, retry);
    s.state.bytes = 0;
    s.claimed.reset();
    s.Live("t", theirs);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "a retry that did not arrive");
  }
  {  // Another computer's theme made and deleted: ours is not removed for it, it is sent.
    Scene s;
    s.Folder("t", mine);
    SendIntoFull(&s);
    s.state.bytes = 0;
    s.Deleted("t", theirs);
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "the deletion of another theme does not remove this one");
    Check(step.base && step.base->only_sent, "still only sent");
  }
  {  // It did arrive, though this computer never saw it: the records holding that very version say so.
    Scene s;
    s.Folder("t", mine);
    Run(&s, s.Step());
    s.Folder("t", v4);
    const ThemeStep edit = s.Step();
    Expect(edit, Action::kSend, true, "", "an edit after a send that arrived");
    Check(edit.base && !edit.base->only_sent, "in common now");
    s.Folder("t", mine);
    s.Deleted("t", mine);
    Expect(s.Step(), Action::kRemove, false, "", "the version sent was deleted elsewhere");
  }
  {  // Another computer edited it before this one looked, with nothing seen in common: left, not overwritten.
    Scene s;
    s.Folder("t", mine);
    Run(&s, s.Step());
    s.Live("t", theirs);
    Expect(s.Step(), Action::kNone, false, "DIFFERENT_THEME", "nothing was ever seen in common");
  }
}

// "The send did not take" is told by the head row's journal seq as well as its hash, and by the room there is.
void SendsThatDidNotTake() {
  g_section = "send not taken";
  const ThemeContent v1 = Version(1), v2 = Sized(2, 9000), v3 = Version(3);
  {  // A revert to exactly the version before, seen in one pull with the send that did take.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", Version(2));
    Run(&s, s.Step());
    s.Live("t", v1);
    const ThemeStep step = s.Step();
    Expect(step, Action::kTake, true, "", "the revert wins");
    Check(step.content == v1 && step.expected == s.Hash(Version(2)), "over the version sent, which the host backs up");
    FinishThemeStep(step, &s.input.base);
    s.Folder("t", v1);
    Expect(s.Step(), Action::kNone, true, "", "in step");
  }
  {  // Then removed here before looking: the version written again is an edit, and an edit beats a deletion.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", Version(2));
    Run(&s, s.Step());
    s.Live("t", v1);
    s.input.folders.clear();
    Expect(s.Step(), Action::kDownload, true, "", "written again since the send: not deleted");
  }
  {  // The seq is not in a serialized state: after a restart nothing is taken to have been written, until it is.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", v2);
    SendIntoFull(&s);
    s.state.bytes = 0;
    s.claimed = 0;
    Pass(&s);
    Check(s.input.base["t"].sent_seq > 0, "the seq was remembered");
    s.state = LoadState(SerializeState(s.state), s.seq);
    Check(Quiet(&s, "VAULT_FULL") && s.input.records["t"].seq == 0, "a restart changes nothing");
    s.Live("t", v1);
    Expect(s.Step(), Action::kTake, true, "", "written again after the restart");
    // And a send made when the seq was not known.
    s.state = LoadState(SerializeState(s.state), s.seq);
    s.input.base = {};
    s.Base("t", v1);
    s.Folder("t", Version(2));
    Run(&s, s.Step());
    s.Live("t", v1);
    Expect(s.Step(), Action::kTake, true, "", "sent over a row with no seq, then written again");
  }
  {  // Freed space gives one retry.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", v2);
    s.state.bytes = kStateBudget;
    s.claimed = 0;  // full on the Hub, the plan did not know
    Run(&s, s.Step());
    s.claimed.reset();
    Check(Quiet(&s, "VAULT_FULL"), "full: not sent");
    s.state.bytes = 1000;
    const ThemeStep retry = s.Step();
    Expect(retry, Action::kSend, true, "", "room again");
    // The retry fails too (filled again meanwhile): no other until there is room again.
    s.state.bytes = kStateBudget;
    s.claimed = 1000;
    Run(&s, retry);
    Check(Quiet(&s, "VAULT_FULL"), "not smaller than at the retry");
    s.claimed = 1001;
    Check(Quiet(&s, "VAULT_FULL"), "larger");
    s.claimed = 1000;
    Expect(s.Step(), Action::kSend, true, "", "smaller than it has been since: once more");
  }
  {  // Freed before this computer looked again.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", v2);
    s.state.bytes = kStateBudget;
    s.claimed = kStateBudget - 20000;  // there was room when the records were read
    Run(&s, s.Step());
    s.claimed.reset();
    s.state.bytes = 1000;
    Expect(s.Step(), Action::kSend, true, "", "room made since the send");
  }
  {  // Smaller, but still no room: the limit says no, and the send stays remembered as it was.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", v2);
    SendIntoFull(&s);
    Pass(&s);
    s.claimed = kStateBudget - 100;
    const ThemeStep step = s.Step();
    Expect(step, Action::kNone, false, "VAULT_FULL", "not enough room");
    Check(step.base && step.base->sent == s.Hash(v2) && step.base->sent_bytes == kStateBudget, "nothing forgotten");
  }
  {  // No loop while the space does not shrink.
    Scene s;
    s.Folder("t", v2);
    s.state.bytes = kStateBudget - 100;
    s.claimed = 0;
    Run(&s, s.Step());
    s.claimed.reset();
    for (int i = 0; i < 4; ++i) Check(Quiet(&s, "VAULT_FULL"), "the same size");
  }
  {  // A half-written record is repaired once there is room.
    const ThemeContent old = Sized(1, 1500);
    Scene s;
    s.Live("t", old);
    s.Base("t", old);
    s.Folder("t", v2);
    s.state.bytes = kStateBudget;
    s.claimed = 0;
    Run(&s, s.Step());
    s.claimed.reset();
    s.Read();
    Check(s.input.records["t"].kind == Kind::kBroken, "half written");
    Check(Quiet(&s, "VAULT_FULL"), "full");
    s.state.bytes = 5000;
    const ThemeStep step = s.Step();
    Expect(step, Action::kSend, true, "", "repaired");
    Run(&s, step);
    s.Read();
    Check(s.input.records["t"].kind == Kind::kLive && s.input.records["t"].content == v2, "whole again");
    Expect(s.Step(), Action::kNone, true, "", "in step");
  }
  {  // An edit the vault did not take gives way to a later edit from elsewhere, not to the deletion of what it was sent over.
    Scene s;
    s.Live("t", v1);
    s.Base("t", v1);
    s.Folder("t", v2);
    SendIntoFull(&s);
    s.state.bytes = 0;
    s.Live("t", v3);
    const ThemeStep step = s.Step();
    Expect(step, Action::kTake, true, "", "the later edit reached the Hub last");
    Check(step.content == v3 && step.expected == s.Hash(v2), "the edit made here is what the host backs up");
    s.Deleted("t", v1);
    Expect(s.Step(), Action::kSend, true, "", "deleted what the edit was sent over");
    s.Deleted("t", v3);
    Expect(s.Step(), Action::kRemove, false, "", "deleted a later version: the folder goes to the backups");
  }
}

// A half-saved file where a send did not take: nothing is sent, and the send stays remembered.
void HalfSavedAfterASendNotTaken() {
  g_section = "half saved after a send not taken";
  const ThemeContent v1 = Version(1), big = Sized(2, 9000);
  ThemeContent broken;
  broken.toml = "name = \n";
  for (const bool half : {false, true}) {
    const ThemeContent old = half ? Sized(1, 1500) : v1;
    Scene s;
    s.Live("t", old);
    s.Base("t", old);
    s.Folder("t", big);
    if (half) {
      s.state.bytes = kStateBudget;
      s.claimed = 0;
      Run(&s, s.Step());
    } else {
      SendIntoFull(&s);
    }
    s.claimed.reset();
    s.Folder("t", broken);
    Expect(s.Step(), Action::kNone, false, "BAD_TOML", "nothing to send");
    Pass(&s);
    s.input.folders.clear();
    Expect(s.Step(), Action::kTombstone, false, "", half ? "the half-written theme is still deleted" : "the version the edit was sent over is still deleted");
  }
}

// A theme this computer half wrote, then deleted: the deletion still travels.
void HalfWrittenThenDeleted() {
  g_section = "half written, then deleted";
  const ThemeContent old = Sized(1, 1500), big = Sized(2, 9000);
  Scene s;
  s.Live("t", old);
  s.Base("t", old);
  s.Folder("t", big);
  s.state.bytes = kStateBudget;
  s.claimed = 0;
  Run(&s, s.Step());
  s.Read();
  Check(s.input.records["t"].kind == Kind::kBroken, "half written");
  s.input.folders.clear();
  s.claimed.reset();  // still full: a deletion only shrinks
  const ThemeStep step = s.Step();
  Expect(step, Action::kTombstone, false, "", "the removal travels");
  // A deletion of a half-written theme frees no place among the live ones: it was not one of them.
  s.claimed = 0;
  s.Folder("u", Version(5));
  Expect(s.Step("u"), Action::kSend, true, "", "another theme is sent in the same pass");
  s.input.folders.clear();
  s.claimed.reset();
  Check(step.hash == s.Hash(big) && !step.base, "of the version half sent");
  const ThemeBaseEntry remembered = s.input.base["t"];
  Run(&s, step);
  s.Read();
  Check(s.input.records["t"].kind == Kind::kDeleted && s.input.records["t"].parts.empty(), "a deletion on record");
  // Another computer, unchanged since the version before, removes it.
  s.input.base = {};
  s.Base("t", old);
  s.Folder("t", old);
  Expect(s.Step(), Action::kRemove, false, "", "the others remove the version before");
  // Not for another computer's half-written record, and not when this entry may not delete.
  Scene o;
  o.Live("t", old);
  o.state.bytes = kStateBudget;
  o.claimed = 0;
  ApplyCommandOf(&o, [&] { ThemeSyncInput& in = o.input; in.folders["t"] = ThemeFolder{false, true, big}; in.base["t"] = ThemeBaseEntry{o.Hash(old), false}; return o.Step(); }());
  o.input.folders.clear();
  o.input.base["t"] = ThemeBaseEntry{o.Hash(old), false};
  Expect(o.Step(), Action::kNone, false, "BAD_RECORD", "half written by another computer");
  o.input.base["t"] = remembered;
  HoldThemeDeletions(&o.input.base);
  Expect(o.Step(), Action::kNone, false, "BAD_RECORD", "remembered from before the switch");
  // Themes counted as synced for the question about deleting everything: half written ones too.
  o.input.base["t"] = remembered;
  o.state.bytes = 0;
  o.claimed.reset();
  o.Live("u", old);
  o.Base("u", old);
  auto steps = o.Plan();
  Check(steps["t"].reason == "MASS_DELETE_HELD" && steps["u"].reason == "MASS_DELETE_HELD", "both gone: asked");
}

// Gone from here counts against every theme remembered that the vault has, not only those in step.
void AllGoneWithEditsElsewhere() {
  g_section = "all gone, some edited elsewhere";
  Scene s;
  int n = 0;
  for (const char* id : {"a", "b", "c"}) {
    s.Live(id, Version(++n));
    s.Base(id, Version(n));
  }
  s.Live("b", Version(10));
  s.Live("c", Version(11));
  auto steps = s.Plan();
  Expect(steps["a"], Action::kNone, false, "MASS_DELETE_HELD", "the emptied folder does not delete the one still in step");
  Expect(steps["b"], Action::kDownload, true, "", "the edited ones come back");
  Expect(steps["c"], Action::kDownload, true, "", "both");
  s.Folder("b", Version(10));
  s.Base("b", Version(10));
  Expect(s.Step("a"), Action::kTombstone, false, "", "not all gone: an ordinary deletion");
}

// What a command could add counts every row that grows, and gives nothing back for a row that shrinks: the reducer applies the ops in order.
void BudgetBoundary() {
  g_section = "budget boundary";
  Scene s;
  s.Row("theme.t:0", Json(std::string(4000, 'A')));  // a part left by a send whose head did not fit
  s.Folder("t", Version(1));
  const ThemeStep step = s.Step();
  Expect(step, Action::kSend, true, "", "room");
  const Json args = ParseJson(step.command);
  const Json* ops = args.Get("command")->Get("ops");
  Check(ops->items().size() == 2, "a head and one part");
  const int64_t head = static_cast<int64_t>(std::string("theme.t").size() + 3 + CanonicalJson(*ops->items()[0].Get("value")).size() + 32);
  s.claimed = kStateBudget - head;
  Expect(s.Step(), Action::kSend, true, "", "the head just fits");
  s.claimed = kStateBudget - head + 1;
  Expect(s.Step(), Action::kNone, false, "VAULT_FULL", "the shrinking part does not make room for the head, which goes first");
}

// stateBytes with commands waiting is never under what they come to.
void WaitingSize() {
  g_section = "waiting size";
  Scene s;
  auto command = [](Json op, const std::string& id) {
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    Json out = Json::MakeObject();
    out.Set("v", 2);
    out.Set("id", id);
    out.Set("cause", id);
    out.Set("actor", std::move(actor));
    out.Set("ops", std::move(ops));
    return out;
  };
  auto put = [](const std::string& value) {
    Json op = Json::MakeObject();
    op.Set("op", "collection.put");
    op.Set("collection", "settings");
    op.Set("key", "other");
    op.Set("value", value);
    return op;
  };
  s.Apply(command(put(std::string(4000, 'a')), "x"));
  s.state.bytes = kStateBudget - 100;
  s.waiting.push_back({command(put(std::string(4050, 'b')), "q"), s.seq});
  State view = s.state;
  ApplyContext context;
  context.seq = s.seq + 1;
  ApplyCommand(&view, s.waiting[0].command, context);
  s.Read();
  Check(view.bytes > s.state.bytes && s.input.state_bytes >= view.bytes, "a row replaced by a larger one");

  // A node the view gains counts for more in the state than the text of its op.
  Json op = Json::MakeObject();
  op.Set("op", "node.create");
  op.Set("id", "p1");
  op.Set("type", "profile");
  op.Set("parent", "root");
  op.Set("pos", "a");
  Json meta = Json::MakeObject();
  meta.Set("name", "W");
  op.Set("meta", std::move(meta));
  Scene n;
  n.waiting.push_back({command(std::move(op), "n"), 0});
  view = n.state;
  context.seq = 1;
  ApplyCommand(&view, n.waiting[0].command, context);
  n.Read();
  Check(view.bytes > 0 && n.input.state_bytes >= view.bytes, "a node made by a waiting command");
}

std::string Name(const char* prefix, int i) { return prefix + std::to_string(1000 + i); }

void Limits() {
  g_section = "limits";
  {
    Scene s;
    for (int i = 0; i < 63; ++i) {
      s.Live(Name("r", i), Version(i));
      s.Folder(Name("r", i), Version(i));
    }
    s.Folder("a-new", Version(100));
    s.Folder("b-new", Version(101));
    auto steps = s.Plan();
    Expect(steps["a-new"], Action::kSend, true, "", "the 64th theme");
    Expect(steps["b-new"], Action::kNone, false, "VAULT_FULL", "the 65th stays here");
    Check(!steps["b-new"].base && steps["b-new"].command.empty() && !steps["b-new"].expected.empty(), "with nothing to run");
    s.Live("a-new", Version(100));
    s.Base("r1000", Version(0));
    s.Folder("r1000", Version(200));
    Expect(s.Step("r1000"), Action::kSend, true, "", "a change to a theme already there goes");
    s.input.folders.erase("r1001");
    s.Base("r1001", Version(1));
    steps = s.Plan();
    Expect(steps["r1001"], Action::kTombstone, false, "", "a deletion");
    Expect(steps["b-new"], Action::kSend, true, "", "frees a place in the same pass");
  }
  {
    // 1 MiB of payload: themes of 24 KiB each, so 42 fit and the 43rd does not.
    Scene s;
    auto large = [](int n) {
      ThemeContent content = Version(n);
      content.toml->append("#" + std::string(kMaxThemePayloadBytes - ThemePayload(content).size() - 1, 'x'));
      return content;
    };
    const int fit = static_cast<int>(kMaxSyncedThemeBytes / kMaxThemePayloadBytes);
    for (int i = 0; i < fit; ++i) {
      s.Live(Name("r", i), large(i));
      s.Folder(Name("r", i), large(i));
    }
    s.Folder("z-new", large(999));
    Expect(s.Step("z-new"), Action::kNone, false, "VAULT_FULL", "past the total size");
    s.Folder("z-new", Version(999));
    Expect(s.Step("z-new"), Action::kSend, true, "", "a small one still fits");
    s.Base("r1000", large(0));
    s.Folder("r1000", large(5000));
    Expect(s.Step("r1000"), Action::kSend, true, "", "a change of the same size goes");
  }
  {  // Two computers filled the vault past 64 themes at once: what is there can still change.
    Scene s;
    for (int i = 0; i < 65; ++i) s.Live(Name("r", i), Version(i));
    s.Base("r1000", Version(0));
    s.Folder("r1000", Version(200));
    s.Folder("z-new", Version(300));
    auto steps = s.Plan();
    Expect(steps["r1000"], Action::kSend, true, "", "an edit in a vault of 65");
    Expect(steps["z-new"], Action::kNone, false, "VAULT_FULL", "no new one");
  }
  {  // A half-written theme is not one of the live ones: deleting it frees no place among them.
    Scene s;
    s.Live("h", Sized(1, 1500));
    s.Base("h", Sized(1, 1500));
    s.Folder("h", Sized(2, 9000));
    s.state.bytes = kStateBudget;
    s.claimed = 0;
    Run(&s, s.Step("h"));
    s.input.folders.clear();
    s.state.bytes = 0;
    s.claimed.reset();
    for (int i = 0; i < 64; ++i) s.Live(Name("r", i), Version(i));
    s.Folder("z-new", Version(300));
    auto steps = s.Plan();
    Expect(steps["h"], Action::kTombstone, false, "", "the half-written theme's removal");
    Expect(steps["z-new"], Action::kNone, false, "VAULT_FULL", "and still no place for a 65th");
  }
  {  // And past 1 MiB: a change that adds nothing goes, one that adds does not.
    Scene s;
    const int over = static_cast<int>(kMaxSyncedThemeBytes / kMaxThemePayloadBytes) + 1;
    auto large = [](int n) {
      ThemeContent content = Version(n);
      content.toml->append("#" + std::string(kMaxThemePayloadBytes - ThemePayload(content).size() - 1, 'x'));
      return content;
    };
    for (int i = 0; i < over; ++i) s.Live(Name("r", i), large(1000 + i));
    s.Live("small", Version(1000));
    s.Base("small", Version(1000));
    s.Folder("small", Version(2000));
    Expect(s.Step("small"), Action::kSend, true, "", "the same size");
    s.Folder("small", Sized(1000, 10));
    Expect(s.Step("small"), Action::kNone, false, "VAULT_FULL", "larger");
    s.Base("r1000", large(1000));
    s.Folder("r1000", Version(1));
    Expect(s.Step("r1000"), Action::kSend, true, "", "smaller");
  }
  {
    Scene s;
    for (int i = 0; i < 63; ++i) s.Folder(Name("f", i), Version(i), true);
    s.Live("a-new", Version(1));
    s.Live("b-new", Version(2));
    auto steps = s.Plan();
    Expect(steps["a-new"], Action::kDownload, true, "", "the 64th folder");
    Expect(steps["b-new"], Action::kNone, false, "TOO_MANY_FOLDERS", "no 65th");
    Check(!steps["b-new"].base && steps["b-new"].content == ThemeContent(), "nothing to write");
    s.Folder("f1000", Version(0));
    s.Base("f1000", Version(0));
    s.Deleted("f1000", Version(0));
    steps = s.Plan();
    Expect(steps["f1000"], Action::kRemove, false, "", "a removal");
    Expect(steps["b-new"], Action::kDownload, true, "", "frees a folder in the same pass");
  }
}

void SnapshotPlusTail() {
  g_section = "snapshot plus tail";
  OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  ThemeContent big = Version(1);
  big.toml->append("#" + std::string(9000, 'x'));
  std::vector<Json> commands = {ThemePutCommand(crypto, "a", big, {}),
                                ThemePutCommand(crypto, "b", Version(2), {}),
                                ThemePutCommand(crypto, "a", Version(3), {0, 1, 2}),
                                ThemeDeleteCommand("b", ThemeHash(crypto, Version(2)), {0}),
                                ThemePutCommand(crypto, "b", big, {})};
  auto apply = [&](State* state, size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
      Json command = commands[i];
      command.Set("v", 2);
      command.Set("id", "c" + std::to_string(i));
      command.Set("cause", "c" + std::to_string(i));
      ApplyContext context;
      context.seq = static_cast<int64_t>(i) + 1;
      context.device = "d";
      ApplyCommand(state, command, context);
    }
  };
  auto records = [](const State& state) { return CanonicalJson(*ThemeRecordsAnswer(state, {}).Get("records")); };
  State full;
  apply(&full, 0, commands.size());
  ThemeSyncInput input;
  std::map<std::string, ThemeRecord>& read = input.records;
  Check(ReadThemeRecords(provider.table(), CanonicalJson(ThemeRecordsAnswer(full, {})), &input) && read["a"].kind == Kind::kLive && read["b"].kind == Kind::kLive && read["b"].content == big, "the full replay");
  for (size_t cut = 0; cut <= commands.size(); ++cut) {
    State head;
    apply(&head, 0, cut);
    State loaded = LoadState(SerializeState(head), static_cast<int64_t>(cut));
    apply(&loaded, cut, commands.size());
    Check(records(loaded) == records(full), "a snapshot at " + std::to_string(cut) + " and the tail give the same records");
  }
}

// The Hub computer's own action: only the theme records of its view.
void HubAction() {
  g_section = "themeRecords";
  OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  MemoryStore device, journal;
  DesktopHub::Config config;
  config.crypto = provider.table();
  config.device_store = device.table();
  config.hub_store = journal.table();
  DesktopHub hub(std::move(config));
  Check(hub.Call("themeRecords", Json::MakeObject()).Get("error")->as_string() == "NOT_READY", "not before it is open");
  Check(hub.Open(Bytes(32, 0x17)).Get("ok")->as_bool(), "the Hub opens");
  const std::string empty = hub.CallText("themeRecords", "{}");
  const Json none = ParseJson(empty);
  Check(none.Get("ok")->as_bool() && none.Get("records")->members().empty() && none.Get("queued")->items().empty() && none.Get("stateBytes")->as_int() >= 0 &&
            none.Get("stateBudget")->as_int() == kStateBudget,
        "no records yet: " + empty);
  auto run = [&](const Json& command) {
    Json args = Json::MakeObject();
    args.Set("command", command);
    Check(hub.Call("command", args).Get("ok")->as_bool(), "a command");
  };
  run(ThemePutCommand(crypto, "harbor", Version(1), {}));
  for (const char* key : {"hub.mac", "snapshots.deleteBefore", "themes.x"}) {
    Json op = Json::MakeObject();
    op.Set("op", "collection.put");
    op.Set("collection", "settings");
    op.Set("key", key);
    op.Set("value", 1);
    Json other = Json::MakeObject();
    other.Set("op", "collection.put");
    other.Set("collection", "extensions");
    other.Set("key", "theme.elsewhere");
    other.Set("value", 1);
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    ops.Push(std::move(other));
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    Json command = Json::MakeObject();
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(ops));
    run(command);
  }
  const Json answer = ParseJson(hub.CallText("themeRecords", "{}"));
  const Json* records = answer.Get("records");
  Check(records && records->members().size() == 2 && records->Get("theme.harbor") && records->Get("theme.harbor:0"), "the settings records of themes, and nothing else");
  ThemeSyncInput input;
  std::map<std::string, ThemeRecord>& read = input.records;
  Check(ReadThemeRecords(provider.table(), hub.CallText("themeRecords", "{}"), &input) && read.size() == 1 && read["harbor"].content == Version(1) && !read["harbor"].queued,
        "they read back");
  // The size is the whole state's, the theme's rows among the rest.
  const int64_t used = input.state_bytes;
  run(ThemePutCommand(crypto, "paper", Version(2), {}));
  Check(ReadThemeRecords(provider.table(), hub.CallText("themeRecords", "{}"), &input) && input.state_bytes > used + 100 && used > 100, "the state size");
}

// ---- The host's part (theme_host.h) ----

void Marker() {
  g_section = "marker";
  const ThemeMarker marker{"0123456789abcdef0123456789abcdef", 42};
  Check(FormatThemeMarker(marker) == "0123456789abcdef0123456789abcdef 42\n", "the marker's text");
  Check(ParseThemeMarker(FormatThemeMarker(marker)) == std::optional<ThemeMarker>(marker), "it reads back");
  Check(ParseThemeMarker("0123456789abcdef0123456789abcdef 7").has_value(), "with or without the line end");
  for (const char* bad : {"", "0123456789abcdef0123456789abcdef", "0123456789abcdef0123456789abcdef ", "0123456789abcdef0123456789abcdeg 1",
                          "0123456789ABCDEF0123456789abcdef 1", "0123456789abcdef 1", "0123456789abcdef0123456789abcdef -1", "0123456789abcdef0123456789abcdef 1x",
                          "0123456789abcdef0123456789abcdef 99999999999999999999"}) {
    Check(!ParseThemeMarker(bad).has_value(), std::string("not a marker: ") + bad);
  }
}

ThemeMemory FullMemory() {
  ThemeMemory memory;
  memory.on = true;
  memory.vault = "vault";
  memory.device = "device";
  memory.config_folder = "/c";
  memory.marker = ThemeMarker{"0123456789abcdef0123456789abcdef", 3};
  memory.base["harbor"] = ThemeBaseEntry{"h1", true, "s1", "o1", 5, 6, true, true};
  memory.base["paper"] = ThemeBaseEntry{"h2", false};
  memory.confirmed = {"harbor"};
  memory.taking["paper"] = ThemeTaking{"h2", "h3", "20261208-153012-123"};
  return memory;
}

// Finding 2 and 3 of the third review: the Move saves the notes with no base and no confirmed deletion before it writes the owner (theme_sync_host.cc, ForgetCommonGroundOnFiles). That is
// safe under ANY owner only if a plan made with no common ground never deletes anything and never replaces an edit, whatever the folder and the vault hold. Every combination of
// a theme folder (none, one version, another) and a vault record (none, live in either version, deleted in either version) is planned with an empty base: nothing is removed,
// no deletion is sent, no folder is replaced, and a send goes over nothing that is live with other content.
void NoCommonGround() {
  g_section = "no common ground";
  const ThemeContent v1 = Version(1), v2 = Version(2);
  struct Record {
    const char* what;
    int kind;  // 0 none, 1 live, 2 deleted
    const ThemeContent* content;
  };
  const Record records[] = {{"no record", 0, nullptr}, {"live X1", 1, &v1}, {"live X2", 1, &v2}, {"deleted X1", 2, &v1}, {"deleted X2", 2, &v2}};
  const struct {
    const char* what;
    const ThemeContent* content;
  } folders[] = {{"no folder", nullptr}, {"folder X1", &v1}, {"folder X2", &v2}};
  int planned = 0;
  for (const Record& record : records) {
    for (const auto& folder : folders) {
      Scene s;
      if (record.kind == 1) s.Live("t", *record.content);
      if (record.kind == 2) {
        s.Live("t", *record.content);
        s.Deleted("t", *record.content);
      }
      if (folder.content) s.Folder("t", *folder.content);
      // The base is empty and nothing is confirmed (the notes the Move saved): the first plan after it, with a mass-deletion hold that used to be there or not.
      const std::string what = std::string(folder.what) + ", " + record.what;
      auto steps = s.Plan();
      Check(steps.count("t") == 1 || (!folder.content && record.kind != 1), "there is a step, or there is nothing to say: " + what);
      if (steps.count("t") == 0) continue;
      ++planned;
      const ThemeStep& step = steps["t"];
      Check(step.action != Action::kRemove && step.action != Action::kTombstone, "nothing is deleted, here or in the vault: " + what);
      Check(step.action != Action::kTake, "no folder is replaced: " + what);
      if (step.action == Action::kSend) {
        Check(record.kind != 1 || *record.content == *folder.content, "a send goes over nothing that is live with other content: " + what);
      }
      if (record.kind == 1 && folder.content && !(*record.content == *folder.content)) {
        Expect(step, Action::kNone, false, "DIFFERENT_THEME", "a theme on both sides with other content is left alone on both: " + what);
      }
      if (record.kind == 1 && !folder.content) Expect(step, Action::kDownload, true, "", "a theme on the vault only is added here: " + what);
      if (record.kind == 0 && folder.content) Expect(step, Action::kSend, true, "", "a theme here only is added to the vault: " + what);
    }
  }
  Check(planned >= 10, "the table was walked");
}

void Memory() {
  g_section = "memory";
  const ThemeMemory memory = FullMemory();
  ThemeMemory read;
  Check(ReadThemeMemory(WriteThemeMemory(memory), &read) && read == memory, "every member reads back as it was");
  const std::string text = WriteThemeMemory(memory);
  for (const char* member : {"\"hash\"", "\"noDelete\"", "\"sent\"", "\"sentOver\"", "\"sentSeq\"", "\"sentBytes\"", "\"onlySent\"", "\"massHeld\"", "\"on\"", "\"vault\"",
                             "\"device\"", "\"configFolder\"", "\"generation\"", "\"confirmed\"", "\"taking\"", "\"from\"", "\"to\"", "\"backup\""}) {
    std::string missing = text;
    const size_t at = missing.find(member);
    Check(at != std::string::npos, std::string("it is written: ") + member);
    if (at == std::string::npos) continue;
    missing.replace(at + 1, 1, "X");  // the member is now called something else
    ThemeMemory other = memory;
    Check(!ReadThemeMemory(missing, &other) && other == ThemeMemory(), std::string("half a memory is none: ") + member);
  }
  for (const char* bad : {"", "{", "[]", "{\"v\":2}", "null"}) {
    ThemeMemory other = memory;
    Check(!ReadThemeMemory(bad, &other) && other == ThemeMemory(), std::string("not a memory: ") + bad);
  }

  ThemeMemory bound = memory;
  Check(!BindThemeMemory(&bound, "vault", "device", "/c") && bound == memory, "the same place changes nothing");
  for (const auto& [vault, device, folder] : {std::tuple{"other", "device", "/c"}, std::tuple{"vault", "other", "/c"}, std::tuple{"vault", "device", "/d"}}) {
    ThemeMemory moved = memory;
    Check(BindThemeMemory(&moved, vault, device, folder) && moved.base.empty() && moved.confirmed.empty() && moved.marker.empty() && moved.on,
          "another vault, device or config folder remembers nothing");
    Check(moved.taking.empty() == (std::string(folder) != "/c"), "but a half-replaced theme in this config folder");
  }
  ThemeMemory off = memory;
  Check(TurnOffThemeMemory(&off) && !off.on && off.confirmed.empty() && off.base.size() == 2 && off.taking == memory.taking,
        "turning off keeps the themes and drops the yes");
  Check(!TurnOffThemeMemory(&off), "and is done once");
  off.base["paper"].no_delete = false;
  Check(BindThemeMemory(&off, "vault", "device", "/c") && off.on && off.base["paper"].no_delete && off.base["harbor"].no_delete && !off.base["harbor"].mass_held,
        "turning on again lets nothing remembered delete");

  ThemeMemory answered = memory;
  answered.confirmed.clear();
  ConfirmThemeDeletions(&answered, {"paper", "harbor"});
  Check(answered.confirmed == std::set<std::string>({"harbor", "paper"}), "a yes is kept");
  RefuseThemeDeletions(&answered);
  Check(answered.confirmed.empty() && answered.base["paper"].no_delete && answered.base["harbor"].no_delete, "a no holds every deletion");
}

void WhatIsWritten() {
  g_section = "what is written";
  const ThemeMemory memory = FullMemory();
  Check(!ThemeMemoryNeedsSaving(memory, memory), "nothing changed");
  ThemeMemory grown = memory;
  grown.base["harbor"].sent_bytes += 100;
  Check(!ThemeMemoryNeedsSaving(memory, grown) && !ThemeBaseMoved(memory.base, grown.base), "the synced state grew: bookkeeping");
  ThemeMemory smaller = memory;
  smaller.base["harbor"].sent_bytes -= 1;
  Check(ThemeMemoryNeedsSaving(memory, smaller), "a send made again is saved");
  for (int which = 0; which < 6; ++which) {
    ThemeMemory other = memory;
    if (which == 0) other.base["harbor"].sent_seq += 1;
    if (which == 1) other.base["harbor"].mass_held = false;
    if (which == 2) other.confirmed.clear();
    if (which == 3) other.taking.clear();
    if (which == 4) other.marker.generation += 1;
    if (which == 5) other.on = false;
    Check(ThemeMemoryNeedsSaving(memory, other) && !ThemeBaseMoved(memory.base, other.base), "saved, and no new marker: " + std::to_string(which));
  }
  ThemeBase version = memory.base, hold = memory.base, gone = memory.base, came = memory.base, swapped = memory.base;
  version["harbor"].hash = "h9";
  hold["harbor"].no_delete = false;
  gone.erase("harbor");
  came["reef"] = ThemeBaseEntry{"h3"};
  swapped.erase("harbor");
  swapped["reef"] = ThemeBaseEntry{"h1", true};
  for (const ThemeBase* moved : {&version, &hold, &gone, &came, &swapped}) Check(ThemeBaseMoved(memory.base, *moved), "a new marker");
}

void Retries() {
  g_section = "retries";
  ThemeRetries retries;
  Check(retries.May("a", "take 1", 0) && !retries.NextDue(0), "nothing has failed");
  int64_t now = 1000;
  for (const int64_t wait : {5000, 10000, 20000, 40000, 80000, 160000, 300000, 300000}) {
    retries.Failed("a", "take 1", now);
    Check(!retries.May("a", "take 1", now + wait - 1) && retries.May("a", "take 1", now + wait), "wait " + std::to_string(wait));
    Check(retries.NextDue(now) == std::optional<int64_t>(wait) && !retries.NextDue(now + wait), "and is due then");
    now += wait;
  }
  retries.Failed("a", "take 1", now);
  Check(retries.May("a", "take 2", now), "another change is tried at once");
  retries.Failed("a", "take 2", now);
  Check(retries.May("a", "take 2", now + 5000), "and starts again at five seconds");
  retries.Failed("b", "take 1", now);
  retries.Keep({"b"});
  Check(retries.May("a", "take 2", now) && !retries.May("b", "take 1", now), "a theme with nothing to do is forgotten");
  retries.Done("b");
  Check(retries.May("b", "take 1", now) && !retries.NextDue(now), "done");
}

void FolderIdentity() {
  g_section = "folder identity";
  ThemeMemory memory = FullMemory();
  const ThemeMarker mine = memory.marker;
  Check(!ThemesFolderChanged(memory, mine), "its own marker");
  Check(!ThemesFolderChanged(memory, ThemeMarker{mine.folder, mine.generation + 1}), "a higher generation: a pass whose memory was not saved");
  Check(ThemesFolderChanged(memory, std::nullopt), "no marker");
  Check(ThemesFolderChanged(memory, ThemeMarker{"ffffffffffffffffffffffffffffffff", 9}), "another folder");
  Check(ThemesFolderChanged(memory, ThemeMarker{mine.folder, mine.generation - 1}), "an older copy of the folder");
  ThemeMemory empty = memory;
  empty.base.clear();
  Check(!ThemesFolderChanged(empty, std::nullopt), "nothing remembered: nothing to doubt");

  const std::string fresh = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
  Check(NextThemeMarker(memory, mine, fresh) == ThemeMarker{mine.folder, mine.generation + 1}, "the next generation");
  Check(NextThemeMarker(memory, ThemeMarker{mine.folder, mine.generation - 2}, fresh) == ThemeMarker{mine.folder, mine.generation + 1}, "never back");
  Check(NextThemeMarker(memory, std::nullopt, fresh) == ThemeMarker{fresh, 1}, "a folder without one");
  Check(NextThemeMarker(memory, ThemeMarker{"ffffffffffffffffffffffffffffffff", 9}, fresh) == ThemeMarker{"ffffffffffffffffffffffffffffffff", 10}, "the found folder's own");
}

// The memory after two themes were in step, both now gone from the folder.
struct Gone {
  Scene s;
  ThemeMemory memory;
  Gone() {
    s.Live("a", Version(1));
    s.Live("b", Version(2));
    memory = ThemeMemory{true, "v", "d", "/c", ThemeMarker{"0123456789abcdef0123456789abcdef", 1}, {}, {}, {}};
    memory.base["a"] = ThemeBaseEntry{s.Hash(Version(1))};
    memory.base["b"] = ThemeBaseEntry{s.Hash(Version(2))};
  }
  std::map<std::string, ThemeStep> Pass(std::optional<ThemeMarker> marker, bool* changed = nullptr) {
    s.Read();
    ThemeSyncInput input = s.input;
    const ThemePass pass = PlanThemePass(s.provider.table(), input, marker, "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", &memory);
    if (changed) *changed = pass.folder_changed;
    std::map<std::string, ThemeStep> steps;
    for (const ThemeStep& step : pass.steps) {
      steps[step.id] = step;
      if (step.action == Action::kNone) FinishThemePassStep(step, &memory);
    }
    return steps;
  }
};

void Passes() {
  g_section = "passes";
  {
    Gone g;
    auto steps = g.Pass(g.memory.marker);
    Check(steps["a"].reason == "MASS_DELETE_HELD" && steps["b"].reason == "MASS_DELETE_HELD" && g.memory.base["a"].mass_held, "both gone: the person is asked");
    ConfirmThemeDeletions(&g.memory, {"a"});
    steps = g.Pass(g.memory.marker);
    Check(steps["a"].action == Action::kTombstone && steps["b"].reason == "MASS_DELETE_HELD" && g.memory.confirmed.count("a"), "only the one said yes to");
    // The command was not taken: the yes stays for the next pass.
    steps = g.Pass(g.memory.marker);
    Check(steps["a"].action == Action::kTombstone && g.memory.confirmed.count("a"), "the yes waits for the deletion to be accepted");
    FinishThemePassStep(steps["a"], &g.memory);
    Check(!g.memory.confirmed.count("a") && !g.memory.base.count("a"), "accepted: nothing more to remember");
  }
  {
    Gone g;
    ConfirmThemeDeletions(&g.memory, {"a", "b", "never"});
    g.s.Folder("a", Version(1));  // it came back before the pass
    auto steps = g.Pass(g.memory.marker);
    Check(steps["a"].action == Action::kNone && !g.memory.confirmed.count("a") && !g.memory.confirmed.count("never") && g.memory.confirmed.count("b"),
          "a yes for a step that no longer deletes is dropped");
  }
  {
    Gone g;
    g.Pass(g.memory.marker);
    RefuseThemeDeletions(&g.memory);
    auto steps = g.Pass(g.memory.marker);
    Check(steps["a"].action == Action::kDownload && steps["b"].action == Action::kDownload, "bring them back: they are downloaded");
  }
  {
    Gone g;
    ConfirmThemeDeletions(&g.memory, {"a", "b"});
    bool changed = false;
    const ThemeMarker before = g.memory.marker;
    auto steps = g.Pass(std::nullopt, &changed);
    Check(changed && g.memory.base.empty() && g.memory.confirmed.empty() && steps["a"].action == Action::kDownload && steps["b"].action == Action::kDownload,
          "another themes folder: the memory goes, with the yes, and nothing is deleted");
    Check(g.memory.marker == ThemeMarker{"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", 1} && !(g.memory.marker == before), "the new identity is there to save");
  }
  {
    Gone g;
    g.s.input.themes = ThemesDir::kUnusable;
    ConfirmThemeDeletions(&g.memory, {"a"});
    bool changed = false;
    auto steps = g.Pass(std::nullopt, &changed);
    Check(!changed && steps.empty() && g.memory.base.size() == 2 && g.memory.confirmed.count("a"), "a folder that cannot be used says nothing");
  }
  {
    Gone g;
    g.s.input.themes = ThemesDir::kMissing;
    bool changed = false;
    auto steps = g.Pass(std::nullopt, &changed);
    Check(changed && g.memory.base.empty() && g.memory.marker.empty() && steps["a"].action == Action::kDownload, "a themes folder that is gone deletes nothing");
  }
}

void QuietTime() {
  g_section = "quiet time";
  const int64_t quiet = kThemeQuietMillis;
  auto folder = [](int n, bool held = false) { return ThemeFolder{held, true, Version(n)}; };
  ThemeQuietTime time;
  auto look = [&time](std::map<std::string, ThemeFolder> folders, int64_t now, std::set<std::string> known = {}) {
    const std::set<std::string> recent = time.Apply(&folders, known, now);
    return std::pair{folders, recent};
  };
  auto [first, recent] = look({{"a", folder(1)}}, 1000);
  Check(first["a"].held && recent.count("a"), "a folder seen for the first time waits");
  Check(time.NextDue(1000) == std::optional<int64_t>(quiet) && time.NextDue(1001) == std::optional<int64_t>(quiet - 1) && !time.NextDue(1000 + quiet),
        "it says when the wait ends");
  Check(look({{"a", folder(1)}}, 1000 + quiet - 1).first["a"].held, "just short of the quiet time");
  Check(!look({{"a", folder(1)}}, 1000 + quiet).first["a"].held, "after it");
  Check(look({{"a", folder(2)}}, 30000).second.count("a"), "an edit waits again");
  auto [linked, linked_recent] = look({{"a", folder(2, true)}}, 80000);
  Check(linked["a"].held && !linked_recent.count("a"), "a linked folder is held for itself, not for being recent");

  look({{"a", folder(3)}}, 100000);
  look({{"a", folder(3)}}, 200000);
  auto [removed, removed_recent] = look({}, 200001, {"a"});
  Check(removed.count("a") && removed["a"].gone && removed_recent.count("a"), "removed a moment ago: it counts as there");
  Check(!look({}, 200001 + quiet, {"a"}).first.count("a"), "after the quiet time it is gone");
  Check(!look({}, 200002 + quiet, {"a"}).first.count("a"), "and stays gone");

  ThemeQuietTime start;
  std::map<std::string, ThemeFolder> none;
  Check(start.Apply(&none, {"b"}, 5).count("b") && none["b"].gone, "a remembered theme that is missing at the first look waits too");
  std::map<std::string, ThemeFolder> unknown;
  Check(start.Apply(&unknown, {}, 5).count("b"), "also once it is forgotten, for the rest of its quiet time");
  unknown.clear();
  Check(start.Apply(&unknown, {}, 5 + quiet).empty() && unknown.empty(), "then there is nothing of it");

  ThemeQuietTime own;
  own.Wrote("c", Version(4), 100);
  std::map<std::string, ThemeFolder> written{{"c", folder(4)}};
  Check(own.Apply(&written, {"c"}, 100).empty() && !written["c"].held, "what sync wrote itself is not waited for");
  own.Removed("c");
  std::map<std::string, ThemeFolder> after;
  Check(own.Apply(&after, {}, 101).empty() && after.empty(), "nor what it removed");
}

void AskingTheReplica() {
  g_section = "asking the replica";
  auto asked = [](const std::string& action, const std::string& answer) {
    std::vector<std::string> calls;
    const std::string got = AskReplicaForThemes(
        [&](const std::string& what, const std::string&) {
          calls.push_back(what);
          return what == action ? answer : std::string("{}");
        },
        action, "{}");
    Check(got == answer, "the answer to " + action);
    return calls;
  };
  using Calls = std::vector<std::string>;
  Check(asked("command", "{\"ok\":true}") == Calls{"command", "sync"}, "an accepted command is sent at once");
  Check(asked("command", "{\"ok\":false,\"error\":\"WRONG_VAULT\"}") == Calls{"command"}, "a command refused for another vault is not");
  Check(asked("command", "{\"ok\":false,\"error\":\"NOT_LINKED\"}") == Calls{"command"}, "nor any other refusal");
  Check(asked("command", "not an answer") == Calls{"command"}, "nor one with no answer");
  Check(asked("status", "{\"ok\":true,\"core\":{\"pending\":1}}") == Calls{"status"}, "what waits is not sent by a question");
  Check(asked("status", "not an answer") == Calls{"status"}, "no answer");
  Check(asked("themeRecords", "{}") == Calls{"themeRecords"}, "a read sends nothing");
  auto flushed = [](const std::string& status) {
    std::vector<std::string> calls;
    AskReplicaForThemes(
        [&](const std::string& what, const std::string&) {
          calls.push_back(what);
          return what == "status" ? status : std::string("{\"ok\":true}");
        },
        "flush", "{}");
    return calls;
  };
  Check(flushed("{\"ok\":true,\"core\":{\"pending\":1}}") == Calls{"status", "sync"}, "an explicit flush sends what waits");
  Check(flushed("{\"ok\":true,\"core\":{\"pending\":0}}") == Calls{"status"}, "and nothing when nothing waits");
  Check(flushed("not an answer") == Calls{"status"}, "or when it cannot be told");
}

void Standings() {
  g_section = "standings";
  ThemeStep step;
  step.id = "a";
  step.synced = true;
  ThemeStandings before, now;
  NoteThemeStanding(step, false, true, before, &now);
  Check(now["a"] == ThemeStanding{"a", true, ""}, "synced");
  before = now;
  now.clear();
  ThemeStep held;
  held.id = "a";
  held.reason = "HELD";
  NoteThemeStanding(held, true, true, before, &now);
  Check(now["a"] == ThemeStanding{"a", true, ""}, "while it waits out the quiet time, what was said stands");
  now.clear();
  NoteThemeStanding(held, true, true, {}, &now);
  Check(now.empty(), "and nothing is said of a new one");
  NoteThemeStanding(step, false, false, before, &now);
  Check(now.empty(), "a step that was not done is not synced");
  ThemeStep waiting;
  waiting.id = "b";
  waiting.reason = "MASS_DELETE_HELD";
  NoteThemeStanding(waiting, false, true, before, &now);
  Check(ThemesAwaitingDeletion(now) == std::vector<std::string>{"b"}, "what waits for the person");
  for (const char* reason : {"DIFFERENT_THEME", "DELETED_ELSEWHERE", "BAD_RECORD", "VAULT_FULL", "TOO_MANY_FOLDERS", "TOO_LARGE", "CANNOT_WRITE"}) {
    const std::string text = ThemeReasonText(reason, "harbor");
    Check(text.find("harbor") != std::string::npos && text.find("Mac") == std::string::npos, std::string("it is said, naming the theme: ") + reason);
  }
  for (const char* reason : {"", "HELD", "NOT_LOADING", "MASS_DELETE_HELD", "NEWER_RECORD", "NO_FILES"}) {
    Check(ThemeReasonText(reason, "harbor").empty(), std::string("nothing is said: ") + reason);
  }
}

}  // namespace

int main() {
  Table();
  Deletions();
  Content();
  Limits();
  FullVault();
  Queued();
  MassDelete();
  UnlookedThemes();
  Confirmation();
  AllGoneWithEditsElsewhere();
  FirstSend();
  SendsThatDidNotTake();
  HalfWrittenThenDeleted();
  HalfSavedAfterASendNotTaken();
  BudgetBoundary();
  WaitingSize();
  UnreadableRecord();
  SnapshotPlusTail();
  HubAction();
  Marker();
  NoCommonGround();
  Memory();
  WhatIsWritten();
  Retries();
  FolderIdentity();
  Passes();
  QuietTime();
  AskingTheReplica();
  Standings();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
