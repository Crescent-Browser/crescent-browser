// Copyright 2026 Crescent Authors. MIT License.
// Tests for the rules of SuperBoost scripts (chromium/crescent/superboost_script_policy.h, v0.2 step 6, PR 10), which are pure and so run here: each condition that
// keeps a script.js from running, taken alone; the record of the Scripts switch; what Chromium is given; which page a script runs on and what a call from it may do;
// the commands and default keys of a boost.
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "chromium/crescent/superboost_script_policy.h"
#include "chromium/crescent/superboost_shim.h"

using namespace crescent;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.substr(0, 600).c_str());
  }
}

bool TestSuffix(std::string_view host) { return host == "co.uk" || host == "github.io"; }

bool Contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

const std::string kSites = "sites = [\"example.com\"]\n";
const std::string kScript = "document.title = 'boosted';\n";

SuperBoostEntry Make(const std::string& id, const std::string& toml, std::optional<std::string> script = kScript, const SuperBoostEntry* before = nullptr) {
  SuperBoostFiles files;
  files.id = id;
  files.toml = toml;
  files.script = std::move(script);
  return MakeSuperBoostEntry(files, config::Os::kMac, TestSuffix, before);
}

SuperBoostSnapshot Snapshot(std::vector<SuperBoostEntry> entries) {
  SuperBoostSnapshot snapshot;
  snapshot.boosts = std::move(entries);
  return snapshot;
}

SuperBoostScriptGate Approved(const std::vector<SuperBoostEntry>& entries) {
  SuperBoostScriptGate gate;
  for (const SuperBoostEntry& entry : entries) {
    if (const auto approval = SuperBoostApprovalFor(entry)) gate.approvals[entry.file.id] = *approval;
  }
  return gate;
}

