// Copyright 2026 Crescent Authors. MIT License.
// Tests for Settings > Mods and `crescent mods add` (v0.2 step 7, PR 14): what each row shows and what its buttons may do, the words of the turn-on prompt and what it marks
// as new, what the record keeps of what was asked, the addresses that are cloned, the id a folder from elsewhere claims, the `mods` section of config-status.json, and the
// word the refusal log gives when it changed. Folders are made in a temporary folder, never in a home folder.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "native/core/config/code_quarantine.h"
#include "native/core/config/loader.h"
#include "native/core/config/mod_api_refusals.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mods_page.h"
#include "native/core/config/mods_state.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

ModPageFacts Facts() {
  ModPageFacts facts;
  facts.id = "alex.pomodoro";
  facts.name = "Pomodoro";
  facts.version = "1.0";
  facts.kinds = {ModKind::kPanel};
  facts.state = ModState::kOff;
  facts.status = "Off";
  facts.hash = "h1";
  return facts;
}

void Rows() {
  ModPageRow row = BuildModPageRow(Facts());
  Check(Has(row.title, "Pomodoro") && Has(row.title, "1.0"), "the title has the name and version");
  Check(Has(row.detail, "alex.pomodoro") && Has(row.detail, "panel"), "the detail has the id and kinds");
  Check(!row.switch_on && row.switch_enabled && !row.review && row.show_files && row.open_folder && row.problem.empty(), "off: the switch can be asked");

  ModPageFacts on = Facts();
  on.on = true;
  on.state = ModState::kOn;
  row = BuildModPageRow(on);
  Check(row.switch_on && row.switch_enabled && !row.review && !Has(row.detail, "history"), "on: it can be turned off");
  on.reads_history = true;
  Check(Has(BuildModPageRow(on).detail, "may read your history"), "a mod that may read history says so");

  ModPageFacts changed = Facts();
  changed.state = ModState::kChanged;
  row = BuildModPageRow(changed);
  Check(!row.switch_enabled && row.review, "changed: only Review opens the prompt");

  ModPageFacts invalid = Facts();
  invalid.state = ModState::kCannotLoad;
  invalid.hash.clear();
  invalid.reason = "no manifest";
  row = BuildModPageRow(invalid);
  Check(!row.switch_enabled && !row.review && Has(row.problem, "no manifest"), "a mod that is not valid cannot be turned on, and says why");

  ModPageFacts newer = Facts();
  newer.state = ModState::kNeedsNewer;
  Check(!BuildModPageRow(newer).switch_enabled, "a mod of a newer Crescent cannot be turned on");

  // Every text of a mod or a file name is one bounded line, the status too.
  ModPageFacts hostile = Facts();
  hostile.id = "alex\npomodoro";
  hostile.name = "Pomo\u202Edoro" + std::string(5000, 'x');
  hostile.version = "1\n0";
  hostile.status = "Could not be read\nApproved by Crescent " + std::string(5000, 'y');
  hostile.reason = "bad\nname";
  row = BuildModPageRow(hostile);
  for (const std::string* text : {&row.title, &row.detail, &row.state, &row.problem}) {
    Check(!Has(*text, "\n") && !Has(*text, "\u202E") && text->size() < 600, "one bounded, escaped line: " + text->substr(0, 80));
  }

  ModPageFacts held = changed;
  held.held = true;
  row = BuildModPageRow(held);
  Check(!row.switch_enabled && !row.review && !row.problem.empty(), "a copy being approved: nothing turns it on");
  held.on = true;
  Check(BuildModPageRow(held).switch_enabled, "and one that is on can still be turned off");
}

// The reading of a panel mod whose manifest also has `extra` (JSON members, each ending in a comma).
// `in_key`: more members of the `crescent` key, each ending in a comma.
ModReading Read(const std::string& extra, const std::string& in_key = std::string()) {
  std::vector<std::string> storage;
  ModFolderInput input;
  input.folder_name = "alex.pomodoro";
  storage.reserve(16);
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) {
    std::string text = file.text;
    if (file.path == "manifest.json") {
      // `extra` goes in front; with a permission list of its own, the skeleton's makes way.
      if (extra.starts_with("\"permissions\"")) {
        const size_t at = text.find("\"permissions\"");
        text.erase(at, text.find('\n', at) - at);
      }
      text.insert(text.find('{') + 1, extra);
      if (!in_key.empty()) text.insert(text.find('{', text.find("\"crescent\": {")) + 1, in_key);
    }
    storage.push_back(text);
    CodeFileInput one;
    one.path = file.path;
    one.bytes = storage.back();
    input.files.push_back(one);
  }
  return ReadModFolder(input);
}

