// Copyright 2026 Crescent Authors. MIT License.
// Tests for places.h: local/paths.toml and the path forms.
#include <cstdio>
#include <string>

#include "native/core/config/loader.h"
#include "native/core/config/places.h"

using crescent::config::IsAbsolutePath;
using crescent::config::IsPlaceName;
using crescent::config::IsScriptsPath;
using crescent::config::Os;
using crescent::config::PlaceInputs;
using crescent::config::PlaceReason;
using crescent::config::PlaceReasonName;
using crescent::config::PlaceUse;
using crescent::config::ResolvePaths;
using crescent::config::ResolvePlace;
using crescent::config::ResolvedPlace;
using crescent::config::kInertNoFolder;
using crescent::config::kInertNoPath;
using crescent::config::kInertNoSpace;
using crescent::config::kInertNotRun;
using crescent::config::kKnownFiles;
using crescent::config::kMaxPlaceNameBytes;
using crescent::config::kMaxPlaceWarnings;
using crescent::config::kMaxPlaces;
using crescent::config::kPathsFileName;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

crescent::config::Value ParseOrDie(const std::string& text) {
  crescent::config::ParseResult parsed = crescent::config::Parse(text);
  Check(parsed.ok, "the test file parses: " + parsed.error.message);
  return parsed.ok ? parsed.value : crescent::config::Value();
}

PlaceInputs Home() {
  PlaceInputs inputs;
  inputs.os = Os::kMac;
  inputs.home = "/Users/example";
  inputs.downloads = "/Users/example/Downloads";
  inputs.documents = "/Users/example/Documents";
  inputs.desktop = "/Users/example/Desktop";
  inputs.config_folder = "/Users/example/.config/crescent";
  inputs.paths = {{"finance", "/Volumes/Work/Finance"}, {"notes", "~/Documents/Notes"}};
  return inputs;
}

void Names() {
  Check(IsPlaceName("a") && IsPlaceName("0") && IsPlaceName("finance") && IsPlaceName("work-1") && IsPlaceName("a_b"), "a place name");
  Check(IsPlaceName(std::string(kMaxPlaceNameBytes, 'a')), "32 bytes");
  Check(!IsPlaceName(std::string(kMaxPlaceNameBytes + 1, 'a')), "33 bytes");
  Check(!IsPlaceName("") && !IsPlaceName("Finance") && !IsPlaceName("-a") && !IsPlaceName("_a") && !IsPlaceName("a.b") && !IsPlaceName("a/b"), "refused names");
  CheckEq(std::string(kInertNoSpace), "NO_SPACE", "NO_SPACE stays spelled that way");
  CheckEq(std::string(kInertNoFolder), "NO_FOLDER", "NO_FOLDER stays spelled that way");
  CheckEq(std::string(kInertNoPath), "NO_PATH", "NO_PATH stays spelled that way");
  CheckEq(std::string(kInertNotRun), "NOT_RUN", "NOT_RUN stays spelled that way");
  bool listed = false;
  for (const char* name : kKnownFiles) listed = listed || std::string(name) == kPathsFileName;
  Check(listed && std::string(kPathsFileName) == "local/paths.toml", "kKnownFiles lists local/paths.toml");
}