void Conditions() {
  g_section = "what keeps a script from running";
  const SuperBoostEntry entry = Make("a", kSites);
  const SuperBoostScriptGate gate = Approved({entry});
  Check(SuperBoostScriptStateOf(entry, gate) == SuperBoostScriptState::kRun, "an approved script of a boost that is on runs");
  Check(entry.status.state == SuperBoostState::kOn && !entry.applies, "a boost with only a script is on, and has no CSS to apply");
  Check(entry.script == kScript && entry.script_hash.size() == 64, "the entry holds the bytes that were hashed");

  Check(SuperBoostScriptStateOf(entry, SuperBoostScriptGate()) == SuperBoostScriptState::kOff, "with no record, off");
  Check(!SuperBoostScriptSwitchOn(entry, SuperBoostScriptGate()), "and the switch shows off");
  SuperBoostScriptGate safe = gate;
  safe.safe_mode = true;
  Check(SuperBoostScriptStateOf(entry, safe) == SuperBoostScriptState::kSafeMode, "safe mode alone");
  Check(Contains(SuperBoostScriptStatusText(entry, safe), "safe mode"), "and the status says so");
  Check(PlanSuperBoostScripts(Snapshot({entry}), safe).empty(), "and nothing is planned");

  const SuperBoostEntry off = Make("a", "enabled = false\n" + kSites);
  Check(SuperBoostScriptStateOf(off, gate) == SuperBoostScriptState::kBoostOff, "the boost switched off alone");
  Check(SuperBoostScriptSwitchOn(off, gate), "which leaves the Scripts switch as it was");
  const SuperBoostEntry nowhere = Make("a", "sites = []\n");
  Check(SuperBoostScriptStateOf(nowhere, gate) == SuperBoostScriptState::kBoostOff, "for no page alone");

  const SuperBoostEntry edited = Make("a", kSites, kScript + "// one more line\n");
  Check(SuperBoostScriptStateOf(edited, gate) == SuperBoostScriptState::kChanged, "an edited script alone");
  Check(Contains(SuperBoostScriptStatusText(edited, gate), "script.js changed"), "and the status says what changed");
  Check(!SuperBoostScriptSwitchOn(edited, gate), "and the switch shows off");
  Check(PlanSuperBoostScripts(Snapshot({edited}), gate).empty(), "and nothing is planned");
  for (const char* change : {"sites = [\"example.com\", \"example.org\"]\n", "sites = [\"example.com\"]\npaths = [\"/x/*\"]\n", "sites = [\"example.com\"]\nexclude = [\"/x/*\"]\n",
                             "sites = [\"example.com\"]\nframes = \"all\"\n", "sites = [\"example.com\"]\nworld = \"main\"\n",
                             "sites = [\"example.com\"]\npermissions = [\"spaces.read\"]\n", "sites = [\"example.com\"]\nhttp = true\n"}) {
    const SuperBoostEntry other = Make("a", change);
    Check(SuperBoostScriptStateOf(other, gate) == SuperBoostScriptState::kChanged, std::string("a hashed key changed: ") + change);
    Check(Contains(SuperBoostScriptStatusText(other, gate), "boost.toml changed"), std::string("and is named: ") + change);
  }
  const SuperBoostEntry renamed = Make("a", kSites + "name = \"Another\"\nrun_at = \"start\"\n[vars]\nx = \"y\"\n");
  Check(SuperBoostScriptStateOf(renamed, gate) == SuperBoostScriptState::kRun, "a key that is not hashed leaves it on");

  const SuperBoostEntry bad = Make("a", kSites, std::string("\xff\xfe", 2));
  Check(bad.has_script && bad.script.empty() && bad.script_hash.size() == 64, "a script that is not UTF-8 is not held, and its bytes are still told apart");
  Check(SuperBoostScriptStateOf(bad, gate) == SuperBoostScriptState::kProblem && !SuperBoostApprovalFor(bad), "and does not run, and cannot be approved");
  SuperBoostFiles unreadable;
  unreadable.id = "a";
  unreadable.toml = kSites;
  unreadable.style = "a { b: c }";
  unreadable.script_problem = "script.js cannot be read";
  const SuperBoostEntry held = MakeSuperBoostEntry(unreadable, config::Os::kMac, TestSuffix, &entry);
  Check(SuperBoostScriptStateOf(held, gate) == SuperBoostScriptState::kProblem, "a script that cannot be read does not run, whatever was read before");
  Check(held.applies, "and the CSS goes on");

  // A boost kept on its last good boost.toml runs no script, and an edit seen meanwhile still takes the record away.
  SuperBoostFiles broken;
  broken.id = "a";
  broken.toml = "sites = [";
  broken.script = kScript + "x();";
  const SuperBoostEntry kept = MakeSuperBoostEntry(broken, config::Os::kMac, TestSuffix, &entry);
  Check(kept.status.state == SuperBoostState::kKept && kept.script == *broken.script, "a kept boost holds the script of this read, not of the last good one");
  Check(SuperBoostScriptStateOf(kept, gate) == SuperBoostScriptState::kUnread && SuperBoostApprovalOutdated(kept, gate.approvals.at("a")), "so it does not run, and its edit counts");
  Check(!SuperBoostScriptBlock(kept, gate).empty(), "and it cannot be switched on while it does not read");

  const SuperBoostEntry none = Make("a", kSites, std::nullopt);
  Check(SuperBoostScriptStateOf(none, gate) == SuperBoostScriptState::kNone && SuperBoostScriptStatusText(none, gate).empty(), "no script, nothing to say");
  Check(SuperBoostScriptBlock(entry, gate).empty() && !SuperBoostScriptBlock(entry, safe).empty(), "safe mode blocks the switch");
  Check(SuperBoostScriptSeen(entry) != SuperBoostScriptSeen(edited) && !SuperBoostScriptSeen(entry).empty(), "what a row was drawn from changes with the script");
  Check(SuperBoostSnapshotKey(Snapshot({entry})) != SuperBoostSnapshotKey(Snapshot({edited})), "and an edit of the script is a change of the snapshot");
}

