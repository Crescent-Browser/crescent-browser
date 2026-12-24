// Copyright 2026 Crescent Authors. MIT License.
// Tests for undo in the config folder (v0.2 step 8, row 8.8): what a plan says and leaves, what it marks as code, and carrying it out against everything that can happen meanwhile: a save
// at any moment, an editor that has the file open, a link in the place of a folder, a disk that fails or a stop at every call. Real files, in a temporary folder.
#include "native/core/config/config_undo.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/config/config_history.h"
#include "native/core/config/migrations.h"
#include "native/core/config/test/config_history_testing.h"
#include "native/core/fs/fs.h"
#include "native/core/fs/publish.h"

using namespace history_test;

namespace {

HistoryTextReader ReaderOf(const Place& place) {
  return [data = place.data](const HistoryVersion& version) { return ReadHistoryVersion(data, version); };
}

std::string ShowPlan(const UndoPlan& plan) {
  if (!plan.ok) return "refused: " + plan.why;
  std::string out;
  for (const UndoStep& step : plan.steps) {
    out += step.action == UndoAction::kWrite ? "write " : step.action == UndoAction::kRemove ? "remove " : "leave ";
    out += step.path;
    if (step.action == UndoAction::kWrite) out += "=" + step.text;
    if (step.runs != UndoRuns::kNothing) out += step.runs == UndoRuns::kCode ? " !code" : " !names";
    out += "\n";
    if (step.action == UndoAction::kLeave) out += "  " + step.sentence + "\n";
    Check((step.action == UndoAction::kLeave) == (step.why != UndoWhy::kNone) && (step.action == UndoAction::kLeave) != step.sentence.empty(), "undo: a file that is left says why, and no other: " + step.path);
    Check(step.action == UndoAction::kWrite || step.text.empty(), "undo: only a write has a text");
  }
  return out;
}

struct Undoing {
  Undoing() : recorder(place.data, place.config) {}
  uint64_t Record() {
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(done.recorded, "undo: recorded: " + done.why);
    return done.changes.empty() ? 0 : done.changes.back();
  }
  UndoPlan Plan(uint64_t n, UndoKind kind, const std::string& only = "") const {
    return PlanUndo(ReadHistory(place.data).index, n, kind, place.config, LookAtConfigFolder(place.config), ReaderOf(place), only);
  }
  Place place;
  HistoryRecorder recorder;
};

// The time of NowMs() in UTC, as the names of copies have it.
std::string TimeInNames() {
  const std::time_t at = static_cast<std::time_t>(Now());
  std::tm parts = {};
  gmtime_r(&at, &parts);
  char text[32];
  std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S-000", &parts);
  return text;
}

// Carries a plan out, by the person in Settings. Every step that is to change something does, but for `left`.
std::vector<UndoDone> CarryOut(Undoing* undoing, const UndoPlan& plan, const std::string& what, size_t left = 0) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder root = fs::Folder::Open(undoing->place.config, &opened, nullptr, /*follow_link=*/true);
  std::string why;
  const fs::Folder backups = OpenConfigBackups(root, &why);
  Check(backups.ok(), what + ": the folder for copies: " + why);
  NoteUndo(&undoing->recorder, plan);
  std::vector<UndoDone> done = CarryOutUndo(root, plan, backups, UndoBy::kPerson, NowMs());
  Check(done.size() == plan.steps.size(), what + ": one answer for each step");
  size_t not_done = 0;
  for (size_t i = 0; i < done.size() && i < plan.steps.size(); ++i) {
    const UndoStep& step = plan.steps[i];
    Check(done[i].path == step.path && (done[i].what != UndoDone::What::kLeft || !done[i].sentence.empty()), what + ": the answers are in the order of the steps");
    if (step.action == UndoAction::kLeave) Check(done[i].what == UndoDone::What::kLeft && done[i].sentence == step.sentence, what + ": a file that is left is left");
    if (step.action != UndoAction::kLeave && done[i].what == UndoDone::What::kLeft) ++not_done;
    if (!done[i].kept_as.empty()) Check(Hash(Read(undoing->place.config + "/" + done[i].kept_as)) == step.now.id && Has(done[i].kept_as, "/" + TimeInNames()), what + ": what was there is kept, under the time of now: " + done[i].kept_as);
  }
  Check(not_done == left, what + ": " + std::to_string(not_done) + " not done");
  return done;
}