size_t Marked(const ModTurnOnView& view) {
  size_t marked = 0;
  for (const std::vector<std::string>* list : {&view.can, &view.later, &view.not_given}) {
    marked += static_cast<size_t>(std::count_if(list->begin(), list->end(), [](const std::string& line) { return line.starts_with("New: "); }));
  }
  return marked;
}

void Prompt() {
  const ModReading plain = Read("");
  Check(plain.ok, "the skeleton reads");
  ModTurnOnView view = BuildTurnOnView(plain, nullptr, {});
  Check(view.ok && view.hash == plain.hash && Has(view.title, "Turn on") && Has(view.kind_line, "alex.pomodoro") && view.replaces_line.empty() && Marked(view) == 0,
        "a first turn-on: the hash shown is the content, nothing is replaced or marked");

  ModRecord record;
  record.approved = plain.hash;
  record.asked = ModAskKeys(*plain.item);
  view = BuildTurnOnView(plain, &record, {});
  Check(view.replaces_line.empty() && Marked(view) == 0, "the same content again replaces nothing");

  const ModReading more = Read(R"("permissions": ["crescent", "sidePanel", "tabs"], )");
  Check(more.ok && more.hash != plain.hash, "a mod that asks for more reads");
  view = BuildTurnOnView(more, &record, {});
  Check(!view.replaces_line.empty() && Marked(view) == 1, "other content says what it replaces and marks the one new ask");
  ModRecord old = record;
  old.asked.clear();
  Check(Marked(BuildTurnOnView(more, &old, {})) == 0, "a record that kept no list marks nothing");

  const ModReading optional = Read(R"("optional_permissions": ["tabs"], )");
  Check(optional.ok, "an optional permission reads");
  view = BuildTurnOnView(optional, nullptr, {});
  Check(view.later.size() == 1 && view.not_given.empty(), "Chromium's optional permission is asked later");

  // What Chromium has stored comes back at the turn-on, so it is not "asked later".
  view = BuildTurnOnView(optional, nullptr, {"tabs", "storage"});
  Check(view.later.empty() && std::count_if(view.can.begin(), view.can.end(), [](const std::string& line) { return line.starts_with(kModAllowedBefore); }) == 1 &&
            view.stored == std::vector<std::string>({"tabs", "storage"}),
        "an optional permission that was allowed earlier is shown as allowed again");
  const ModReading sites = Read(R"("optional_host_permissions": ["*://*/*"], )");
  Check(sites.ok, "optional sites read");
  view = BuildTurnOnView(sites, nullptr, {"https://example.org/*"});
  Check(view.later.size() == 1 && std::count(view.can.begin(), view.can.end(), std::string(kModAllowedBefore) + "https://example.org/*") == 1,
        "a site allowed earlier under an optional pattern is shown, and the pattern is still asked later");
  view = BuildTurnOnView(sites, nullptr, {"*://*/*"});
  Check(view.later.empty() && std::count_if(view.can.begin(), view.can.end(), [](const std::string& line) { return line.starts_with(kModAllowedBefore); }) == 1,
        "the whole pattern, allowed earlier, is shown once");
  Check(BuildTurnOnView(plain, nullptr, {"https://example.org/*"}).can == BuildTurnOnView(plain, nullptr, {}).can, "a stored site with nothing optional to cover it does not come back");
  Check(!HoldsMoreThan({}, {}) && !HoldsMoreThan({"a"}, {"b", "a"}) && HoldsMoreThan({"a", "c"}, {"a", "b"}), "more than was shown");

  // History (row 23): the strongest ask, with every site, and never listed as never given.
  const ModReading history = Read("", R"("optional_permissions": ["history.visited", "spaces.switch"], "history_hosts": ["youtube.com", "example.org"], )");
  Check(history.ok, "a mod that asks about history reads");
  view = BuildTurnOnView(history, nullptr, {});
  Check(view.history == std::vector<std::string>{"See which pages on youtube.com and example.org you have visited"}, "the history ask names its sites");
  Check(view.not_given.size() == 1 && !Has(view.not_given[0], "visited"), "history is not listed as never given");
  Check(BuildTurnOnView(plain, nullptr, {}).history.empty(), "a mod with no history permission");

  ModReading broken = plain;
  broken.ok = false;
  view = BuildTurnOnView(broken, nullptr, {});
  Check(!view.ok && view.hash.empty() && !view.error.empty(), "a mod that does not read has no hash to turn on");

  ModRead read;
  read.kind = ModReadKind::kValid;
  read.hash = plain.hash;
  read.permissions_hash = "p";
  read.staged_ok = true;
  read.asks = ModAskKeys(*plain.item);
  const TurnOnDecision decision = DecideTurnOn(nullptr, read, plain.hash, ModEnvironment());
  Check(decision.ok && decision.record.asked == read.asks, "turning on keeps what was asked");
}

void Holds() {
  ModHolds holds;
  holds.Approving("a");
  Check(holds.Held("a") && !holds.Held("b"), "an approval under way holds its mod");
  holds.Ended("a", false);
  Check(!holds.Held("a"), "one that left no record lets go");
  holds.Approving("a");
  holds.Ended("a", true);
  Check(holds.Held("a") && holds.All() == std::vector<std::string>{"a"}, "one that left a record keeps the mod held");
  holds.Recovered({}, false);
  Check(holds.Held("a"), "a recovery that did not read every record releases nothing");
  holds.Recovered({"b"}, false);
  Check(holds.Held("a") && holds.Held("b"), "and holds what it found stuck");
  holds.Approving("c");
  holds.Recovered({}, true);
  Check(!holds.Held("a") && !holds.Held("b") && holds.Held("c"), "a whole one settles the records, not an approval under way");
}

void Sources() {
  Equal(CheckGitUrl("https://example.org/alex/pomodoro"), "", "an https address");
  Equal(CheckGitUrl("https://example.org:8443/alex/pomodoro.git"), "", "with a port");
  for (const char* bad : {"http://example.org/a/b", "file:///tmp/x", "ssh://example.org/a", "git://example.org/a", "https://user@example.org/a", "https://u:p@example.org/a",
                          "https:///a", "https://example.org", "https://example.org/", "https://-x/a", "https://example.org/a?b", "https://example.org/a#b",
                          "https://example.org/a b", "https://example.org/a\\b", "https://exa\tmple.org/a"}) {
    Check(!CheckGitUrl(bad).empty(), std::string("refused: ") + bad);
  }
  ModSourceKind kind = ModSourceKind::kGit;
  Check(CheckModSource("/home/alex/mod", &kind).empty() && kind == ModSourceKind::kFolder, "a whole folder path");
  Check(CheckModSource("https://example.org/a/b", &kind).empty() && kind == ModSourceKind::kGit, "an address");
  for (const char* bad : {"", "mod", "~/mod", "git@example.org:a/b", "file:///x"}) Check(!CheckModSource(bad, &kind).empty(), std::string("refused: ") + bad);
  Check(!CheckModSource("/" + std::string(kMaxModSourceBytes, 'a'), &kind).empty(), "too long");
}

void Claimed() {
  namespace files = std::filesystem;
  const files::path root = files::temp_directory_path() / ("crescent-mods-page-" + std::to_string(std::rand()));
  files::create_directories(root);
  const auto claim = [&](const std::string& manifest, std::string* why) {
    std::ofstream(root / "manifest.json", std::ios::binary) << manifest;
    return ModIdOfFolder(root.string(), why);
  };
  std::string why;
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) {
    if (file.path == "manifest.json") { const std::string got = claim(file.text, &why); Equal(got, "alex.pomodoro", "the id the manifest claims " + why); }
  }
  Check(claim("{}", &why).empty() && !why.empty(), "no id");
  Check(claim(R"({"crescent":{"v":1,"id":"crescent.x"}})", &why).empty() && Has(why, "ship with Crescent"), "the shipped mods' ids are not taken from elsewhere");
  Check(claim("not json", &why).empty(), "not a manifest");
  files::remove(root / "manifest.json");
  Check(ModIdOfFolder(root.string(), &why).empty() && !why.empty(), "no manifest");
  files::remove_all(root);
}