void FromElsewhere() {
  g_section = "approval of code from elsewhere";
  const auto approval = SuperBoostApprovalFromFiles("a", kSites, kScript, config::Os::kMac, TestSuffix);
  const auto here = SuperBoostApprovalFor(Make("a", kSites));
  Check(approval && here && *approval == *here, "the bytes that were approved give the record of the same bytes read here");
  Check(!SuperBoostApprovalFromFiles("a", kSites, std::nullopt, config::Os::kMac, TestSuffix), "no script, no record");
  Check(!SuperBoostApprovalFromFiles("a", std::string("sites = ["), kScript, config::Os::kMac, TestSuffix), "a boost.toml that does not read gives none");
}

void Plans() {
  g_section = "what Chromium is given";
  const SuperBoostEntry plain = Make("a", kSites + "frames = \"all\"\nrun_at = \"start\"\n[vars]\nname = \"v\"\n");
  const SuperBoostEntry paths = Make("b", kSites + "paths = [\"/x/*\"]\n");
  const SuperBoostEntry main = Make("c", kSites + "world = \"main\"\npermissions = [\"spaces.read\"]\n");
  const SuperBoostEntry unapproved = Make("d", kSites);
  const SuperBoostScriptGate gate = Approved({plain, paths, main});
  const std::vector<SuperBoostScriptRun> runs = PlanSuperBoostScripts(Snapshot({plain, paths, main, unapproved}), gate);
  Check(runs.size() == 3, "the approved ones only");
  if (runs.size() != 3) return;
  Check(runs[0].code == SuperBoostGuardedCode(kScript) && Contains(runs[0].code, kScript) && !runs[0].script.main_world, "the approved bytes, behind the check of the document's type");
  Check(runs[0].script.world_id == SuperBoostWorldId("a", gate.approvals.at("a")) && runs[0].script.world_id.starts_with("a/"), "a world of its own, named for the boost and the version");
  Check(runs[0].script.run_at == config::BoostRunAt::kStart && runs[0].script.all_frames && runs[0].registered, "at its run_at, in all frames, registered");
  Check(Contains(runs[0].shim, "crescent") && Contains(runs[0].shim, "\\\"name\\\":\\\"v\\\""), "with the shim and its variables");
  Check(!runs[1].registered, "a boost with paths is put on each document");
  Check(runs[2].script.main_world && runs[2].script.world_id.empty() && runs[2].shim.empty(), "the page's own world gets no shim");

  Check(SuperBoostJsString("a\"b\\c\n") == "\"a\\\"b\\\\c\\u000a\"", "a JavaScript string is escaped");
  const SuperBoostEntry vars = Make("v", kSites + "[vars]\nn = 3\nb = true\nt = \"__VARS__ \\\" x\"\n");
  const std::string shim = BuildSuperBoostShim(vars.file);
  Check(Contains(shim, "\\\"n\\\":3") && Contains(shim, "\\\"b\\\":true"), "numbers and booleans are written as they are");
  Check(Contains(BuildSuperBoostCommandCall("x\"y"), "__crescentCommand(\"x\\\"y\")"), "a command's name is a string");
}