void TestPlan() {
  {
    // One change: what still holds what the change made goes back, and the rest is named.
    Undoing u;
    u.place.Put("settings.toml", "s1");
    u.place.Put("rules.toml", "r1");
    u.place.Put("links.toml", "l1");
    u.place.Put("menus.toml", "m1");
    u.place.Put("themes/gone", "g1");
    u.place.Put("downloads.toml", SecretText());
    u.place.Put("layout.toml", "a = 1\n");
    u.Record();
    u.place.Put("settings.toml", "s2");
    u.place.Put("rules.toml", "r2");
    u.place.Put("links.toml", "l2");
    u.place.Put("menus.toml", "m2");
    u.place.Put("themes/new", "n2");
    u.place.Put("themes/newer", "n2");
    u.place.Put("downloads.toml", "a = 1\n");
    u.place.Put("layout.toml", SecretText());
    u.place.Put("mods/example.tidy/manifest.json", "{}");
    u.place.Drop("themes/gone");
    const uint64_t n = u.Record();
    u.place.Put("rules.toml", "r3");    // recorded
    u.place.Put("links.toml", "l1");    // back already
    u.place.Put("menus.toml", "m3");
    u.Record();
    u.place.Drop("themes/newer");
    const std::string held = HistoryHeldText(HistoryHeld::kSecret);
    const UndoPlan plan = u.Plan(n, UndoKind::kThisChange);
    Equal(ShowPlan(plan),
          "leave links.toml\n  links.toml is as it was already.\n"
          "write themes/gone=g1\n"
          "remove themes/new\n"
          "leave themes/newer\n  themes/newer is as it was already.\n"
          "leave downloads.toml !names\n  downloads.toml is left as it is: the version from then was not kept (" + held + ").\n"
          "leave layout.toml !names\n  layout.toml is left as it is: " + held + ", so what would be replaced is not known.\n"
          "leave menus.toml !names\n  menus.toml was edited since, and is left as it is.\n"
          "leave rules.toml !names\n  rules.toml was edited since, and is left as it is.\n"
          "write settings.toml=s1 !names\n"
          "leave mods/example.tidy !code\n  mods/example.tidy is a mod, and mods are not put back from here.\n",
          "undo: one change");
    CarryOut(&u, plan, "undo: one change");
    const uint64_t undone = u.Record();
    const HistoryRead after = ReadHistory(u.place.data);
    Check(after.index.Change(undone) != nullptr && after.index.Change(undone)->source == HistorySource::kUndo && after.index.Change(undone)->files.size() == 3, "undo: it is in the history as an undo");
    Check(Read(u.place.config + "/settings.toml") == "s1" && Read(u.place.config + "/themes/gone") == "g1" && !There(u.place.config + "/themes/new") && Read(u.place.config + "/rules.toml") == "r3", "undo: one change, carried out");
    // An undo is a change, and can be undone.
    CarryOut(&u, u.Plan(undone, UndoKind::kThisChange), "undo: the undo");
    Check(Read(u.place.config + "/settings.toml") == "s2" && !There(u.place.config + "/themes/gone") && Read(u.place.config + "/themes/new") == "n2", "undo: the undo is undone");
  }
  {
    // Back to before: every file that is not as it was, and nothing about the ones that are.
    Undoing u;
    u.place.Put("settings.toml", "s1");
    u.place.Put("rules.toml", "r1");
    u.place.Put("menus.toml", SecretText());
    u.place.Put("layout.toml", SecretText());
    u.place.Put("themes/same", "t");
    u.Record();
    const std::map<std::string, std::string> before = Tree(u.place.config);
    u.place.Put("settings.toml", "s2");
    const uint64_t n = u.Record();
    u.place.Put("settings.toml", "s3");
    u.place.Put("menus.toml", SecretText() + "#");
    u.place.Drop("rules.toml");
    u.place.Put("themes/add", "x");
    u.Record();
    const std::string held = HistoryHeldText(HistoryHeld::kSecret);
    const UndoPlan plan = u.Plan(n, UndoKind::kBackToBefore);
    Equal(ShowPlan(plan),
          "remove themes/add\n"
          "leave menus.toml !names\n  menus.toml is left as it is: the version from then was not kept (" + held + ").\n"
          "write rules.toml=r1 !names\nwrite settings.toml=s1 !names\n", "undo: back to before");
    CarryOut(&u, plan, "undo: back");
    std::map<std::string, std::string> after = Tree(u.place.config);
    after["menus.toml"] = SecretText();
    std::erase_if(after, [](const auto& file) { return file.first.starts_with("config-backups/"); });
    Check(after == before, "undo: everything else is as it was");
    // One path only, as the CLI asks.
    Equal(ShowPlan(u.Plan(n, UndoKind::kBackToBefore, "themes/same")), "leave themes/same\n  themes/same is as it was already.\n", "undo: one path always has a step");
    Equal(ShowPlan(u.Plan(n, UndoKind::kThisChange, "themes/same")), "leave themes/same\n  themes/same is not one of the files of this change.\n", "undo: a path that is not in the change");
    for (const char* path : {"../x", "/etc/passwd", "notes.txt", "mods/a/b"}) Equal(ShowPlan(u.Plan(n, UndoKind::kBackToBefore, path)), std::string("leave ") + path + "\n  " + path + " is not a file that the history keeps, and is left as it is.\n", "undo: a path that is not ours");
  }
  {
    // What is in the way.
    Undoing u;
    u.place.Put("themes/a/x", "1");
    u.place.Put("themes/b", "1");
    u.place.Put("themes/Case", "1");
    u.place.Put("themes/c/x", "1");
    u.Record();
    for (const char* path : {"themes/a", "themes/b", "themes/Case", "themes/c"}) u.place.Drop(path);
    const uint64_t n = u.Record();
    u.place.Put("themes/a", "now a file");
    u.place.Put("themes/b/y", "now a folder");
    u.place.Put("themes/case", "2");
    Check(symlink("a", (u.place.config + "/themes/c").c_str()) == 0, "a link in the place of a folder");
    u.Record();
    Equal(ShowPlan(u.Plan(n, UndoKind::kBackToBefore)),
          "leave themes/Case\n  themes/Case is left as it is: something there has the same name but for capital letters or accents.\n"
          "remove themes/a\n"
          "leave themes/a/x\n  themes/a/x is left as it is: something else is in its place now.\n"
          "leave themes/b\n  themes/b is left as it is: something else is in its place now.\n"
          "remove themes/b/y\n"
          "leave themes/c\n  themes/c is left as it is: " + std::string(HistoryHeldText(HistoryHeld::kLink)) + ", so what would be replaced is not known.\n"
          "leave themes/c/x\n  themes/c/x is left as it is: something else is in its place now.\n"
          "leave themes/case\n  themes/case is left as it is: something there has the same name but for capital letters or accents.\n",
          "undo: a file, a folder, a link and another spelling in the way");
  }
  {
    // Versions that are not kept any more, a reader that lies, a file that cannot be looked at, a file that changes after the plan.
    Undoing u;
    u.place.Put("settings.toml", "s1");
    u.place.Put("themes/a", "a1");
    u.Record();
    u.place.Put("settings.toml", "s2");
    const uint64_t n = u.Record();
    const HistoryIndex index = ReadHistory(u.place.data).index;
    const HistoryLook look = LookAtConfigFolder(u.place.config);
    UndoPlan plan;
    plan = PlanUndo(index, n, UndoKind::kThisChange, u.place.config, look, [](const HistoryVersion&) {
      HistoryText lie;
      lie.status = HistoryText::Status::kOk;
      lie.text = "something else";
      return lie;
    });
    Equal(ShowPlan(plan), "leave settings.toml !names\n  settings.toml is left as it is: the version from then is not kept any more.\n", "undo: bytes that are not the version's are not written");
    Check(unlink((u.place.store + "/objects/" + Hash("s1")).c_str()) == 0, "a version is gone");
    Equal(ShowPlan(u.Plan(n, UndoKind::kThisChange)), "leave settings.toml !names\n  settings.toml is left as it is: this version is not kept any more.\n", "undo: a version that is gone");
    HistoryLook partly = look;
    partly.files.erase("settings.toml");
    partly.files.erase("themes/a");
    partly.unknown = {{"settings.toml", "Permission denied"}, {"themes", "Input/output error"}};
    Equal(ShowPlan(PlanUndo(index, n, UndoKind::kBackToBefore, u.place.config, partly, ReaderOf(u.place))),
          "leave themes/a\n  themes/a could not be looked at, and is left as it is: Input/output error.\n"
          "leave settings.toml !names\n  settings.toml could not be looked at, and is left as it is: Permission denied.\n",
          "undo: what cannot be looked at is left and named");
    // Refused whole.
    Check(Has(ShowPlan(u.Plan(99, UndoKind::kThisChange)), "refused: there is no change 99") && Has(ShowPlan(u.Plan(1, UndoKind::kBackToBefore)), "refused: there is no change 1"), "undo: no such change, and a base");
    Check(Has(ShowPlan(PlanUndo(index, n, UndoKind::kThisChange, u.place.config + "2", look, ReaderOf(u.place))), "another config folder"), "undo: another config folder is refused");
    Check(Has(ShowPlan(PlanUndo(index, n, UndoKind::kThisChange, u.place.config, LookAtConfigFolder(u.place.root + "/none"), ReaderOf(u.place))), "refused: the config folder is not there"), "undo: no folder");
    const Place other;
    other.Put("settings.toml", "o");
    HistoryRecorder elsewhere(u.place.data, other.config);
    elsewhere.Record(HistoryMoment::kStart, Now());
    Check(Has(ShowPlan(PlanUndo(ReadHistory(u.place.data).index, n, UndoKind::kBackToBefore, other.config, LookAtConfigFolder(other.config), ReaderOf(u.place))), "another config folder"), "undo: a change of another folder is refused");
  }
}

// What is there now and is not in the history is never replaced or removed, and is named.
void TestNotRecorded() {
  Undoing u;
  u.place.Put("links.toml", "l1");
  u.place.Put("themes/a", "a1");
  u.place.Put("themes/gone", "g1");
  u.Record();
  u.place.Put("links.toml", "l2");
  u.place.Drop("themes/gone");
  const uint64_t n = u.Record();
  // Between the recording and the look.
  u.place.Put("links.toml", "l3");
  u.place.Put("themes/a", "a2");
  u.place.Put("themes/new", "n");
  u.place.Put("themes/gone", "g3");
  const auto left = [](const std::string& path) { return "leave " + path + "\n  " + path + " has a change that is not in the history yet, and is left as it is.\n"; };
  const UndoPlan plan = u.Plan(n, UndoKind::kBackToBefore);
  Equal(ShowPlan(plan), left("links.toml") + left("themes/a") + left("themes/gone") + left("themes/new"), "not recorded: every one is left");
  Equal(ShowPlan(u.Plan(n, UndoKind::kThisChange)), left("links.toml") + left("themes/gone"), "not recorded: of one change too");
  CarryOut(&u, plan, "not recorded");
  Check(Read(u.place.config + "/links.toml") == "l3" && Read(u.place.config + "/themes/new") == "n", "not recorded: and nothing is touched");
  u.Record();
  Equal(ShowPlan(u.Plan(n, UndoKind::kBackToBefore)), "write links.toml=l1\nwrite themes/a=a1\nwrite themes/gone=g1\nremove themes/new\n", "not recorded: once it is, it can be undone");
}

// ---- What can run something ----

std::string MarkOf(UndoRuns runs) { return runs == UndoRuns::kCode ? "code" : runs == UndoRuns::kNamesProgram ? "names" : "-"; }

// What an undo of a change of `path` from `before` to `after` is marked as, with these other files there.
std::string Mark(const std::string& path, const std::string& before, const std::string& after, const std::map<std::string, std::string>& others = {}) {
  Undoing u;
  for (const auto& [other, text] : others) u.place.Put(other, text);
  u.place.Put(path, before);
  u.Record();
  u.place.Put(path, after);
  const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
  Check(plan.steps.size() == 1 && plan.steps[0].action == UndoAction::kWrite, "marks: one write: " + path);
  return plan.steps.empty() ? "" : MarkOf(plan.steps[0].runs);
}