void Resolve() {
  const PlaceInputs inputs = Home();
  const ResolvedPlace finance = ResolvePlace("{path:finance}", inputs, PlaceUse::kPath);
  Check(finance.ok && finance.path == "/Volumes/Work/Finance" && !finance.local_only && !finance.inert && finance.reason == PlaceReason::kNone, "{path:finance}");
  const ResolvedPlace nested = ResolvePlace("{path:finance}/2026/q1", inputs, PlaceUse::kPath);
  Check(nested.ok && nested.path == "/Volumes/Work/Finance/2026/q1", "a suffix after a place");
  const ResolvedPlace notes = ResolvePlace("{path:notes}", inputs, PlaceUse::kPath);
  Check(notes.ok && notes.path == "/Users/example/Documents/Notes" && !notes.local_only, "a place whose value is ~/");
  const ResolvedPlace missing = ResolvePlace("{path:missing}", inputs, PlaceUse::kPath);
  Check(!missing.ok && missing.inert && missing.inert_code == kInertNoPath && missing.reason == PlaceReason::kUnknownName && missing.path.empty(), "an unknown name is inert");
  CheckEq(missing.message, "choose a folder for `missing` on this computer", "the unknown-name sentence");
  CheckEq(PlaceReasonName(missing.reason), "unknown_name", "the reason's name");
  const ResolvedPlace bad = ResolvePlace("{path:Finance}", inputs, PlaceUse::kPath);
  Check(!bad.ok && bad.inert && bad.reason == PlaceReason::kUnknownName, "a name that cannot be a place is unknown");

  const ResolvedPlace home = ResolvePlace("{home}/Work", inputs, PlaceUse::kPath);
  Check(home.ok && home.path == "/Users/example/Work" && !home.local_only, "{home}");
  const ResolvedPlace downloads = ResolvePlace("{downloads}", inputs, PlaceUse::kPath);
  Check(downloads.ok && downloads.path == "/Users/example/Downloads", "{downloads}");
  PlaceInputs no_desktop = inputs;
  no_desktop.desktop.clear();
  const ResolvedPlace desktop = ResolvePlace("{desktop}/x", no_desktop, PlaceUse::kPath);
  Check(!desktop.ok && desktop.reason == PlaceReason::kNotAbsolute && !desktop.inert, "a folder word with no folder");

  const ResolvedPlace tilde = ResolvePlace("~/Documents/Notes", inputs, PlaceUse::kPath);
  Check(tilde.ok && tilde.path == "/Users/example/Documents/Notes" && !tilde.local_only, "~/");
  const ResolvedPlace absolute = ResolvePlace("/tmp/notes", inputs, PlaceUse::kPath);
  Check(absolute.ok && absolute.path == "/tmp/notes" && absolute.local_only, "an absolute path is local_only");
  const ResolvedPlace dot = ResolvePlace("~/../etc", inputs, PlaceUse::kPath);
  Check(!dot.ok && !dot.inert && dot.reason == PlaceReason::kDotDot && PlaceReasonName(dot.reason) == std::string("dot_dot"), ".. is refused");
  const ResolvedPlace dot_place = ResolvePlace("{path:finance}/../etc", inputs, PlaceUse::kPath);
  Check(!dot_place.ok && dot_place.reason == PlaceReason::kDotDot, ".. after a place is refused");
  const ResolvedPlace empty = ResolvePlace("  ", inputs, PlaceUse::kPath);
  Check(!empty.ok && empty.reason == PlaceReason::kEmpty, "a blank path is empty");
  const ResolvedPlace relative = ResolvePlace("notes", inputs, PlaceUse::kPath);
  Check(!relative.ok && relative.reason == PlaceReason::kNotAbsolute && relative.message.empty(), "a relative path is not a place");

  Check(IsScriptsPath("scripts/add-note") && !IsScriptsPath("scripts/a/b") && !IsScriptsPath("scripts/../x") && !IsScriptsPath("/scripts/a"), "scripts/<name>");
  const ResolvedPlace script = ResolvePlace("scripts/add-note", inputs, PlaceUse::kProgram);
  Check(script.ok && script.path == "/Users/example/.config/crescent/scripts/add-note" && !script.local_only, "a program in scripts/");
  const ResolvedPlace script_path = ResolvePlace("scripts/add-note", inputs, PlaceUse::kPath);
  Check(!script_path.ok && script_path.reason == PlaceReason::kNotAbsolute, "scripts/ is only a program");
  const ResolvedPlace bare = ResolvePlace("gh", inputs, PlaceUse::kProgram);
  Check(!bare.ok && bare.reason == PlaceReason::kNotAbsolute && !bare.inert, "a bare name is refused");
  CheckEq(bare.message, "write the full path, or name it in local/paths.toml", "the bare-name sentence");
  const ResolvedPlace bare_path = ResolvePlace("gh", inputs, PlaceUse::kPath);
  Check(!bare_path.ok && bare_path.message.empty(), "a bare name is not a special path");

  PlaceInputs windows;
  windows.os = Os::kWindows;
  windows.home = "C:\\Users\\example";
  const ResolvedPlace drive = ResolvePlace("C:\\Work", windows, PlaceUse::kPath);
  Check(drive.ok && drive.local_only && drive.path == "C:\\Work", "a drive path is absolute on Windows");
  const ResolvedPlace slash = ResolvePlace("C:/Work", windows, PlaceUse::kPath);
  Check(slash.ok && slash.path == "C:\\Work", "a drive path written with / uses \\");
  windows.paths = {{"work", "C:/Work"}};
  const ResolvedPlace suffixed = ResolvePlace("{path:work}/2026", windows, PlaceUse::kPath);
  Check(suffixed.ok && suffixed.path == "C:\\Work\\2026", "a suffix after C:/Work uses \\ throughout");
  Check(!ResolvePlace("C:\\Work", inputs, PlaceUse::kPath).ok, "and not on macOS");
  Check(IsAbsolutePath(Os::kWindows, "C:\\Work") && !IsAbsolutePath(Os::kMac, "C:\\Work"), "absolute follows the os");
}