void Pages() {
  g_section = "pages and calls";
  const SuperBoostEntry a = Make("a", kSites + "permissions = [\"spaces.read\"]\n");
  const SuperBoostEntry b = Make("b", "sites = [\"other.example\"]\npermissions = [\"pins.write\"]\n");
  const SuperBoostEntry main = Make("c", kSites + "world = \"main\"\n");
  const SuperBoostSnapshot snapshot = Snapshot({a, b, main});
  const SuperBoostScriptGate gate = Approved({a, b, main});
  Check(SuperBoostScriptRunsAt(a, gate, "https", "example.com", "/", true), "on its site");
  Check(!SuperBoostScriptRunsAt(a, gate, "https", "other.example", "/", true), "and on no other");
  Check(!SuperBoostScriptRunsAt(a, gate, "http", "example.com", "/", true), "not on http unless it says so");
  Check(!SuperBoostScriptRunsAt(a, gate, "chrome", "example.com", "/", true), "never on another scheme");
  Check(!SuperBoostScriptRunsAt(a, gate, "https", "example.com", "/", false), "not in a frame unless it says all frames");
  const SuperBoostEntry google = Make("g", "sites = [\"*.google.com\"]\n");
  Check(!SuperBoostScriptRunsAt(google, Approved({google}), "https", "chromewebstore.google.com", "/", true), "never on the Web Store");

  const std::string wa = SuperBoostWorldId("a", gate.approvals.at("a")), wb = SuperBoostWorldId("b", gate.approvals.at("b")),
                    wc = SuperBoostWorldId("c", gate.approvals.at("c"));
  const auto mine = SuperBoostPermissionsAt(snapshot, gate, wa, "https", "example.com", "/", true);
  Check(mine && *mine == std::vector<std::string>{"spaces.read"}, "a call has the permissions of its boost only");
  Check(!SuperBoostPermissionsAt(snapshot, gate, wb, "https", "example.com", "/", true), "another boost's world is refused on this page");
  Check(!SuperBoostPermissionsAt(snapshot, gate, "nothing", "https", "example.com", "/", true), "as is a boost that is not there");
  Check(!SuperBoostPermissionsAt(snapshot, gate, wc, "https", "example.com", "/", true), "a script in the page's world has no way to call, and none is taken");
  Check(!SuperBoostPermissionsAt(snapshot, SuperBoostScriptGate(), wa, "https", "example.com", "/", true), "a script that is not approved is refused");
  Check(!SuperBoostPermissionsAt(snapshot, gate, wa, "https", "example.com", "/", false), "and a call from a frame it does not run in");
  Check(!SuperBoostPermissionsAt(snapshot, gate, "a", "https", "example.com", "/", true), "the boost's id alone is no world");

  Check(Contains(SuperBoostScriptSummary(a.file), "Runs inside pages on example.com while you are signed in there."), "the switch says where");
  Check(Contains(SuperBoostScriptSummary(a.file), "See the names of your Spaces"), "and what it may");
  Check(Contains(SuperBoostScriptSummary(main.file), "page's own world"), "and that it is in the page's world");
}