void TestMarks() {
  // Code by its place, however it is spelled: a disk that ignores case gives SCRIPT.JS to a loader that asks for script.js.
  for (const char* path : {"hooks/theme-changed", "hooks/theme-changed.d/one", "hooks/notes.txt", "scripts/a", "scripts/lib/a.py", "superboosts/mail/script.js", "superboosts/mail/SCRIPT.JS", "superboosts/mail/Script.js", "superboosts/mail/other.mjs",
                           "superboosts/mail/lib/style.css", "superboosts/loose"}) {
    Equal(Mark(path, "1", "2"), "code", std::string("marks: ") + path);
  }
  const std::string boost = "sites = [\"example.com\"]\n";
  Equal(Mark("superboosts/mail/boost.toml", boost, boost + "enabled = false\n"), "names", "marks: a SuperBoost, also without a script");
  Equal(Mark("superboosts/mail/BOOST.TOML", boost, boost + "enabled = false\n", {{"superboosts/mail/SCRIPT.JS", "1"}}), "names", "marks: one with a script, both in capitals");
  Equal(Mark("superboosts/mail/boost.toml", boost, "broken = = "), "names", "marks: a SuperBoost that does not read");
  Equal(Mark("superboosts/mail/style.css", "a { color: red }", "b { color: red }"), "-", "marks: a stylesheet");
  Equal(Mark("superboosts/mail/STYLE.CSS", "a { background: url(https://example.com/a) }", "b { color: red }"), "code", "marks: a stylesheet that loads something, now or then");
  Equal(Mark("superboosts/mail/zap.css", "a { display: none }", "@import 'https://example.com/a.css';"), "code", "marks: likewise zap.css");
  {
    // The script went with the same change.
    Undoing u;
    u.place.Put("superboosts/mail/boost.toml", boost);
    u.place.Put("superboosts/mail/SCRIPT.JS", "1");
    u.Record();
    u.place.Drop("superboosts/mail");
    std::string marks;
    for (const UndoStep& step : u.Plan(u.Record(), UndoKind::kThisChange).steps) marks += step.path + " " + MarkOf(step.runs) + "\n";
    Equal(marks, "superboosts/mail/boost.toml names\nsuperboosts/mail/SCRIPT.JS code\n", "marks: a SuperBoost that comes back with its script");
  }

  // Data files. Each once with what runs nothing, and with everything that may, before and after.
  const std::string plain = R"({"commands":[{"id":"user.docs","title":"D","url":"https://example.com"}]})";
  const std::string runs = R"({"commands":[{"id":"user.docs","title":"D","url":"https://example.com"},{"id":"user.job","title":"J","run":["scripts/a"]}]})";
  struct Row {
    std::string path, harmless, harmless_too;
    std::vector<std::string> may_run;
  };
  const std::vector<Row> rows = {
      {"commands.jsonc", plain, R"({"commands":[]})",
       {runs, R"({"commands":[{"id":"user.a","title":"A","provider":{"run":["scripts/a"]}}]})", R"({"commands":[{"id":"user.a","title":"A","steps":[{"run":["scripts/a"]}]}]})", R"({"commands":[{"id":"user.a","title":"A","open":{"path":"~/a"}}]})",
        R"({"commands":[{"id":"user.a","title":"A","steps":[{"command":"url.email"}]}]})", R"({"commands":[{"id":"no-id","title":"A","run":["scripts/a"]}]})", "{ broken"}},
      {"local/commands.jsonc", plain, R"({"commands":[]})", {runs}},
      {"keybindings.toml", "[all]\n\"Mod+Shift+1\" = \"tab.new\"\n", "[all]\n\"Mod+Shift+1\" = \"user.docs\"\n",
       {"[all]\n\"Mod+Shift+1\" = \"user.job\"\n", "[macos]\n\"Mod+Shift+1\" = \"user.job\"\n", "[linux]\n\"Ctrl+Shift+1\" = \"user.job\"\n", "[windows]\n\"Ctrl+Shift+1\" = \"user.job\"\n", "[all]\n\"Mod+Shift+1\" = \"mode:focus\"\n",
        "[all]\n\"Mod+Shift+1\" = \"user.nobody\"\n", "[all]\n\"Mod+Shift+1\" = \"superboost.toggle_site\"\n", "= broken"}},
      {"menus.toml", "[menu.a]\ntitle = \"A\"\ncommand = \"tab.new\"\n", "[menu.a]\ntitle = \"A\"\ncommand = \"user.docs\"\n", {"[menu.a]\ntitle = \"A\"\ncommand = \"user.job\"\n", "[menu.a]\ntitle = \"A\"\ncommand = \"user.nobody\"\n", "= broken"}},
      {"local/menus.toml", "", "[menu.a]\ntitle = \"A\"\ncommand = \"user.docs\"\n", {"[menu.a]\ntitle = \"A\"\ncommand = \"user.job\"\n"}},
      {"layout.toml", "", "[widget.a]\nhidden = true\n", {"[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n", "[widget.a]\nslot = \"sidebar.top\"\nsource = \"mod:example.tidy/a\"\n", "[panel.a]\nmod = \"example.tidy\"\n", "unknown = 1\n", "= broken"}},
      {"live-folders.toml", "", "# nothing\n", {"[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\nevery = \"30m\"\n", "x = 1\n"}},
      {"downloads.toml", "", "[download.a]\ntype = \"pdf\"\nfolder = \"~/Papers\"\n", {"[download.a]\ntype = \"pdf\"\nopen_with = \"default\"\n", "x = 1\n"}},
      {"local/downloads.toml", "", "# nothing\n", {"[download.a]\ntype = \"pdf\"\nopen_with = \"{path:viewer}\"\n"}},
      {"rules.toml", "", "# nothing\n", {"= broken", "x = 1\n"}},
      {"settings.toml", "[appearance]\ntheme = \"a\"\n", "", {"[scripts]\ncontrol = true\n", "= broken"}},
      {"local/paths.toml", "", "# nothing\n", {"viewer = \"/bin/sh\"\n"}},
      {"modes/focus.toml", "title = \"Focus\"\n", "title = \"F\"\n", {"[widget.a]\nslot = \"sidebar.top\"\nsource = \"mod:example.tidy/a\"\n", "x = 1\n", "= broken"}},
      {"modes/links.toml", "title = \"Focus\"\n", "title = \"F\"\n", {"x = 1\n"}},
      {"pages/m/page.toml", "title = \"M\"\n", "title = \"N\"\n", {"[[section]]\nkind = \"script\"\nid = \"a\"\nrun = \"a\"\nevery = \"60s\"\n", "[[section]]\nkind = \"mod\"\nid = \"a\"\nmod = \"example.tidy\"\n", "x = 1\n", "= broken"}},
      {"pages/m/PAGE.toml", "title = \"M\"\n", "title = \"N\"\n", {"x = 1\n"}},
      {"links.toml", "a", "b", {}},
      {"themes/a/crescent.toml", "a", "b", {}},
  };
  for (const Row& row : rows) {
    const std::map<std::string, std::string> others = {{row.path == "commands.jsonc" ? "local/commands.jsonc" : "commands.jsonc", row.path.ends_with(".jsonc") ? R"({"commands":[]})" : runs}};
    Equal(Mark(row.path, row.harmless, row.harmless_too, others), "-", "marks: nothing runs: " + row.path);
    for (const std::string& text : row.may_run) {
      Equal(Mark(row.path, text, row.harmless, others), "names", "marks: " + row.path + " comes to: " + text);
      Equal(Mark(row.path, row.harmless, text, others), "names", "marks: " + row.path + " comes from: " + text);
    }
  }
  Equal(Mark("commands.jsonc", R"({"commands":[]})", R"({"commands":[{"id":"no-id","title":"A","run":["scripts/a"]}]})"), "names", "marks: an entry that is refused may be meant to run");
  Equal(Mark("themed/kitty.conf", "a", "b"), "names", "marks: another program's config");
  // The meaning of a name changes with the same undo; and a commands file that does not read says nothing of any name.
  const std::string key = "[all]\n\"Mod+Shift+1\" = \"user.docs\"\n";
  Equal(Mark("keybindings.toml", "", key, {{"commands.jsonc", plain}}), "-", "marks: a key for a page");
  Equal(Mark("keybindings.toml", "", key, {{"commands.jsonc", "{ broken"}}), "names", "marks: a key for a name of which nothing is known");
  Equal(Mark("keybindings.toml", "", key, {{"commands.jsonc", R"({"commands":[{"id":"user.docs","title":"D","url":"https://example.com"},{"id":"user.docs","title":"D","run":["scripts/a"]}]})"}}), "names", "marks: a key for a name of which a part is refused");
  Equal(Mark("keybindings.toml", "", key, {{"commands.jsonc", plain}, {"local/commands.jsonc", R"({"commands":[{"id":"user.docs","title":"D","run":["scripts/a"]}]})"}}), "names", "marks: a key for a name that means two things");
  Undoing u;
  u.place.Put("commands.jsonc", R"({"commands":[{"id":"user.docs","title":"D","run":["scripts/a"]}]})");
  u.place.Put("keybindings.toml", key);
  u.Record();
  u.place.Put("commands.jsonc", plain);
  u.place.Put("keybindings.toml", key + "# more\n");
  std::string marks;
  for (const UndoStep& step : u.Plan(u.Record(), UndoKind::kThisChange).steps) marks += step.path + " " + MarkOf(step.runs) + "\n";
  Equal(marks, "commands.jsonc names\nkeybindings.toml names\n", "marks: a name that would mean a program again");
}

// ---- Spellings ----

void TestSpellings() {
  // A look as a disk gives it that tells spellings apart (the disk of this test may not).
  const std::string a = Hash("a"), b = Hash("b");
  std::vector<HistoryLine> lines(3);
  lines[0].n = 1;
  lines[0].base = true;
  lines[0].folder = "/c";
  lines[0].files = {{"themes/Name", HistoryVersion(), HistoryVersion::Kept(a)}, {"themes/Dir/x", HistoryVersion(), HistoryVersion::Kept(a)}, {"themes/z", HistoryVersion(), HistoryVersion::Kept(a)}};
  lines[1].n = 2;
  lines[1].files = {{"themes/Dir/x", HistoryVersion::Kept(a), HistoryVersion()}, {"themes/Name", HistoryVersion::Kept(a), HistoryVersion()}, {"themes/z", HistoryVersion::Kept(a), HistoryVersion::Kept(b)}};
  lines[2].n = 3;
  HistoryLook look;
  look.folder = HistoryLook::Folder::kThere;
  look.files["themes/z"] = HistoryVersion::Kept(b);
  for (const char* path : {"themes/NAME", "themes/name", "themes/nAme", "themes/dir/y", "themes/DIR/y", "themes/other"}) {
    lines[2].files.push_back({path, HistoryVersion(), HistoryVersion::Kept(b)});
    look.files[path] = HistoryVersion::Kept(b);
  }
  const UndoPlan plan = PlanUndo(HistoryIndex(lines), 2, UndoKind::kBackToBefore, "/c", look, [](const HistoryVersion&) {
    HistoryText text;
    text.status = HistoryText::Status::kOk;
    text.text = "a";
    return text;
  });
  std::string shown;
  for (const UndoStep& step : plan.steps) shown += (step.action == UndoAction::kWrite ? "write " : step.action == UndoAction::kRemove ? "remove " : step.why == UndoWhy::kOtherCase ? "case " : "leave ") + step.path + "\n";
  Equal(shown, "case themes/DIR/y\ncase themes/Dir/x\ncase themes/NAME\ncase themes/Name\ncase themes/dir/y\ncase themes/nAme\ncase themes/name\nremove themes/other\nwrite themes/z\n",
        "spellings: every one of a group stays, of a file and of a folder");
}

// ---- Carrying out ----

std::string CopyOf(const std::string& path, const std::string& place = "replaced") {
  return "config-backups/" + place + "/" + path + "/" + TimeInNames() + "/" + path.substr(path.find_last_of('/') + 1);
}

struct Carried {
  Carried() {
    u.place.Put("links.toml", "l1");
    u.place.Put("themes/deep/er/gone", "g1");
    u.place.Put("scripts/a", "a1");
    u.Record();
    u.place.Put("links.toml", "l2");
    Check(chmod((u.place.config + "/links.toml").c_str(), 0640) == 0, "a mode");
    u.place.Drop("themes");
    u.place.Put("hooks/new", "n2");
    u.place.Put("scripts/a", "a2");
    plan = u.Plan(u.Record(), UndoKind::kThisChange);
    fs::OpenResult opened = fs::OpenResult::kFailed;
    root = fs::Folder::Open(u.place.config, &opened);
    std::string why;
    backups = OpenConfigBackups(root, &why);
    Check(backups.ok() && plan.steps.size() == 4, "carry: the plan is there: " + why);
  }
  std::vector<UndoDone> Go(UndoBy by = UndoBy::kPerson) const { return CarryOutUndo(root, plan, backups, by, NowMs()); }
  std::string At(const std::string& path) const { return u.place.config + "/" + path; }
  Undoing u;
  UndoPlan plan;
  fs::Folder root, backups;
};

std::string ShowDone(const std::vector<UndoDone>& all) {
  std::string out;
  for (const UndoDone& done : all) {
    out += std::string(done.what == UndoDone::What::kWritten ? "written " : done.what == UndoDone::What::kRemoved ? "removed " : "left ") + done.path + "\n";
    if (!done.sentence.empty()) out += "  " + done.sentence + "\n";
    if (!done.kept_as.empty()) out += "  kept " + done.kept_as + "\n";
    if (!done.set_aside.empty()) out += "  aside " + done.set_aside + "\n";
  }
  return out;
}

void TestCarryOut() {
  {
    const Carried c;
    const int editor = open(c.At("links.toml").c_str(), O_WRONLY | O_APPEND);  // an editor that has it open
    fs::Identity was, kept;
    Check(editor >= 0 && fs::IdentityOf(c.At("links.toml"), &was), "carry: open");
    Equal(ShowDone(c.Go()),
          "written links.toml\n  kept " + CopyOf("links.toml") + "\nwritten themes/deep/er/gone\nremoved hooks/new\n  kept " + CopyOf("hooks/new") + "\nwritten scripts/a\n  kept " + CopyOf("scripts/a") + "\n", "carry: each step");
    Check(Read(c.At("links.toml")) == "l1" && Read(c.At("themes/deep/er/gone")) == "g1" && !There(c.At("hooks/new")) && Read(c.At("scripts/a")) == "a1", "carry: the files");
    Check(ModeOf(c.At("links.toml")) == 0640 && ModeOf(c.At("themes/deep/er/gone")) == 0644 && ModeOf(c.At("themes/deep")) == 0755 && ModeOf(c.At("config-backups/replaced")) == 0700, "carry: the modes");
    Check(fs::IdentityOf(c.At(CopyOf("links.toml")), &kept) && kept == was, "carry: the very file is kept");
    Check(write(editor, "+late", 5) == 5 && close(editor) == 0 && Read(c.At("links.toml")) == "l1" && Read(c.At(CopyOf("links.toml"))) == "l2+late", "carry: what the editor writes later goes into the copy, and is not lost");
    // Once more: nothing is as the plan saw it.
    const std::map<std::string, std::string> before = Tree(c.u.place.config);
    for (const UndoDone& done : c.Go()) Check(done.what == UndoDone::What::kLeft && !done.sentence.empty() && done.kept_as.empty(), "carry: a plan is good for once: " + done.path);
    std::map<std::string, std::string> after = Tree(c.u.place.config);
    std::erase_if(after, [&](const auto& file) { return file.first.starts_with("config-backups/") && !before.contains(file.first) && file.first.ends_with("/"); });
    Check(after == before, "carry: and changes nothing then");
  }
  {
    // The CLI leaves code, and removes nothing.
    const Carried c;
    Equal(ShowDone(c.Go(UndoBy::kCommandLine)),
          "written links.toml\n  kept " + CopyOf("links.toml") + "\nwritten themes/deep/er/gone\nleft hooks/new\n  hooks/new is code, which is put back in Settings only. It is left as it is.\n"
          "left scripts/a\n  scripts/a is code, which is put back in Settings only. It is left as it is.\n",
          "carry: the command line");
    Check(Read(c.At("hooks/new")) == "n2" && Read(c.At("scripts/a")) == "a2", "carry: they are as they were");
    Undoing u;
    u.Record();
    u.place.Put("themes/new", "n");
    const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder root = fs::Folder::Open(u.place.config, &opened);
    std::string why;
    const fs::Folder backups = OpenConfigBackups(root, &why);
    Equal(ShowDone(CarryOutUndo(root, plan, backups, UndoBy::kCommandLine, NowMs())), "left themes/new\n  themes/new is left as it is. There was no such file then: delete it yourself.\n", "carry: the command line removes nothing");
  }
  {
    // Another folder than the one that was looked at, no folder for copies, a plan that nobody made.
    const Carried c;
    const Place other;
    other.Put("links.toml", "l2");
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder root = fs::Folder::Open(other.config, &opened);
    for (const UndoDone& done : CarryOutUndo(root, c.plan, c.backups, UndoBy::kPerson, NowMs())) Check(done.what == UndoDone::What::kLeft && Has(done.sentence, "not the one that was looked at"), "carry: another folder: " + done.sentence);
    Check(Read(other.config + "/links.toml") == "l2", "carry: nothing is written there");
    for (const UndoDone& done : CarryOutUndo(c.root, c.plan, fs::Folder(), UndoBy::kPerson, NowMs())) Check(done.what == UndoDone::What::kLeft, "carry: no folder for copies: " + done.sentence);
    UndoPlan made;
    made.ok = true;
    made.identity = c.root.Id();
    UndoStep step = c.plan.steps[0];
    for (const char* path : {"../out", "notes.txt", "/tmp/x", "hooks/../../x", "config-backups/x"}) {
      step.path = path;
      made.steps.push_back(step);
    }
    step = c.plan.steps[0];
    step.text = "another text";
    made.steps.push_back(step);
    for (const UndoDone& done : CarryOutUndo(c.root, made, c.backups, UndoBy::kPerson, NowMs())) Check(done.what == UndoDone::What::kLeft && Has(done.sentence, "does not say clearly"), "carry: a step that no plan has: " + done.path);
    Check(Read(c.At("links.toml")) == "l2" && !There(c.u.place.root + "/out"), "carry: nothing is written");
  }
  {
    // config-backups that leads elsewhere, itself and below.
    const Place away;
    for (const char* at : {"config-backups", "config-backups/replaced", "config-backups/replaced/links.toml"}) {
      const Carried c;
      c.u.place.Drop(at);
      if (std::string(at) != "config-backups") MakeDirs(c.At(std::string(at).substr(0, std::string(at).find_last_of('/'))));
      Check(symlink(away.config.c_str(), c.At(at).c_str()) == 0, "a link");
      std::string why;
      const fs::Folder backups = OpenConfigBackups(c.root, &why);
      const std::vector<UndoDone> done = CarryOutUndo(c.root, c.plan, backups, UndoBy::kPerson, NowMs());
      Check(done[0].what == UndoDone::What::kLeft && Read(c.At("links.toml")) == "l2" && fs::ListEntries(away.config).names.empty(), std::string("carry: a link in the place of ") + at + ": " + done[0].sentence + why);
    }
  }
  {
    // config-backups is not the folder any more that was opened: moved away, with nothing, another one or a link to itself in its place.
    for (const std::string how : {"gone", "another", "a link"}) {
      const Carried c;
      const std::string moved = c.u.place.root + "/moved";
      Check(rename(c.At("config-backups").c_str(), moved.c_str()) == 0, "moved");
      if (how == "another") MakeDirs(c.At("config-backups"));
      if (how == "a link") Check(symlink(moved.c_str(), c.At("config-backups").c_str()) == 0, "a link");
      const std::map<std::string, std::string> before = Tree(c.u.place.root);
      for (const UndoDone& done : c.Go()) Check(done.what == UndoDone::What::kLeft && Has(done.sentence, "config-backups is not the folder that was opened"), "carry: config-backups, " + how + ": " + done.sentence);
      Check(Tree(c.u.place.root) == before, "carry: nothing is changed anywhere: " + how);
    }
  }
  {
    // A read-only file, a folder and a link in the place of the file, a file that went.
    for (const char* what : {"read-only", "folder", "link", "gone", "edited"}) {
      const Carried c;
      const std::string how = what, at = c.At("links.toml"), to = c.u.place.root + "/elsewhere";
      Write(to, "l2");  // the very bytes that the plan saw
      if (how == "read-only") chmod(at.c_str(), 0440);
      if (how != "read-only") unlink(at.c_str());
      if (how == "folder") MakeDirs(at);
      if (how == "link") Check(symlink(to.c_str(), at.c_str()) == 0, "a link");
      if (how == "edited") Write(at, "mine");
      const std::map<std::string, std::string> before = Tree(at);
      const std::vector<UndoDone> done = c.Go();
      Check(done[0].what == UndoDone::What::kLeft && Has(done[0].sentence, "links.toml is left as it is: "), "carry: " + how + ": " + done[0].sentence);
      Check(Read(to) == "l2" && (how != "read-only" || (Read(at) == "l2" && ModeOf(at) == 0440)) && (how != "gone" || !There(at)) && (how != "edited" || Read(at) == "mine") && (how != "link" || fs::KindOf(at) == fs::PathKind::kLink),
            "carry: nothing is written: " + how);
      Check(done[1].what == UndoDone::What::kWritten && done[3].what == UndoDone::What::kWritten, "carry: the others are done: " + how);
    }
  }
}

// Something happens at call `at` of the file layer: `act` is given each number until there are no more calls. `check` looks at the result.
void AtEveryCall(const std::string& name, const std::function<void(const Carried&)>& act, const std::function<void(const Carried&, const std::vector<UndoDone>&, const std::string&)>& check) {
  int at = 1;
  for (; at < 2000; ++at) {
    const Carried c;
    int calls = 0;
    std::string where;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (++calls == at) {
        where = op + " " + path;
        const fs::ScopedFaults quick(&g_quick);
        act(c);
      }
      return Quick(op);
    };
    std::vector<UndoDone> done;
    {
      const fs::ScopedFaults faults(&hook);
      done = c.Go();
    }
    if (calls < at) break;
    check(c, done, name + ", at call " + std::to_string(at) + " (" + where + ")");
  }
  Check(at > 60 && at < 2000, name + ": at many calls: " + std::to_string(at));
}

// Every text that is a file below the config folder.
std::set<std::string> AllTexts(const Carried& c) {
  std::set<std::string> texts;
  for (const auto& [path, text] : Tree(c.u.place.config)) texts.insert(text);
  return texts;
}

void TestRaces() {
  // A save, at any moment: over the file, or by a rename as most editors do. Whatever the undo did, the save is somewhere, and has the name if it was the last to take it.
  for (const bool by_rename : {false, true}) {
    for (const char* path : {"links.toml", "hooks/new", "themes/deep/er/gone"}) {
      const std::string file = path;
      AtEveryCall(std::string("a save of ") + path + (by_rename ? " by a rename" : ""),
                  [&](const Carried& c) {
                    if (!There(c.At(file).substr(0, c.At(file).find_last_of('/')))) return;
                    // Whether the undo had not come to the file yet: then the save keeps the name, whatever comes after.
                    const UndoStep& step = *std::ranges::find_if(c.plan.steps, [&](const UndoStep& one) { return one.path == file; });
                    if (step.now.kind == HistoryVersion::Kind::kAbsent ? !There(c.At(file)) : There(c.At(file)) && Hash(Read(c.At(file))) == step.now.id) Write(c.u.place.root + "/before", "");
                    if (by_rename) {
                      Write(c.u.place.root + "/saved", "mine");
                      rename((c.u.place.root + "/saved").c_str(), c.At(file).c_str());
                    } else {
                      Write(c.At(file), "mine");
                    }
                    Write(c.u.place.root + "/did", "");
                  },
                  [&](const Carried& c, const std::vector<UndoDone>& done, const std::string& what) {
                    if (!There(c.u.place.root + "/did")) return;
                    const auto step = std::ranges::find_if(done, [&](const UndoDone& one) { return one.path == file; });
                    Check(AllTexts(c).contains("mine"), what + ": the save is there: " + ShowDone(done));
                    if (There(c.u.place.root + "/before")) Check(Read(c.At(file)) == "mine" && step->what == UndoDone::What::kLeft, what + ": the save came before, so it stays: " + ShowDone(done));
                    const UndoStep& planned = *std::ranges::find_if(c.plan.steps, [&](const UndoStep& one) { return one.path == file; });
                    if (!step->kept_as.empty()) Check(Hash(Read(c.At(step->kept_as))) == planned.now.id, what + ": what is kept is what the plan saw");
                    if (step->what == UndoDone::What::kLeft) Check(Read(c.At(file)) == "mine", what + ": it was left, so the save has the name: " + step->sentence);
                    if (!step->set_aside.empty()) Check(There(c.At(step->set_aside)), what + ": what is set aside is where it says: " + step->set_aside);
                    if (!step->kept_as.empty()) Check(There(c.At(step->kept_as)), what + ": what is kept is where it says");
                    for (const UndoDone& other : done) Check(other.path == file || other.what != UndoDone::What::kLeft, what + ": the others are done: " + other.sentence);
                  });
    }
  }
  // Two saves: one just before the file is exchanged or moved, and one more just before it is put back. The later one keeps the name, and the other one is said to be aside.
  for (const char* path : {"links.toml", "hooks/new"}) {
    const std::string file = path;
    const Carried c;
    int saves = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      const bool ours = (op == "exchange" || op == "rename") && (at == c.At(file) || Has(at, "/" + file + "/"));
      if (ours && saves < 2 && (saves == 1 || Hash(Read(c.At(file))) == c.plan.steps[file == "links.toml" ? 0 : 2].now.id)) {
        Write(c.u.place.root + "/saved", "save " + std::to_string(++saves));
        rename((c.u.place.root + "/saved").c_str(), c.At(file).c_str());
      }
      return Quick(op);
    };
    std::vector<UndoDone> done;
    {
      const fs::ScopedFaults faults(&hook);
      done = c.Go();
    }
    const UndoDone& one = done[file == "links.toml" ? 0 : 2];
    Check(saves == 2 && one.what == UndoDone::What::kLeft && Read(c.At(file)) == "save 2", "two saves: the later one has the name: " + ShowDone(done));
    Check(one.set_aside == CopyOf(file, "saves") && Read(c.At(one.set_aside)) == "save 1", "two saves: and the other one is aside: " + ShowDone(done));
    Check(!There(c.At(CopyOf(file))), "two saves: it is no copy that may go one day");
  }
  // A save just before the exchange, and a program that opens the file while the older version has the name. The save goes back, and what that program writes later is not lost.
  for (const bool failed : {false, true}) {
    const Carried c;
    int exchanges = 0, editor = -1;
    const std::string copy = c.At(CopyOf("links.toml"));
    const fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op == "exchange" && Has(at, "/links.toml/")) {
        ++exchanges;
        if (exchanges == 1 && !failed) Write(c.At("links.toml"), "mine");
        if (exchanges == 2) editor = open(c.At("links.toml").c_str(), O_WRONLY | O_APPEND);
      }
      return failed && op == "fsync" && at == copy.substr(0, copy.find_last_of('/')) && exchanges == 1 ? EIO : Quick(op);  // the other way to take it back: no copy for certain
    };
    UndoDone done;
    {
      const fs::ScopedFaults faults(&hook);
      done = c.Go()[0];
    }
    Check(exchanges == 2 && editor >= 0 && write(editor, "+late", 5) == 5 && close(editor) == 0, "withdrawn: a program had it open");
    Check(done.what == UndoDone::What::kLeft && Read(c.At("links.toml")) == (failed ? "l2" : "mine") && done.set_aside == CopyOf("links.toml", "saves") && Read(c.At(done.set_aside)) == "l1+late" && Has(done.sentence, "is kept beside"),
          "withdrawn: what it saved is there: " + ShowDone({done}));
  }
  // The folder of a file is moved away while the new text is written, and another one is in its place.
  for (const char* folder : {"scripts", "hooks", "themes"}) {
    const Carried c;
    MakeDirs(c.At(folder));
    const std::string moved = c.u.place.root + "/moved";
    std::map<std::string, std::string> before;
    const size_t which = folder == std::string("scripts") ? 3 : folder == std::string("hooks") ? 2 : 1;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      const bool begun = folder == std::string("hooks") ? op == "mkdir" && at.starts_with(c.At("config-backups/replaced/hooks/new/")) : op == "write" && Has(at, ".crescent-tmp-") && Has(at, folder == std::string("themes") ? "config-backups/." : "/scripts/a/");
      if (begun && before.empty()) {
        Check(rename(c.At(folder).c_str(), moved.c_str()) == 0, "moved");
        before = Tree(moved);
        MakeDirs(c.At(folder));
      }
      return Quick(op);
    };
    std::vector<UndoDone> done;
    {
      const fs::ScopedFaults faults(&hook);
      done = c.Go();
    }
    std::map<std::string, std::string> after = Tree(moved);
    if (folder == std::string("themes")) std::erase_if(after, [](const auto& file) { return file.first.ends_with("/"); });
    if (folder == std::string("themes")) before.clear();
    Check(There(moved) && done[which].what == UndoDone::What::kLeft && Has(done[which].sentence, "was moved at the last moment") && after == before && fs::ListEntries(c.At(folder)).names.empty(),
          std::string("a moved folder: nothing is written or taken there: ") + folder + ": " + ShowDone(done));
  }
  // A folder on the way becomes a link to another one that has the same file, or is moved away.
  for (const char* folder : {"scripts", "hooks", "themes"}) {
    AtEveryCall(std::string("a link in the place of ") + folder,
                [&](const Carried& c) {
                  const std::string away = c.u.place.root + "/away";
                  Write(away + "/a", "a2");
                  Write(away + "/new", "n2");
                  MakeDirs(away + "/deep/er");
                  if (There(c.At(folder))) rename(c.At(folder).c_str(), (c.u.place.root + "/was").c_str());
                  Check(symlink(away.c_str(), c.At(folder).c_str()) == 0, "a link");
                },
                [&](const Carried& c, const std::vector<UndoDone>&, const std::string& what) {
                  const std::string away = c.u.place.root + "/away";
                  Check(Read(away + "/a") == "a2" && Read(away + "/new") == "n2" && fs::ListEntries(away + "/deep/er").names.empty(), what + ": nothing is written through it");
                });
  }
}