void File() {
  const crescent::config::PathsResolved good = ResolvePaths(ParseOrDie("[paths]\nfinance = \"/Volumes/Work/Finance\"\nnotes = \"~/Documents/Notes\"\n"), Os::kMac);
  Check(good.warnings.empty() && good.paths.size() == 2 && good.paths[0].first == "finance" && good.paths[1].second == "~/Documents/Notes", "the example file");
  const crescent::config::PathsResolved empty = ResolvePaths(ParseOrDie(""), Os::kMac);
  Check(empty.warnings.empty() && empty.paths.empty(), "an empty file has no places and no warning");

  const crescent::config::PathsResolved dot = ResolvePaths(ParseOrDie("[paths]\nnotes = \"/tmp/../etc\"\n"), Os::kMac);
  Check(dot.paths.empty() && dot.warnings.size() == 1, "a value with .. is left out");
  CheckEq(dot.warnings.empty() ? std::string() : dot.warnings[0], "paths.notes: a path cannot contain ..", "the .. warning");

  const crescent::config::PathsResolved relative = ResolvePaths(ParseOrDie("[paths]\nnotes = \"Documents\"\n"), Os::kMac);
  CheckEq(relative.warnings.empty() ? std::string() : relative.warnings[0], "paths.notes: must be an absolute path or start with ~/", "a relative value");
  const crescent::config::PathsResolved tilde = ResolvePaths(ParseOrDie("[paths]\nhome = \"~\"\n"), Os::kMac);
  Check(!tilde.warnings.empty() && tilde.warnings[0].find("start with ~/") != std::string::npos, "~ alone is not ~/");
  const crescent::config::PathsResolved home = ResolvePaths(ParseOrDie("[paths]\nhome = \"~/\"\n"), Os::kMac);
  Check(home.warnings.empty() && home.paths.size() == 1, "~/ is the home folder");

  const crescent::config::PathsResolved named = ResolvePaths(ParseOrDie("[paths]\nFinance = \"/tmp\"\n"), Os::kMac);
  Check(named.paths.empty() && !named.warnings.empty() && named.warnings[0].find("is not a name") != std::string::npos, "Finance is not a name");
  const crescent::config::PathsResolved extra = ResolvePaths(ParseOrDie("other = 1\n[paths]\na = \"/tmp\"\n"), Os::kMac);
  Check(extra.paths.size() == 1 && !extra.warnings.empty() && extra.warnings[0].find("unknown key") != std::string::npos, "only [paths]");

  crescent::config::Value many = crescent::config::Value::MakeTable();
  crescent::config::Value table = crescent::config::Value::MakeTable();
  for (size_t i = 0; i < kMaxPlaces + 1; ++i) {
    const std::string name = "n" + std::to_string(i);
    table.Set(name, crescent::config::Value::MakeString("/tmp/" + name));
  }
  many.Set("paths", std::move(table));
  const crescent::config::PathsResolved cap = ResolvePaths(many, Os::kMac);
  Check(cap.paths.size() == kMaxPlaces && cap.paths.front().first == "n0" && cap.paths.back().first == "n" + std::to_string(kMaxPlaces - 1), "the first 100 names");
  Check(cap.warnings.size() == 1 && cap.warnings[0].find("at most 100") != std::string::npos, "the 101st is not used");

  crescent::config::Value bad = crescent::config::Value::MakeTable();
  crescent::config::Value bad_paths = crescent::config::Value::MakeTable();
  for (size_t i = 0; i < kMaxPlaceWarnings + 1; ++i) bad_paths.Set("Bad" + std::to_string(i), crescent::config::Value::MakeString("/tmp"));
  bad.Set("paths", std::move(bad_paths));
  const crescent::config::PathsResolved cut = ResolvePaths(bad, Os::kMac);
  Check(cut.warnings.size() == kMaxPlaceWarnings && cut.more_warnings == 1, "warnings stop at 20 and the rest are counted");
}

}  // namespace

int main() {
  Names();
  Resolve();
  File();
  std::printf("places: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