void Commands() {
  g_section = "commands and keys";
  const std::string command = "[command.go]\ntitle = \"Go\"\nkey = \"Mod+Alt+G\"\n";
  const SuperBoostEntry a = Make("a", kSites + command);
  const SuperBoostEntry b = Make("b", kSites + command + "[command.other]\ntitle = \"Other\"\nkey = \"Mod+Alt+J\"\n");
  const SuperBoostEntry main = Make("c", kSites + "world = \"main\"\n[command.x]\ntitle = \"X\"\nkey = \"Mod+Alt+K\"\n");
  const SuperBoostEntry off = Make("d", "enabled = false\n" + kSites + "[command.y]\ntitle = \"Y\"\nkey = \"Mod+Alt+Y\"\n");
  const SuperBoostSnapshot snapshot = Snapshot({a, b, main, off});
  const SuperBoostScriptGate gate = Approved({a, main, off});
  const std::vector<SuperBoostCommandRow> rows = SuperBoostCommandsAt(snapshot, gate, "https", "example.com", "/");
  Check(rows.size() == 1 && rows[0].id == "boost.a.go" && rows[0].title == "Go" && rows[0].name == "go",
        "the commands of the scripts that run on the page, in a world of their own");
  Check(SuperBoostCommandsAt(snapshot, gate, "https", "other.example", "/").empty(), "none on another page");

  const std::vector<SuperBoostDefaultKey> keys = SuperBoostDefaultKeys(snapshot);
  Check(keys.size() == 2 && keys[0].command_ids == std::vector<std::string>{"boost.a.go", "boost.b.go"} && keys[1].command_ids == std::vector<std::string>{"boost.b.other"},
        "one entry a chord, with every boost that asks, and none of a boost that is off");

  const auto chord = [](std::string_view text) { return *config::ParseKeyChord(text, config::Os::kMac).chord; };
  Check(config::DefaultKeyIsFree(chord("Mod+Ctrl+Alt+G"), "boost.a.go", nullptr, config::Os::kMac), "a free chord");
  for (const char* taken : {"Mod+C", "Mod+V", "Mod+Shift+Z", "Mod+T", "Mod+W", "Mod+L", "Mod+H"}) {
    Check(!config::DefaultKeyIsFree(chord(taken), "boost.a.go", nullptr, config::Os::kMac), std::string(taken) + " is not a boost's to take");
  }
  const config::KeybindingsResolved resolved = config::ResolveKeybindings("[all]\n\"Mod+Ctrl+Alt+G\" = \"\"\n\"Mod+Ctrl+Alt+J\" = \"boost.b.other\"\n", config::Os::kMac, {});
  Check(!config::DefaultKeyIsFree(chord("Mod+Ctrl+Alt+G"), "boost.a.go", &resolved, config::Os::kMac), "a chord a line of keybindings.toml speaks of");
  Check(!config::DefaultKeyIsFree(chord("Mod+Ctrl+Alt+Y"), "boost.b.other", &resolved, config::Os::kMac), "a command a line gives its own key has no default");
  const config::KeyBinding* bound = resolved.Find(chord("Mod+Ctrl+Alt+J"));
  Check(bound && bound->target == config::KeyTarget::kEntry && bound->id == "boost.b.other", "keybindings.toml binds a boost's command");
}

// An approval binds a world: a document that ran one version is answered nothing under the next one.
void Versions() {
  g_section = "versions";
  const std::string toml = kSites + "permissions = [\"spaces.read\"]\n";
  const SuperBoostEntry first = Make("a", toml);
  const SuperBoostEntry second = Make("a", kSites + "permissions = [\"spaces.read\", \"tabs.open\"]\n");
  const SuperBoostEntry edited = Make("a", toml, kScript + "x();");
  const std::string old_world = SuperBoostWorldId("a", *SuperBoostApprovalFor(first));
  Check(SuperBoostWorldId("a", *SuperBoostApprovalFor(second)) != old_world, "other keys, another world");
  Check(SuperBoostWorldId("a", *SuperBoostApprovalFor(edited)) != old_world, "other bytes, another world");
  Check(SuperBoostWorldBoost(old_world) == "a", "the world names its boost");
  for (const SuperBoostEntry& now : {second, edited}) {
    const SuperBoostScriptGate gate = Approved({now});
    Check(!SuperBoostPermissionsAt(Snapshot({now}), gate, old_world, "https", "example.com", "/", true), "the earlier world is refused after another approval");
    Check(SuperBoostWorldIsOld(Snapshot({now}), gate, old_world), "and is known as old");
    Check(!SuperBoostWorldIsOld(Snapshot({now}), gate, SuperBoostWorldId("a", gate.approvals.at("a"))), "the present one is not");
  }
  Check(!SuperBoostWorldIsOld(Snapshot({second}), SuperBoostScriptGate(), old_world), "a script that is off is not merely old");

  Check(!SuperBoostApprovalOutdated(first, *SuperBoostApprovalFor(first)), "what was approved");
  Check(SuperBoostApprovalOutdated(edited, *SuperBoostApprovalFor(first)), "other bytes");
  Check(SuperBoostApprovalOutdated(second, *SuperBoostApprovalFor(first)), "other keys");
  Check(SuperBoostApprovalOutdated(Make("a", toml, std::string("\xff\xfe", 2)), *SuperBoostApprovalFor(first)), "bytes that are not text are other bytes");
  SuperBoostFiles large;
  large.id = "a";
  large.toml = toml;
  large.script_problem = "script.js is too large";
  large.script_too_large = true;
  Check(SuperBoostApprovalOutdated(MakeSuperBoostEntry(large, config::Os::kMac, TestSuffix, &first), *SuperBoostApprovalFor(first)), "a script grown too large is other bytes");
  SuperBoostFiles unreadable;
  unreadable.id = "a";
  unreadable.toml = toml;
  unreadable.script_problem = "script.js cannot be read";
  Check(!SuperBoostApprovalOutdated(MakeSuperBoostEntry(unreadable, config::Os::kMac, TestSuffix, &first), *SuperBoostApprovalFor(first)), "a file that could not be read says nothing");
  const SuperBoostEntry kept = Make("a", "sites = [", kScript, &first);
  Check(kept.status.state == SuperBoostState::kKept && !SuperBoostApprovalOutdated(kept, *SuperBoostApprovalFor(first)), "nor does a boost.toml that does not read");
  Check(!SuperBoostApprovalOutdated(kept, *SuperBoostApprovalFor(second)), "the keys of a boost.toml kept from before are not held against a record");
  Check(SuperBoostScriptStateOf(kept, Approved({first})) == SuperBoostScriptState::kUnread, "but the script does not run meanwhile, with the same bytes");
  Check(PlanSuperBoostScripts(Snapshot({kept}), Approved({first})).empty(), "and nothing is planned");
  Check(!SuperBoostPermissionsAt(Snapshot({kept}), Approved({first}), old_world, "https", "example.com", "/", true), "and a call is refused");
}