// What a command id does is said in another file. When that one is another than the plan saw, nothing is done: a key that was shown as one for a page could start a program.
void TestJudgedBy() {
  const std::string page = R"({"commands":[{"id":"user.docs","title":"D","url":"https://example.com"}]})";
  const std::string runs = R"({"commands":[{"id":"user.docs","title":"D","run":["scripts/a"]}]})";
  const std::string key = "[all]\n\"mod+alt+shift+d\" = \"user.docs\"\n";
  struct Row {
    std::string file, was, is;  // empty: no such file
  };
  for (const Row& row : std::vector<Row>{{"commands.jsonc", page, runs}, {"local/commands.jsonc", page, runs}, {"commands.jsonc", page, ""}, {"local/commands.jsonc", "", runs}, {"commands.jsonc", "", runs}, {"commands.jsonc", page, "link"}}) {
    const std::string what = "judged by: " + row.file + (row.was.empty() ? " that is new" : row.is.empty() ? " that is gone" : row.is == "link" ? " that is a link" : " that is another");
    for (const bool changed : {false, true}) {
      Undoing u;
      if (!row.was.empty()) u.place.Put(row.file, row.was);
      u.place.Put("keybindings.toml", key);
      u.place.Put("rules.toml", "# one\n");
      u.Record();
      u.place.Put("keybindings.toml", "# none\n");
      u.place.Put("rules.toml", "# two\n");
      const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
      Check(plan.steps.size() == 2 && (row.was.empty() || plan.steps[0].runs == UndoRuns::kNothing), what + ": the plan");
      if (changed && row.is.empty()) u.place.Drop(row.file);
      if (changed && row.is == "link") {
        u.place.Drop(row.file);
        Write(u.place.root + "/away.jsonc", page);
        Check(symlink((u.place.root + "/away.jsonc").c_str(), (u.place.config + "/" + row.file).c_str()) == 0, "a link");
      } else if (changed && !row.is.empty()) {
        u.place.Put(row.file, row.is);
      }
      const std::vector<UndoDone> done = CarryOut(&u, plan, what, changed ? 2 : 0);
      if (changed) {
        Check(fs::ListEntries(u.place.config + "/config-backups").names.empty(), what + ": not even a place for copies is made");
        for (const UndoDone& one : done) Check(Has(one.sentence, row.file + ", which says what a command does, was changed since this undo was shown"), what + ": " + one.sentence);
      }
      Check(Read(u.place.config + "/keybindings.toml") == (changed ? "# none\n" : key) && Read(u.place.config + "/rules.toml") == (changed ? "# two\n" : "# one\n"), what + (changed ? ": nothing is written" : ": as it was, it goes"));
    }
  }
  // One that cannot be read, or that is not kept: every id was taken for one that runs something, and the undo goes as long as that is so. Once it can be read it is another state, whatever it says.
  struct Unread {
    std::string what, text;
    unsigned mode;
  };
  for (const Unread& row : std::vector<Unread>{{"that cannot be read", page, 0}, {"that is too large", page + std::string(kMaxHistoryFileBytes, ' '), 0644}}) {
    if (row.mode == 0 && geteuid() == 0) continue;
    for (const char* file : {"commands.jsonc", "local/commands.jsonc"}) {
      for (const bool changed : {false, true}) {
        const std::string what = std::string("judged by: ") + file + " " + row.what;
        Undoing u;
        u.place.Put(file, row.text);
        u.place.Put("rules.toml", "# one\n");
        Check(chmod((u.place.config + "/" + file).c_str(), row.mode) == 0, what + ": mode");
        u.Record();
        u.place.Put("rules.toml", "# two\n");
        const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
        Check(plan.judged_by.size() == 2 && plan.judged_by.at(file) == (row.mode == 0 ? std::nullopt : std::optional<HistoryVersion>(HistoryVersion::Held(HistoryHeld::kSize))), what + ": the plan says so");
        if (changed) {
          Check(chmod((u.place.config + "/" + file).c_str(), 0644) == 0, what + ": it can be read");
          u.place.Put(file, page);
        }
        const std::vector<UndoDone> done = CarryOut(&u, plan, what, changed ? 1 : 0);
        Check(!changed || Has(done.at(0).sentence, std::string(file) + ", which says what a command does, was changed"), what + ": and later it can");
        Check(Read(u.place.config + "/rules.toml") == (changed ? "# two\n" : "# one\n"), what + (changed ? ": nothing is written" : ": it does not stop an undo"));
      }
    }
  }
  // A link in the place of local/: held with everything in it, before and after.
  {
    Undoing u;
    MakeDirs(u.place.root + "/away");
    Check(symlink((u.place.root + "/away").c_str(), (u.place.config + "/local").c_str()) == 0, "a link");
    u.place.Put("rules.toml", "# one\n");
    u.Record();
    u.place.Put("rules.toml", "# two\n");
    const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
    Check(plan.judged_by.at("local/commands.jsonc") == HistoryVersion::Held(HistoryHeld::kLink), "judged by: local/ is a link");
    CarryOut(&u, plan, "judged by: local/ is a link", 0);
  }
  // At the last moment, when the new file is written beside and the place for the old one is made: a file that goes back, one that comes back and one that goes.
  for (const auto& [was, is, op] : std::vector<std::array<std::string, 3>>{{"# one\n", "# two\n", "write"}, {"# one\n", "", "write"}, {"", "# two\n", "mkdir"}}) {
    Undoing u;
    u.place.Put("commands.jsonc", page);
    if (!was.empty()) u.place.Put("rules.toml", was);
    u.Record();
    if (is.empty()) {
      u.place.Drop("rules.toml");
    } else {
      u.place.Put("rules.toml", is);
    }
    const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder root = fs::Folder::Open(u.place.config, &opened);
    std::string why;
    const fs::Folder backups = OpenConfigBackups(root, &why);
    bool put = false;
    const fs::FaultHook hook = [&, at = op](const std::string& call, const std::string&) {
      if (call == at && !put) {
        put = true;
        u.place.Put("commands.jsonc", runs);
      }
      return Quick(call);
    };
    const fs::ScopedFaults faults(&hook);
    const std::vector<UndoDone> done = CarryOutUndo(root, plan, backups, UndoBy::kPerson, NowMs());
    Check(put && done.size() == 1 && done[0].what == UndoDone::What::kLeft && Has(done[0].sentence, "rules.toml is left as it is: commands.jsonc, which says what a command does, was changed"),
          "judged by: at the last moment: " + (done.empty() ? "" : done[0].sentence));
    Check(is.empty() ? !There(u.place.config + "/rules.toml") : Read(u.place.config + "/rules.toml") == is, "judged by: at the last moment nothing is written");
  }
  // The undo itself makes the file another one: that is what the plan said. And one that changes between two steps stops the rest.
  for (const bool between : {false, true}) {
    Undoing u;
    u.place.Put("commands.jsonc", runs);
    u.place.Put("keybindings.toml", key);
    u.Record();
    u.place.Put("commands.jsonc", page);
    u.place.Put("keybindings.toml", key + "# more\n");
    const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
    Check(plan.steps.size() == 2 && plan.steps[0].path == "commands.jsonc" && plan.steps[1].path == "keybindings.toml", "judged by: the commands go first here");
    bool put = false;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (between && op == "exchange" && !put) {
        put = true;
        u.place.Put("local/commands.jsonc", runs);
      }
      return Quick(op);
    };
    const fs::ScopedFaults faults(&hook);
    CarryOut(&u, plan, "judged by: the undo's own change", between ? 1 : 0);
    Check(put == between && Read(u.place.config + "/commands.jsonc") == runs && Read(u.place.config + "/keybindings.toml") == (between ? key + "# more\n" : key), std::string("judged by: ") + (between ? "a change between two steps" : "its own change"));
  }
}