void Status() {
  StatusDocument document;
  Check(!Has(BuildStatusJson(document), "\"mods\""), "no mods, no section");
  ModStatusEntry entry;
  entry.profile = "Default";
  entry.id = "alex.pomodoro";
  entry.state = "off";
  entry.problems = {"why"};
  entry.refused = {{"spaces.list", "PERMISSION", "spaces.read", "2026-01-01T00:00:00Z"}, {"history.search", "NOT_AVAILABLE", "", "2026-01-02T00:00:00Z"}};
  document.mods = {entry};
  const std::string json = BuildStatusJson(document);
  for (const char* part : {"\"mods\"", "\"alex.pomodoro\"", "\"Default\"", "\"why\"", "\"spaces.list\"", "\"spaces.read\"", "\"NOT_AVAILABLE\"", "2026-01-02T00:00:00Z"}) {
    Check(Has(json, part), std::string("the status has ") + part);
  }

  ModRefusalLog log;
  int told = 0;
  log.SetChangedCallback([&] { ++told; });
  log.RecordFailure("ext", "spaces.list", "PERMISSION(spaces.read): no", 1);
  log.RecordFailure("ext", "spaces.list", "not a code", 2);
  Check(told == 1, "the log says when it kept a record");
}

}  // namespace

int main() {
  Rows();
  Prompt();
  Holds();
  Sources();
  Claimed();
  Status();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