void TooMany() {
  g_section = "more worlds than the browser keeps apart";
  const auto make = [](int count, const std::string& toml) {
    std::vector<SuperBoostEntry> entries;
    for (int i = 0; i < count; ++i) entries.push_back(Make((i < 10 ? "b0" : "b") + std::to_string(i), toml));
    return entries;
  };
  std::vector<SuperBoostEntry> entries = make(11, kSites);
  SuperBoostScriptGate gate = Approved(entries);
  Check(PlanSuperBoostScripts(Snapshot(entries), gate).size() == kSuperBoostMaxWorlds && kSuperBoostMaxWorlds == 10, "ten of eleven boosts of one site run");
  SuperBoostFillGate(Snapshot(entries), &gate);
  Check(gate.crowded == std::set<std::string, std::less<>>{"b10"}, "the last by id is left out");
  Check(SuperBoostScriptStateOf(entries[10], gate) == SuperBoostScriptState::kTooMany && Contains(SuperBoostScriptStatusText(entries[10], gate), "Left out: b10"), "and named");
  Check(!SuperBoostPermissionsAt(Snapshot(entries), gate, SuperBoostWorldId("b10", gate.approvals.at("b10")), "https", "example.com", "/", true), "and answered nothing");

  gate.approvals.erase("b00");
  SuperBoostFillGate(Snapshot(entries), &gate);
  Check(gate.crowded.empty(), "one that is off takes no world");

  std::vector<SuperBoostEntry> with_main = make(10, kSites);
  with_main.push_back(Make("c", kSites + "world = \"main\"\n"));
  SuperBoostScriptGate main_gate = Approved(with_main);
  SuperBoostFillGate(Snapshot(with_main), &main_gate);
  Check(main_gate.crowded.empty(), "nor does one in the page's own world");

  std::vector<SuperBoostEntry> wide = make(10, "sites = [\"mail.example.com\"]\n");
  wide.push_back(Make("c", "sites = [\"*.example.com\"]\n"));
  SuperBoostScriptGate wide_gate = Approved(wide);
  SuperBoostFillGate(Snapshot(wide), &wide_gate);
  Check(wide_gate.crowded.size() == 1, "a family of sites meets its members");

  std::vector<SuperBoostEntry> apart;
  for (int i = 0; i < 12; ++i) apart.push_back(Make("s" + std::to_string(i), "sites = [\"s" + std::to_string(i) + ".example\"]\n"));
  SuperBoostScriptGate apart_gate = Approved(apart);
  SuperBoostFillGate(Snapshot(apart), &apart_gate);
  Check(apart_gate.crowded.empty(), "boosts of different sites are not counted together");
}

