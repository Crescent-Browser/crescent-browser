// Copyright 2026 Crescent Authors. MIT License.
// Tests for crash_note.h and crash_note_presses.h: the whole text, each fact that is missing, no crash file and an old one, every bound and the size of the largest note, which
// mods count as on, who waits for the note and where it opens, and that an address, a title, a name, a path and a control character put into every fact never come out.
#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/crash_note.h"
#include "native/core/config/crash_note_presses.h"
#include "native/core/config/loader.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}
void CheckIs(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
void CheckHas(const std::string& text, const std::string& part, const std::string& what) { Check(text.find(part) != std::string::npos, what + ": \"" + part + "\" is not in:\n" + text); }
void CheckHasNot(const std::string& text, const std::string& part, const std::string& what) { Check(text.find(part) == std::string::npos, what + ": \"" + part + "\" is in:\n" + text); }

CrashNoteTime At(int day, int hour, int minute, int year = 2026, int month = 12) {
  CrashNoteTime time;
  time.year = year;
  time.month = month;
  time.day = day;
  time.hour = hour;
  time.minute = minute;
  return time;
}

CrashNoteProblem Problem(std::string file, size_t line, size_t column, CrashNoteProblem::Kind kind = CrashNoteProblem::Kind::kMistake) {
  CrashNoteProblem problem;
  problem.file = std::move(file);
  problem.kind = kind;
  problem.line = line;
  problem.column = column;
  return problem;
}

CrashNoteChange Change(CrashNoteTime when, CrashNoteSource source, std::vector<std::string> files) {
  CrashNoteChange change;
  change.when = when;
  change.source = source;
  change.files = std::move(files);
  return change;
}

CrashNoteFacts Whole() {
  CrashNoteFacts facts;
  facts.stopped_unexpectedly = true;
  facts.version = "0.2.0";
  facts.build = "9";
  facts.chromium = "160.0.8171.0";
  facts.system = "macOS";
  facts.system_version = "27.0";
  facts.architecture = "arm64";
  facts.now = At(23, 9, 15);
  facts.crash_files = std::vector<CrashNoteTime>{At(23, 9, 14), At(23, 9, 2)};
  facts.early_stops = 2;
  facts.safe_mode = false;
  facts.problems = std::vector<CrashNoteProblem>{Problem("rules.toml", 12, 3)};
  facts.mods = 2;
  facts.boosts = 3;
  facts.hooks = 1;
  facts.programs = true;
  facts.changes = std::vector<CrashNoteChange>{Change(At(23, 8, 58), CrashNoteSource::kFileEdit, {"rules.toml", "mods/example.tidy/worker.js", "mods/example.tidy/manifest.json"})};
  facts.system_reports = "/Users/someone/Library/Logs/DiagnosticReports";
  facts.crash_folder = "/Users/someone/Library/Application Support/Crescent/Crashpad";
  facts.home = "/Users/someone";
  return facts;
}

const char kEnd[] =
    "A crash file holds parts of Crescent's memory: addresses, text, maybe passwords.\n"
    "Do not send one to anybody you would not show those.\n"
    "To let an agent look: the skill crescent-diagnose-crash says how.\n";

void TheWholeNote() {
  CheckIs(CrashNoteText(Whole()),
          std::string("Crescent stopped unexpectedly.\n"
                      "Version 0.2.0 (build 9), Chromium 160.0.8171.0, macOS 27.0, arm64\n"
                      "Crash files: 23 Dec 09:14, 23 Dec 09:02. Early stops in a row: 2. Safe mode: off.\n"
                      "Config problems: rules.toml line 12, column 3.\n"
                      "On: 2 mods, 3 SuperBoosts, 1 hook. Run my programs: on.\n"
                      "Changed before it:\n"
                      "  23 Dec 08:58  a file edit  rules.toml, 1 mod\n"
                      "System report, if there is one: in ~/Library/Logs/DiagnosticReports\n"
                      "Crash files are in: ~/Library/Application Support/Crescent/Crashpad\n") +
              kEnd,
          "the whole note");
}

void EveryFactMissing() {
  CheckIs(CrashNoteText(CrashNoteFacts()),
          std::string("It is not known how Crescent stopped the last time.\n"
                      "Version not known (build not known), Chromium not known, system not known, processor not known\n"
                      "Crash files: not known. Early stops in a row: not known. Safe mode: not known.\n"
                      "Config problems: not known.\n"
                      "On: mods not known, SuperBoosts not known, hooks not known. Run my programs: not known.\n"
                      "Changed before it: not known\n"
                      "Crash files are in: not known\n") +
              kEnd,
          "a note with no fact at all");

  // One at a time: the others stay as they are.
  const auto without = [](auto CrashNoteFacts::*fact, const std::string& part, const std::string& what) {
    CrashNoteFacts facts = Whole();
    (facts.*fact).reset();
    const std::string text = CrashNoteText(facts);
    CheckHas(text, part, what + " missing");
    CheckHas(text, "Do not send one", what + " missing: the note is whole");
  };
  without(&CrashNoteFacts::stopped_unexpectedly, "It is not known how Crescent stopped the last time.\nVersion 0.2.0", "how it stopped");
  without(&CrashNoteFacts::version, "Version not known (build 9), Chromium 160", "the version");
  without(&CrashNoteFacts::build, "Version 0.2.0 (build not known), Chromium 160", "the build");
  without(&CrashNoteFacts::chromium, "(build 9), Chromium not known, macOS 27.0", "Chromium's version");
  without(&CrashNoteFacts::system, "160.0.8171.0, system not known, arm64", "the system");
  without(&CrashNoteFacts::system_version, "160.0.8171.0, macOS, arm64", "the system's version");
  without(&CrashNoteFacts::architecture, "macOS 27.0, processor not known\n", "the processor");
  without(&CrashNoteFacts::now, "Crash files: 23 Dec 2026 09:14, 23 Dec 2026 09:02.", "the time now");
  without(&CrashNoteFacts::crash_files, "Crash files: not known. Early stops in a row: 2.", "the crash files");
  without(&CrashNoteFacts::early_stops, "Early stops in a row: not known. Safe mode: off.", "the early stops");
  without(&CrashNoteFacts::safe_mode, "in a row: 2. Safe mode: not known.", "safe mode");
  without(&CrashNoteFacts::problems, "Config problems: not known.\n", "the config problems");
  without(&CrashNoteFacts::mods, "On: mods not known, 3 SuperBoosts, 1 hook.", "the mods");
  without(&CrashNoteFacts::boosts, "On: 2 mods, SuperBoosts not known, 1 hook.", "the SuperBoosts");
  without(&CrashNoteFacts::hooks, "3 SuperBoosts, hooks not known. Run", "the hooks");
  without(&CrashNoteFacts::programs, "1 hook. Run my programs: not known.", "the switch for programs");
  without(&CrashNoteFacts::changes, "Changed before it: not known\n", "the changes");
  without(&CrashNoteFacts::crash_folder, "Crash files are in: not known\n", "the crash folder");
  CrashNoteFacts facts = Whole();
  facts.system_reports.reset();
  CheckHasNot(CrashNoteText(facts), "System report", "a system with no folder of reports");
}

void HowItStopped() {
  CrashNoteFacts facts = Whole();
  facts.stopped_unexpectedly = false;
  CheckHas(CrashNoteText(facts), "Crescent closed normally the last time.\n", "a normal end");
  CheckHasNot(CrashNoteText(facts), "unexpectedly", "a normal end");
  facts.session_to_restore = true;
  CheckHas(CrashNoteText(facts), "Crescent closed normally the last time. A session is still to be restored.\nVersion", "a normal end, with a session of an earlier stop");
  facts.session_to_restore = false;
  facts.crash_files_old = true;
  CheckHas(CrashNoteText(facts), "\nCrash files: 23 Dec 09:14, 23 Dec 09:02. Early", "after a normal end no file is missed");
  facts.crash_files = std::vector<CrashNoteTime>();
  CheckHas(CrashNoteText(facts), "\nNo crash files found. Early", "a normal end and no crash file");

  facts.stopped_unexpectedly = true;
  CheckHas(CrashNoteText(facts), "\nNo crash files found. Crescent may have been stopped from outside. Early stops in a row: 2.", "stopped, and no crash file");
  facts.crash_files_incomplete = true;
  CheckHas(CrashNoteText(facts), "\nNo crash files found. The list is not complete. Early", "stopped, and no crash file in a list that is not complete");
  facts.crash_files = std::vector<CrashNoteTime>{At(3, 9, 14)};
  CheckHas(CrashNoteText(facts), "\nCrash files: 3 Dec 09:14. The list is not complete. Early", "a list that is not complete says nothing about age");
  facts.crash_files_incomplete = false;
  CheckHas(CrashNoteText(facts), "\nNo crash file from the day before this start. Crescent may have been stopped from outside. Older crash files: 3 Dec 09:14. Early",
           "stopped, and only old crash files");
  facts.session_to_restore = true;
  CheckHas(CrashNoteText(facts), "Crescent stopped unexpectedly. A session is still to be restored.\nVersion", "stopped, with a session to restore");
  facts.stopped_unexpectedly.reset();
  CheckHas(CrashNoteText(facts), "\nCrash files: 3 Dec 09:14. Early", "not known how it stopped, and old crash files");
  CheckHas(CrashNoteText(facts), "It is not known how Crescent stopped the last time. A session is still to be restored.\n", "a session to restore says nothing about the last run");

  Check(!CrashFilesAreOld(1000000, 1000000), "a file from the second of the start is not old");
  Check(!CrashFilesAreOld(1000000, 1000000 + kCrashFileOldSeconds), "a file from one day before is not old");
  Check(CrashFilesAreOld(1000000, 1000000 + kCrashFileOldSeconds + 1), "a file from longer before is old");
  Check(!CrashFilesAreOld(2000000, 1000000), "a file from after the start (a tab's) is not old");
}

void Times() {
  CheckIs(CrashNoteTimeText(At(3, 4, 5), At(23, 9, 15)), "3 Dec 04:05", "a time of this year");
  CheckIs(CrashNoteTimeText(At(31, 23, 59, 2025), At(1, 0, 0)), "31 Dec 2025 23:59", "a time of another year");
  CheckIs(CrashNoteTimeText(At(3, 4, 5), std::nullopt), "3 Dec 2026 04:05", "no year to compare with");
  CheckIs(CrashNoteTimeText(At(1, 0, 0, 2026, 1), At(1, 0, 0)), "1 Jan 00:00", "the first month");
  const std::array<CrashNoteTime, 8> none = {CrashNoteTime(), At(1, 0, 0, 2026, 0), At(1, 0, 0, 2026, 13), At(0, 0, 0), At(32, 0, 0), At(1, 24, 0), At(1, 0, 60), At(1, -1, 0)};
  for (const CrashNoteTime& time : none) CheckIs(CrashNoteTimeText(time, At(1, 0, 0)), "at a time that is not known", "a time that is none");
}

void SafeModeAndTheConfigFolder() {
  CrashNoteFacts facts = Whole();
  facts.safe_mode = true;
  facts.problems.reset();
  facts.theme_problems = 3;
  CheckHas(CrashNoteText(facts), "Config problems: not known, the config folder is not read in safe mode.\n", "safe mode reads no config folder");
  CheckHas(CrashNoteText(facts), "Safe mode: on.\n", "safe mode with no reason");
  facts.safe_mode_reason = SafeModeReason::kEarlyExits;
  CheckHas(CrashNoteText(facts), "Safe mode: on, after early stops.\n", "safe mode after early stops");
  facts.safe_mode_reason = SafeModeReason::kSwitch;
  CheckHas(CrashNoteText(facts), "Safe mode: on, asked for at the start.\n", "safe mode by the switch");
  facts.safe_mode_reason = SafeModeReason::kOption;
  CheckHas(CrashNoteText(facts), "Safe mode: on, the Option key was held.\n", "safe mode by the key");
  facts.safe_mode = false;
  CheckHas(CrashNoteText(facts), "Safe mode: off.\n", "a reason without safe mode is not shown");

  facts = Whole();
  facts.problems = std::vector<CrashNoteProblem>();
  CheckHas(CrashNoteText(facts), "Config problems: none.\n", "no problem");
  facts.theme_problems = 1;
  CheckHas(CrashNoteText(facts), "Config problems: 1 theme.\n", "a theme that cannot be read");
  facts.problems = std::vector<CrashNoteProblem>{Problem("local/menus.toml", 0, 0, CrashNoteProblem::Kind::kUnreadable), Problem("commands.jsonc", 0, 0, CrashNoteProblem::Kind::kTooLarge),
                                                 Problem("links.toml", 4, 0), Problem("settings.toml", 0, 0), Problem("local/themed.toml", 1, 2)};
  facts.theme_problems = 2;
  CheckHas(CrashNoteText(facts),
           "Config problems: local/menus.toml cannot be read; commands.jsonc is too large; links.toml line 4; settings.toml has a mistake; local/themed.toml line 1, column 2; 2 themes.\n",
           "each kind of problem");
  // Every name that config-status.json can have is one the note can say.
  for (const char* name : kKnownFiles) {
    facts.problems = std::vector<CrashNoteProblem>{Problem(name, 1, 1)};
    CheckHas(CrashNoteText(facts), std::string("Config problems: ") + name + " line 1", "a known file");
    if (!HasLocalOverlay(name)) continue;
    facts.problems = std::vector<CrashNoteProblem>{Problem(LocalFileName(name), 1, 1)};
    CheckHas(CrashNoteText(facts), "Config problems: " + LocalFileName(name) + " line 1", "a known file of this computer");
  }
}

void WhatIsOn() {
  CrashNoteFacts facts = Whole();
  facts.mods = 0;
  facts.boosts = 0;
  facts.hooks = 0;
  facts.programs = false;
  CheckHas(CrashNoteText(facts), "On: no mods, no SuperBoosts, no hooks. Run my programs: off.\n", "nothing on");
  facts.mods = 1;
  facts.boosts = 1;
  facts.hooks = 2;
  CheckHas(CrashNoteText(facts), "On: 1 mod, 1 SuperBoost, 2 hooks.", "one of each");
  facts.mods = -1;
  facts.boosts = -1;
  facts.hooks = -1;
  facts.early_stops = -1;
  CheckHas(CrashNoteText(facts), "On: mods not known, SuperBoosts not known, hooks not known.", "a count that is none");
  CheckHas(CrashNoteText(facts), "Early stops in a row: not known.", "a count of stops that is none");
}

void ModsOn() {
  using Profiles = std::vector<std::optional<std::set<std::string>>>;
  const std::set<std::string> none;
  Check(CrashNoteModsOn(Profiles{std::set<std::string>{"a.one", "a.two"}, std::set<std::string>{"a.two", "a.three"}}) == 3, "a mod that is on in two Profiles is one");
  Check(CrashNoteModsOn(Profiles{none, none}) == 0, "every Profile has answered, and none has a mod on");
  Check(!CrashNoteModsOn(Profiles{none, std::nullopt}), "one Profile still reads its mods: not \"no mods\"");
  Check(!CrashNoteModsOn(Profiles{std::nullopt, std::set<std::string>{"a.one"}}), "one Profile still reads its mods: not a total");
  Check(!CrashNoteModsOn(Profiles{}), "no Profile that can have mods");
}

void Presses() {
  std::set<std::string> open = {"A", "B"};
  const auto alive = [&open](const std::string& window) { return open.contains(window); };
  CrashNotePresses<std::string> presses;
  Check(presses.Press("A"), "the first press starts a scan");
  Check(!presses.Press("B"), "a press while it runs starts none");
  presses.ScanEnded();
  Check(presses.Take(alive) == "B", "the note opens where it was asked for last");
  Check(!presses.Take(alive), "two presses are one note");

  Check(presses.Press("A") && !presses.Press("B"), "a press in each of two windows");
  open.erase("B");
  presses.ScanEnded();
  Check(presses.Take(alive) == "A", "the last window has closed: the note opens in the other");
  Check(!presses.Take(alive), "and only there");

  Check(presses.Press("A"), "a scan that takes too long");
  Check(presses.Take(alive) == "A", "the wait is over: the note opens without it");
  Check(!presses.Press("A"), "a press while it still runs joins it");
  presses.ScanEnded();
  Check(presses.Take(alive) == "A", "its answer opens the note");
  Check(presses.Press("A"), "after it, a press starts a scan again");
  open.clear();
  presses.ScanEnded();
  Check(!presses.Take(alive), "no window is left");
  open = {"A"};
  Check(!presses.Take(alive), "a press that could not be answered is dropped, and does not wait for a later window");
}

void ChangesBefore() {
  CheckIs(CrashNoteFilesText({"settings.toml", "themes/harbor/crescent.toml", "themes/harbor/waybar.css", "themes/night/crescent.toml", "hooks/post-update", "scripts/a.sh", "modes/focus.toml",
                              "pages/start/index.html", "superboosts/quiet/boost.toml", "themed/a.conf", "local/rules.toml", "diary.txt"}),
          "local/rules.toml, settings.toml, 2 themes, 1 theme template, 1 SuperBoost, 1 hook, 1 script, 1 mode, 1 page, 1 other file", "files by kind");
  CheckIs(CrashNoteFilesText({}), "files not known", "a change with no file");
  CheckIs(CrashNoteFilesText({"themes/", "local/settings.toml", "a", "a"}), "3 other files", "names that are none of these, each once");

  CrashNoteFacts facts = Whole();
  facts.changes = std::vector<CrashNoteChange>();
  CheckHas(CrashNoteText(facts), "Changed before it: nothing that Crescent recorded\nSystem report", "a history with no change");
  facts.changes = std::vector<CrashNoteChange>{
      Change(At(2, 1, 1), CrashNoteSource::kSettings, {"settings.toml"}),    Change(At(2, 1, 1), CrashNoteSource::kSync, {"settings.toml"}),
      Change(At(2, 1, 1), CrashNoteSource::kApproval, {"settings.toml"}),    Change(At(2, 1, 1), CrashNoteSource::kUpdate, {"settings.toml"}),
      Change(At(2, 1, 1), CrashNoteSource::kUndo, {"settings.toml"}),        Change(At(2, 1, 1), CrashNoteSource::kSharedFile, {"settings.toml"}),
      Change(At(2, 1, 1), CrashNoteSource::kWhileClosed, {"settings.toml"}),
  };
  for (const char* source : {"Settings", "sync", "approval", "update", "undo", "shared file", "while Crescent was closed"}) {
    CheckHas(CrashNoteText(facts), std::string("\n  2 Dec 01:01  ") + source + "  settings.toml\n", "a source");
  }
}

// Every place where a text that came from a person, a page or a file could stand holds such a text.
void NothingPrivateComesOut() {
  const std::array<std::string, 12> secrets = {"https://bank.example/account?id=7",
                                               "My private title",
                                               "Lovelace Holdings",
                                               "expected a value after api_token = hunter2",
                                               "/Users/someone/Library/Application Support/Lovelace",
                                               "/Users/someone",
                                               "ada",
                                               "ADA.notes",
                                               "0.2.0 hunter2",
                                               "27.0\nhunter2",
                                               std::string("a\x1b[31mb\xe2\x80\xae" "c\0d", 14),
                                               "lovelace/../../secret-plan.toml"};
  const std::array<std::string, 13> never = {"bank.example", "https:", "private", "ovelace", "hunter2", "api_token", "/Users", "someone", "ada", "ADA", "secret-plan", "\x1b", "\xe2\x80\xae"};
  for (const std::string& secret : secrets) {
    CrashNoteFacts facts;
    facts.stopped_unexpectedly = true;
    facts.home = "/Users/someone";
    facts.version = secret;
    facts.build = secret;
    facts.chromium = secret;
    facts.system = secret;
    facts.system_version = secret;
    facts.architecture = secret;
    facts.now = At(23, 9, 15);
    facts.crash_files = std::vector<CrashNoteTime>{At(23, 9, 14)};
    facts.problems = std::vector<CrashNoteProblem>{Problem(secret, 12, 3), Problem("local/" + secret, 1, 1), Problem("rules.toml/" + secret, 1, 1),
                                                   Problem(secret, 0, 0, CrashNoteProblem::Kind::kUnreadable)};
    facts.changes = std::vector<CrashNoteChange>{Change(At(23, 8, 58), CrashNoteSource::kFileEdit,
                                                        {secret, "themes/" + secret, "mods/" + secret, "scripts/" + secret, "superboosts/" + secret + "/boost.toml", "local/" + secret,
                                                         "pages/" + secret + "/index.html", "modes/" + secret})};
    facts.system_reports = secret;
    facts.crash_folder = secret;
    const auto check = [&](const std::string& how) {
      const std::string text = CrashNoteText(facts);
      for (const std::string& bad : never) CheckHasNot(text, bad, how + ", with \"" + secret + "\"");
      size_t begin = 0;
      for (size_t end = text.find('\n'); end != std::string::npos; begin = end + 1, end = text.find('\n', begin)) {
        Check(!HasControlLikeCharacter(std::string_view(text).substr(begin, end - begin)), how + ": a control character in a line");
      }
      Check(begin == text.size(), how + ": the note ends with its line end");
      CheckHas(text, "rash files are in: ", how + ": the note is whole");
    };
    check("in every fact");
    // The same text behind something that is allowed.
    facts.system = "Linux";
    facts.system_version = "6.8.0-" + secret;
    facts.system_reports = "/Users/someone/Library/Logs/" + secret;
    facts.crash_folder = "/Users/someone/.config/crescent-browser/" + secret + "/Crashpad";
    check("behind what is allowed");
  }
}

void Folders() {
  const auto is = [](std::string_view folder, std::string_view home, const char* want, const std::string& what) {
    CheckIs(CrashNoteFolderText(folder, home).value_or("(none)"), want, what);
  };
  is("/Users/someone/Library/Application Support/Crescent/Crashpad", "/Users/someone", "~/Library/Application Support/Crescent/Crashpad", "macOS");
  is("/Users/someone/Library/Application Support/Crescent Dev/Crashpad", "/Users/someone//", "~/Library/Application Support/Crescent Dev/Crashpad", "a home folder with separators at its end");
  is("/home/ada/.config/chromium/Crash Reports", "/home/ada", "~/.config/chromium/Crash Reports", "Linux");
  is("C:\\Users\\someone\\AppData\\Local\\Chromium\\User Data\\Crashpad", "C:\\Users\\someone", "~\\AppData\\Local\\Chromium\\User Data\\Crashpad", "Windows");
  is("/home/ada/work/Crash Reports", "/home/ada", "(none)", "a folder that a person chose");
  is("/home/ada/.config/plans/chromium/Crash Reports", "/home/ada", "(none)", "a person's folder further in");
  is("/home/ada/.config/chromium/ada", "/home/ada", "(none)", "a person's folder at the end");
  is("/home/ada2/.config/chromium/Crash Reports", "/home/ada", "(none)", "the home folder of somebody else");
  is("/home/ada-.config/chromium/Crash Reports", "/home/ada", "(none)", "a name that begins as the home folder and goes on");
  is("/srv/.config/chromium", "/home/ada", "(none)", "a folder outside the home folder");
  is("/.config/chromium", "", "(none)", "no home folder");
  is("/.config/chromium", "/", "(none)", "the root as the home folder");
  is("/home/ada", "/home/ada", "(none)", "the home folder itself");
  is("/home/ada/.config/", "/home/ada", "(none)", "nothing after the usual place");
  is("/home/ada/.config/chromium/../Crashpad", "/home/ada", "(none)", "a way up");
  is("/home/ada/.config/chromium\n", "/home/ada", "(none)", "a line end in it");
  CrashNoteFacts facts = Whole();
  facts.crash_folder = "/srv/crash";
  CheckHas(CrashNoteText(facts), "Crash files are in: a folder that is not named here. Show crash files opens it\n", "a folder that is not shown");
}

void Bounds() {
  CrashNoteFacts facts = Whole();
  facts.safe_mode = true;
  facts.safe_mode_reason = SafeModeReason::kSwitch;
  facts.now = At(1, 1, 1, 2027, 1);
  facts.version = std::string(32, '1');
  facts.build = facts.version;
  facts.chromium = facts.version;
  facts.system_version = std::string(5000, '1');
  facts.session_to_restore = true;
  facts.crash_files = std::vector<CrashNoteTime>(5000, At(23, 9, 14));
  facts.crash_files_incomplete = true;
  facts.problems = std::vector<CrashNoteProblem>(5000, Problem("local/live-folders.toml", static_cast<size_t>(-1), static_cast<size_t>(-1)));
  facts.theme_problems = static_cast<size_t>(-1);
  facts.mods = 2147483647;
  std::vector<std::string> files;
  for (const char* name : kKnownFiles) {
    files.push_back(name);
    files.push_back("local/" + std::string(name));
  }
  for (const char* folder : {"themes/", "themed/", "mods/", "superboosts/", "hooks/", "scripts/", "modes/", "pages/", ""}) {
    for (int i = 0; i < 1000; ++i) files.push_back(folder + std::string("x") + std::to_string(i));
  }
  facts.changes = std::vector<CrashNoteChange>(500, Change(At(23, 8, 58), CrashNoteSource::kWhileClosed, files));
  const std::string text = CrashNoteText(facts);
  Check(text.size() <= kCrashNoteMaxBytes, "the largest note has " + std::to_string(text.size()) + " bytes");
  CheckHas(text, "23 Dec 2026 09:14 and 4995 more. The list is not complete. Early", "five crash files and a count");
  CheckHas(text, "; and 4990 more; ", "ten problems and a count");
  CheckHas(text, "\n  and 490 earlier\n", "ten changes and a count");
  CheckHas(text, "Do not send one", "the largest note is whole");

  facts = Whole();
  facts.version = std::string(33, '1');
  CheckHas(CrashNoteText(facts), "Version not known (build 9)", "a version that is too long");
  facts.version = "v0.2";
  CheckHas(CrashNoteText(facts), "Version not known (build 9)", "a version that begins with a letter");
  facts.version = "0.2.0-beta.1+7";
  CheckHas(CrashNoteText(facts), "Version 0.2.0-beta.1+7 (build 9)", "a version with letters after it");
  facts.system = "Linux";
  facts.system_version = "6.8.0-41-generic";
  CheckHas(CrashNoteText(facts), ", Linux 6.8.0, arm64", "only the numbers of the system's version");
  facts.system = "Windows NT";
  facts.system_version = "10.0.26100";
  facts.architecture = "x86_64";
  CheckHas(CrashNoteText(facts), ", Windows 10.0.26100, x86_64\n", "Windows as base::SysInfo names it");
}

}  // namespace

int main() {
  TheWholeNote();
  EveryFactMissing();
  HowItStopped();
  Times();
  SafeModeAndTheConfigFolder();
  WhatIsOn();
  ModsOn();
  Presses();
  ChangesBefore();
  NothingPrivateComesOut();
  Folders();
  Bounds();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