void TestFailures() {
  // Each call fails, and then every one from there on that changes something. No text is lost, and each answer is true.
  for (const int error : {EIO, ENOSPC, ENOTSUP}) {
    bool ended = false;
    for (int at = 1; at < 2000 && !ended; ++at) {
      const Carried c;
      int calls = 0;
      std::string where;
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        calls += error == EIO || Changes(op) ? 1 : 0;
        if (error == EIO ? calls == at : Changes(op) && calls >= at) {
          if (where.empty()) where = op + " " + path;
          return error;
        }
        return Quick(op);
      };
      std::vector<UndoDone> done;
      {
        const fs::ScopedFaults faults(&hook);
        done = c.Go();
      }
      ended = calls < at;
      const std::string what = "a failure (" + std::to_string(error) + ") at call " + std::to_string(at) + " (" + where + ")";
      const std::set<std::string> texts = AllTexts(c);
      for (const char* text : {"l2", "n2", "a2"}) Check(texts.contains(text), what + ": what was there is there: " + text);
      for (size_t i = 0; i < done.size(); ++i) {
        const UndoStep& step = c.plan.steps[i];
        const std::string file = c.At(step.path);
        if (done[i].what == UndoDone::What::kWritten) Check(Read(file) == step.text, what + ": written: " + step.path);
        if (done[i].what == UndoDone::What::kRemoved) Check(!There(file), what + ": removed: " + step.path);
        if (done[i].what == UndoDone::What::kLeft) Check(step.now.kind == HistoryVersion::Kind::kAbsent ? !There(file) : Hash(Read(file)) == step.now.id, what + ": left as it was: " + step.path + ": " + done[i].sentence);
        if (done[i].what == UndoDone::What::kLeft && step.path.starts_with("themes/") && error == EIO && !where.starts_with("rmdir ")) Check(!There(c.At("themes")), what + ": the folders that were made for it are gone again");
        if (done[i].what != UndoDone::What::kLeft && step.now.kind == HistoryVersion::Kind::kKept) Check(!(done[i].kept_as + done[i].set_aside).empty(), what + ": and it says where the old one is: " + step.path);
      }
    }
    Check(ended, "failures: it ends");
  }
  // The folder of the copy cannot be flushed: then there is no copy for certain, and no change.
  for (const char* op_folder : {"/config-backups/replaced/links.toml", "/config-backups", "copy"}) {
    const Carried c;
    const std::string folder = op_folder == std::string("copy") ? c.At(CopyOf("links.toml")).substr(0, c.At(CopyOf("links.toml")).find_last_of('/')) : c.u.place.config + op_folder;
    for (const int error : {EIO, ENOTSUP}) {
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "fsync" && path == folder ? error : Quick(op); };
      const fs::ScopedFaults faults(&hook);
      const std::vector<UndoDone> done = c.Go();
      Check(done[0].what == UndoDone::What::kLeft && Read(c.At("links.toml")) == "l2" && done[0].kept_as.empty(), std::string("flush: no copy for certain, no change: ") + op_folder + ": " + done[0].sentence);
    }
  }
  {
    // Likewise for a removal: the last flush is of the folder that the file was moved to.
    const Carried c;
    const std::string copy = c.At(CopyOf("hooks/new")), folder = copy.substr(0, copy.find_last_of('/'));
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "fsync" && path == folder ? EIO : Quick(op); };
    const fs::ScopedFaults faults(&hook);
    const std::vector<UndoDone> done = c.Go();
    Check(done[2].what == UndoDone::What::kLeft && Read(c.At("hooks/new")) == "n2" && done[2].kept_as.empty() && !There(copy), "flush: no copy for certain, no removal: " + done[2].sentence);
  }
  {
    const Carried c;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "mkdir" && path == c.At("themes") ? ENOSPC : Quick(op); };
    const fs::ScopedFaults faults(&hook);
    const std::vector<UndoDone> done = c.Go();
    Check(done[1].what == UndoDone::What::kLeft && Has(done[1].sentence, "No space left"), "a folder that cannot be made: " + done[1].sentence);
  }
  // A stop before each call that changes something: every file is as it was or as it was to be, and every old one is somewhere.
  int stops = 0;
  for (int at = 1; at < 2000; ++at) {
    const Carried c;
    const pid_t child = fork();
    if (child == 0) {
      int calls = 0;
      const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
        if (Changes(op) && ++calls == at) _exit(9);
        return Quick(op);
      };
      const fs::ScopedFaults faults(&hook);
      c.Go();
      _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    const std::string what = "undo stopped before change " + std::to_string(at);
    const std::set<std::string> texts = AllTexts(c);
    for (const char* text : {"l2", "n2", "a2"}) Check(texts.contains(text), what + ": what was there is there: " + text);
    const std::string links = Read(c.At("links.toml")), script = Read(c.At("scripts/a"));
    Check((links == "l1" || links == "l2") && (script == "a1" || script == "a2") && (!There(c.At("hooks/new")) || Read(c.At("hooks/new")) == "n2") && (!There(c.At("themes/deep/er/gone")) || Read(c.At("themes/deep/er/gone")) == "g1"),
          what + ": each file is one or the other");
    for (const auto& [path, text] : Tree(c.u.place.config)) Check(path.starts_with("config-backups/") || !Has(path, ".crescent-tmp-"), what + ": nothing of ours is beside the person's files: " + path);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) break;
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 9, "the child was stopped, and did not crash");
    ++stops;
  }
  Check(stops > 20, "undo: it was stopped at many calls: " + std::to_string(stops));
}