void Unsupported() {
  g_section = "a platform with no code trust";
  const SuperBoostEntry a = Make("a", kSites + "[command.go]\ntitle = \"Go\"\n");
  SuperBoostScriptGate gate = Approved({a});
  const std::string world = SuperBoostWorldId("a", gate.approvals.at("a"));
  gate.unsupported = true;
  Check(SuperBoostScriptStateOf(a, gate) == SuperBoostScriptState::kUnsupported && Contains(SuperBoostScriptStatusText(a, gate), "Windows"), "no script, and why");
  Check(!SuperBoostScriptBlock(a, gate).empty(), "the switch cannot be turned on");
  Check(PlanSuperBoostScripts(Snapshot({a}), gate).empty(), "nothing is planned");
  Check(SuperBoostCommandsAt(Snapshot({a}), gate, "https", "example.com", "/").empty(), "no command");
  Check(!SuperBoostPermissionsAt(Snapshot({a}), gate, world, "https", "example.com", "/", true), "no call");
}

void SharedKeys() {
  g_section = "one key, several boosts";
  const std::string command = "[command.go]\ntitle = \"Go\"\nkey = \"Mod+Alt+G\"\n";
  const SuperBoostEntry a = Make("a", kSites + command), b = Make("b", kSites + command), c = Make("c", "sites = [\"other.example\"]\n" + command);
  const SuperBoostSnapshot snapshot = Snapshot({a, b, c});
  SuperBoostScriptGate gate = Approved({a, c});
  const std::string target = "boost.a.go boost.b.go boost.c.go";
  Check(SuperBoostPickCommand(target, SuperBoostCommandsAt(snapshot, gate, "https", "example.com", "/")) == "boost.a.go", "the one that is on for the page");
  Check(SuperBoostPickCommand(target, SuperBoostCommandsAt(snapshot, gate, "https", "other.example", "/")) == "boost.c.go", "another site's on its own");
  Check(SuperBoostPickCommand(target, SuperBoostCommandsAt(snapshot, gate, "https", "nothing.example", "/")).empty(), "none where none is");
  SuperBoostFillGate(snapshot, &gate);
  Check(gate.key_notes.empty(), "boosts of different sites are no conflict");
  gate = Approved({a, b, c});
  Check(SuperBoostPickCommand(target, SuperBoostCommandsAt(snapshot, gate, "https", "example.com", "/")).empty(), "two on one page: neither");
  SuperBoostFillGate(snapshot, &gate);
  Check(Contains(SuperBoostScriptStatusText(a, gate), "same key") && !Contains(SuperBoostScriptStatusText(c, gate), "same key"), "and the two say so");
}

// The text the record keeps. The live smoke writes a record by hand (tools/chromium-superboost-script-live-smoke.mjs), in this form.
void RecordForm() {
  const config::BoostFile file = Make("a", "sites = [\"a.example\"]\nhttp = true\npermissions = [\"tabs.read\", \"pins.read\"]\n").file;
  const auto part = [](const char* text) { return ":" + config::Sha256Hex(text); };
  Check(config::BoostScriptsKey(file) == "1" + part("http://a.example\nhttps://a.example\n") + part("") + part("") + part("top") + part("isolated") +
                                             part("pins.read\ntabs.read\n"),
        "the form of the record's key");
}

}  // namespace

int main() {
  RecordForm();
  Conditions();
  FromElsewhere();
  Plans();
  Pages();
  Commands();
  Versions();
  TooMany();
  Unsupported();
  SharedKeys();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