// The copies of one file: names that go up, and old ones that go.
void TestCopies() {
  Undoing u;
  u.place.Put("links.toml", "a");
  u.Record();
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder root = fs::Folder::Open(u.place.config, &opened);
  std::string why;
  const fs::Folder backups = OpenConfigBackups(root, &why);
  const std::string copies = u.place.config + "/config-backups/replaced/links.toml";
  Write(copies + "/my notes/links.toml", "mine");
  Write(copies + "/20200101-000000-000/other", "not one of ours");
  const auto undo = [&](int i, int64_t at_ms) {
    u.place.Put("links.toml", "v" + std::to_string(i));
    const UndoPlan plan = u.Plan(u.Record(), UndoKind::kThisChange);
    const std::vector<UndoDone> done = CarryOutUndo(root, plan, backups, UndoBy::kPerson, at_ms);
    u.Record();
    Check(done.size() == 1 && done[0].what == UndoDone::What::kWritten && Read(u.place.config + "/" + done[0].kept_as) == "v" + std::to_string(i), "copies: " + std::to_string(i));
    return done.empty() ? std::string() : done[0].kept_as;
  };
  std::string last;
  for (int i = 0; i < 12; ++i) {
    const std::string next = undo(i, NowMs() - (i % 3) * 1000);  // two in one moment, and a clock that goes back
    Check(last.size() < next.size() || last < next, "copies: each name is after the one before: " + last + " " + next);
    last = next;
  }
  Check(fs::ListEntries(copies).names.size() == 14, "copies: young ones all stay");
  undo(12, NowMs() + 31 * kDay * 1000);
  const std::vector<std::string> names = fs::ListEntries(copies).names;
  Check(names.size() == 12 && !There(u.place.config + "/" + CopyOf("links.toml")) && There(copies + "/my notes/links.toml") && There(copies + "/20200101-000000-000/other"), "copies: of old ones ten stay, and what is not ours: " + std::to_string(names.size()));
  // A copy is as young as the last save into it, by either time that the file has, whatever its name says.
  for (int i = 0; i < 12; ++i) Write(copies + "/20200101-000000-0" + std::to_string(10 + i) + "/links.toml", "late");
  const std::string touched = copies + "/20200101-000000-010/links.toml";
  struct timespec times[2] = {{Now(), 0}, {Now() + 70 * kDay, 0}};
  Check(utimensat(AT_FDCWD, touched.c_str(), times, 0) == 0, "a time");
  // One whose editor puts the old time back: that it was written is in the other time only.
  struct timespec old_times[2] = {{1577836800, 0}, {1577836800, 0}};
  Check(utimensat(AT_FDCWD, (copies + "/20200101-000000-011/links.toml").c_str(), old_times, 0) == 0, "an old time");
  // What a person put beside a copy: a file, and a folder with one.
  const std::string beside = copies + "/20200101-000000-012";
  Write(beside + "/notes.txt", "mine");
  Write(copies + "/20200101-000000-013/more/notes.txt", "mine");
  const auto late = [&] {
    size_t count = 0;
    for (const std::string& name : fs::ListEntries(copies).names) count += name.starts_with("20200101-000000-0") && There(copies + "/" + name + "/links.toml") ? 1 : 0;
    return count;
  };
  undo(20, NowMs() + 1000);
  Check(late() == 12, "copies: old names, saved into today: " + std::to_string(late()));
  for (int i = 0; i < 10; ++i) undo(21 + i, NowMs() + 63 * kDay * 1000);
  Check(late() == 1 && There(touched), "copies: a month later they go, but for the one that was saved into since: " + std::to_string(late()));
  Check(Read(beside + "/notes.txt") == "mine" && !There(beside + "/links.toml") && Read(copies + "/20200101-000000-013/more/notes.txt") == "mine", "copies: only our file goes, and what is beside it stays");
  Check(!There(copies + "/20200101-000000-014"), "copies: a folder with nothing else goes too");
  // What is in saves/ is never removed, however old.
  Write(u.place.config + "/config-backups/saves/links.toml/20200101-000000-000/links.toml", "saved");
  undo(13, NowMs() + 64 * kDay * 1000);
  Check(There(u.place.config + "/config-backups/saves/links.toml/20200101-000000-000/links.toml"), "copies: a save stays");
}

}  // namespace

int main() {
  return RunTests("undo", [] {
    Timed("plan", TestPlan);
    Timed("not recorded", TestNotRecorded);
    Timed("marks", TestMarks);
    Timed("spellings", TestSpellings);
    Timed("carry out", TestCarryOut);
    Timed("races", TestRaces);
    Timed("judged by", TestJudgedBy);
    Timed("failures", TestFailures);
    Timed("copies", TestCopies);
  });
}
