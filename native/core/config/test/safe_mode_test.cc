// Copyright 2026 Crescent Authors. MIT License.
// Safe mode: every input of the decision, the early-exit count, the dialog's sentences, the status text, and the marker file.
// The marker is written under /tmp. Nothing here touches a home directory or a config folder.
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/loader.h"
#include "native/core/config/safe_mode.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using crescent::config::BuildSafeModeJson;
using crescent::config::ChooseSkippedNames;
using crescent::config::BuildStatusJson;
using crescent::config::ConfigSyncReport;
using crescent::config::DecideSafeMode;
using crescent::config::FormatStartState;
using crescent::config::IsSafeModeFirstName;
using crescent::config::MoreNamesText;
using crescent::config::NextEarlyExits;
using crescent::config::ParseStartState;
using crescent::config::ReadStartMarker;
using crescent::config::ResetStartMarker;
using crescent::config::SafeModeDecision;
using crescent::config::SafeModeInputs;
using crescent::config::SafeModeListingText;
using crescent::config::SafeModeReason;
using crescent::config::SafeModeReasonName;
using crescent::config::SafeModeReasonSentence;
using crescent::config::SafeModeStatus;
using crescent::config::SkippedCounts;
using crescent::config::SkippedFolder;
using crescent::config::SkippedSummary;
using crescent::config::StartMarker;
using crescent::config::StatusDocument;
using crescent::config::WriteStartMarker;
using crescent::config::kEarlyExitsForSafeMode;
using crescent::config::kSafeModeFolderError;
using crescent::config::kSafeModeResetSeconds;
using crescent::config::kSafeModeTitle;
using crescent::config::kStartStateFileName;

namespace {

int g_checks = 0;
int g_failures = 0;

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

SafeModeDecision Decide(bool command, bool environment, bool option, int exits, bool user_data, bool forced, bool normal_restart = false) {
  SafeModeInputs inputs;
  inputs.normal_restart = normal_restart;
  inputs.command_switch = command;
  inputs.environment = environment;
  inputs.option_key_held = option;
  inputs.early_exits = exits;
  inputs.has_user_data_dir = user_data;
  inputs.early_exits_forced = forced;
  return DecideSafeMode(inputs);
}

void Decision() {
  Check(!Decide(false, false, false, 0, false, false).on, "nothing asks for safe mode");
  Check(!Decide(false, false, false, 1, false, false).on, "one early exit does not start safe mode");
  const SafeModeDecision early = Decide(false, false, false, 2, false, false);
  Check(early.on && early.reason == SafeModeReason::kEarlyExits, "two early exits, and no --user-data-dir, start safe mode");
  Check(Decide(false, false, false, 3, false, false).reason == SafeModeReason::kEarlyExits, "more than two early exits still starts safe mode");
  Check(!Decide(false, false, false, 2, true, false).on, "--user-data-dir alone never starts safe mode from the count");
  const SafeModeDecision forced = Decide(false, false, false, 2, true, true);
  Check(forced.on && forced.reason == SafeModeReason::kEarlyExits, "the testing switch forces the count even with --user-data-dir");
  Check(!Decide(false, false, false, 0, true, true).on, "a forced count of 0 does not start safe mode");
  Check(!Decide(false, false, false, 1, false, true).on, "a forced count of 1 does not start safe mode");
  const SafeModeDecision command = Decide(true, false, false, 0, true, false);
  Check(command.on && command.reason == SafeModeReason::kSwitch, "the command-line switch starts safe mode");
  const SafeModeDecision environment = Decide(false, true, false, 0, true, false);
  Check(environment.on && environment.reason == SafeModeReason::kSwitch, "CRESCENT_SAFE_MODE=1 starts safe mode");
  const SafeModeDecision option = Decide(false, false, true, 0, true, false);
  Check(option.on && option.reason == SafeModeReason::kOption, "the Option key starts safe mode");
  const SafeModeDecision wins = Decide(true, true, true, 2, false, false);
  Check(wins.on && wins.reason == SafeModeReason::kSwitch, "the switch wins over the Option key and the count");
  Check(Decide(false, false, true, 2, false, false).reason == SafeModeReason::kOption, "the Option key wins over the count");
  Check(!Decide(false, false, false, -3, false, false).on, "a negative count does not start safe mode");
  // Restart Normally: the one-shot switch wins over every other way in, so the restart cannot land in the dialog it came from.
  Check(!Decide(false, false, false, 0, false, false, true).on, "a normal restart with nothing else asked is ordinary");
  const SafeModeDecision held = Decide(false, false, true, 0, true, false, true);
  Check(!held.on && held.reason == SafeModeReason::kNone, "a normal restart ignores the Option key that is still held");
  Check(!Decide(false, false, false, 2, false, false, true).on, "a normal restart ignores a count of two");
  Check(!Decide(false, false, false, 5, true, true, true).on, "a normal restart ignores a forced count");
  Check(!Decide(true, false, false, 0, false, false, true).on, "a normal restart ignores the command-line switch");
  Check(!Decide(false, true, false, 0, false, false, true).on, "a normal restart ignores CRESCENT_SAFE_MODE=1");
  Check(!Decide(true, true, true, 2, false, true, true).on, "a normal restart wins over everything at once");
  Check(Decide(true, true, true, 2, false, true, false).on, "the same inputs without it are safe mode");
  CheckEq(std::string(SafeModeReasonName(SafeModeReason::kSwitch)), "switch", "the switch's name");
  CheckEq(std::string(SafeModeReasonName(SafeModeReason::kOption)), "option", "the Option key's name");
  CheckEq(std::string(SafeModeReasonName(SafeModeReason::kEarlyExits)), "early_exits", "the count's name");
  CheckEq(std::string(SafeModeReasonName(SafeModeReason::kNone)), "", "no reason has no name");
}

void Count() {
  Check(kEarlyExitsForSafeMode == 2, "safe mode reads 2");
  Check(kSafeModeResetSeconds == 60, "sixty seconds resets the count");
  CheckEq(std::string(kStartStateFileName), "crescent-start-state", "the marker's name");
  Check(NextEarlyExits(0) == 1, "a first start writes 1");
  Check(NextEarlyExits(1) == 2, "the next start writes 2");
  Check(NextEarlyExits(2) == 0, "a start that reads 2 resets the count");
  Check(NextEarlyExits(3) == 0, "a count past 2 resets as well");
  Check(NextEarlyExits(-1) == 1, "a negative count is written as a first start");
  CheckEq(FormatStartState(2), "{\"earlyExits\": 2}\n", "the marker's bytes");
  CheckEq(FormatStartState(-4), "{\"earlyExits\": 0}\n", "a negative count is stored as 0");
  Check(ParseStartState("{\"earlyExits\": 2}\n").ok && ParseStartState("{\"earlyExits\": 2}\n").early_exits == 2, "the bytes we write parse");
  Check(ParseStartState("{\"earlyExits\":2}").ok && ParseStartState("{\"earlyExits\":2}").early_exits == 2, "spaces around the colon are optional");
  Check(ParseStartState("  { \"earlyExits\" : 0 } \n").ok && ParseStartState("  { \"earlyExits\" : 0 } \n").early_exits == 0, "surrounding space is ignored");
  Check(!ParseStartState("").ok, "an empty marker does not parse");
  Check(!ParseStartState("{\"earlyExits\": -1}\n").ok, "a negative number does not parse");
  Check(!ParseStartState("{\"earlyExits\": 2, \"x\": 1}\n").ok, "a second field does not parse");
  Check(!ParseStartState("{\"earlyExits\": 2} trailing").ok, "trailing text does not parse");
  Check(!ParseStartState("{\"other\": 2}\n").ok, "another key does not parse");
  int big = 1;
  for (int i = 0; i < 7; ++i) big = big * 10;
  Check(!ParseStartState("{\"earlyExits\": " + std::to_string(big) + "}\n").ok, "a number past 1000000 does not parse");
}

void Sentences() {
  CheckEq(std::string(kSafeModeTitle), "Crescent started in safe mode", "the dialog's title");
  CheckEq(std::string(kSafeModeFolderError), "Safe mode: your config folder is not being read", "the folder error");
  CheckEq(SafeModeReasonSentence(SafeModeReason::kEarlyExits),
          "Crescent closed unexpectedly twice in a row, so it did not read your config folder this time. Your files are unchanged.",
          "the two bad starts");
  CheckEq(SafeModeReasonSentence(SafeModeReason::kOption),
          "You held the Option key while Crescent started, so it did not read your config folder this time. Your files are unchanged.",
          "the Option key");
  CheckEq(SafeModeReasonSentence(SafeModeReason::kSwitch),
          "Crescent was started with the safe-mode switch, so it did not read your config folder this time. Your files are unchanged.",
          "the switch");
  Check(SafeModeReasonSentence(SafeModeReason::kNone).empty(), "no reason has no sentence");
  const std::vector<std::string> names = {"settings.toml", "keybindings.toml", "commands.jsonc", "rules.toml"};
  SkippedCounts counts;
  counts.themes = 3;
  counts.hooks = 2;
  counts.scripts = 4;
  counts.modes = 1;
  const std::vector<std::string> summary = SkippedSummary(names, counts);
  Check(summary.size() == 8 && summary[0] == "settings.toml" && summary[4] == "3 themes" && summary[5] == "2 hooks" && summary[6] == "4 scripts" &&
            summary[7] == "1 mode",
        "names, then the counts");
  CheckEq(SafeModeListingText(SkippedFolder::kPresent, names, counts),
          "Not loaded:\n  settings.toml   keybindings.toml   commands.jsonc   rules.toml\n  3 themes   2 hooks   4 scripts   1 mode",
          "the dialog's list");
  SkippedCounts one;
  one.themes = 1;
  one.hooks = 0;
  one.scripts = -2;
  Check(SkippedSummary({}, one).size() == 1 && SkippedSummary({}, one)[0] == "1 theme", "one theme, and a count of zero or less is left out");
  CheckEq(SafeModeListingText(SkippedFolder::kPresent, {}, SkippedCounts{}), "Not loaded:\n  Nothing is in the config folder.", "an empty folder");
  CheckEq(MoreNamesText(12), "and 12 more", "the tail of a long list");
  CheckEq(SafeModeListingText(SkippedFolder::kMissing, names, counts), "Not loaded:\n  The config folder is not there.", "a folder that is not there");
  CheckEq(SafeModeListingText(SkippedFolder::kUnchosen, names, counts), "Not loaded:\n  No config folder could be chosen.", "no folder could be chosen");
  // A linked folder lists nothing, whatever the caller still holds: the names and counts are not shown.
  CheckEq(SafeModeListingText(SkippedFolder::kLinked, names, counts), "Not loaded:\n  The config folder is a link, so its contents were not listed.",
          "a config folder that is a link is not listed");
}

void Names() {
  // The files the folder is read for, and nothing that only looks like one.
  for (const char* name : {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "menus.toml", "rules.toml", "live-folders.toml"}) Check(IsSafeModeFirstName(name), std::string(name) + " is one of the files the folder is read for");
  for (const char* name : {"", "Settings.toml", "settings.toml.bak", "settings", "themes", "notes.txt", "settings.toml "}) Check(!IsSafeModeFirstName(name), std::string("\"") + name + "\" is not");
  // A short folder: every name, in name order.
  const std::vector<std::string> few = ChooseSkippedNames({"zeta", "settings.toml", "alpha"}, 64);
  Check(few == std::vector<std::string>({"alpha", "settings.toml", "zeta"}), "a short folder lists every name in order");
  // A long one: the files the folder is read for are never the ones left out, whatever their place in the order.
  std::vector<std::string> many = {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "rules.toml"};
  for (int i = 0; i < 100; ++i) many.push_back("a-" + std::to_string(1000 + i));
  const std::vector<std::string> chosen = ChooseSkippedNames(many, 10);
  Check(chosen.size() == 11, "ten names and the tail: " + std::to_string(chosen.size()));
  for (const char* name : {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "rules.toml"}) {
    bool found = false;
    for (const std::string& item : chosen) found = found || item == name;
    Check(found, std::string(name) + " is kept in a long folder");
  }
  CheckEq(chosen.empty() ? std::string() : chosen.back(), "and 95 more", "the rest are counted");
  Check(chosen.size() > 1 && chosen[0] == "a-1000" && chosen[1] == "a-1001", "the others come in name order");
  // Exactly the limit: nothing is left out, and nothing is said.
  std::vector<std::string> exact;
  for (int i = 0; i < 10; ++i) exact.push_back("n" + std::to_string(i));
  const std::vector<std::string> all = ChooseSkippedNames(exact, 10);
  Check(all.size() == 10 && all.back() == "n9", "at the limit nothing is left out");
  // A limit smaller than the files themselves keeps the files.
  const std::vector<std::string> tiny = ChooseSkippedNames({"settings.toml", "links.toml", "x"}, 1);
  Check(tiny.size() == 3 && tiny[0] == "links.toml" && tiny[1] == "settings.toml" && tiny[2] == "and 1 more", "the files are kept even past a small limit");
  Check(ChooseSkippedNames({"a", "a", "b"}, 64) == std::vector<std::string>({"a", "b"}), "a name found twice is listed once");
  Check(ChooseSkippedNames({}, 64).empty(), "nothing found, nothing listed");
  // Names the caller did not keep are still counted.
  const std::vector<std::string> uncollected = ChooseSkippedNames({"a", "b"}, 64, 7);
  Check(uncollected == std::vector<std::string>({"a", "b", "and 7 more"}), "names that were never kept are in the tail");
  const std::vector<std::string> both = ChooseSkippedNames({"a", "b", "c"}, 2, 7);
  Check(both == std::vector<std::string>({"a", "b", "and 8 more"}), "the tail adds the dropped to the uncollected");
}

void Status() {
  StatusDocument plain;
  Check(BuildStatusJson(plain).find("safeMode") == std::string::npos, "off: safeMode is not listed");
  SafeModeStatus safe;
  safe.on = true;
  safe.reason = SafeModeReason::kEarlyExits;
  safe.skipped = {"settings.toml", "3 themes"};
  plain.safe_mode = safe;
  const std::string json = BuildStatusJson(plain);
  Check(json.find("\"safeMode\": {\"on\": true, \"reason\": \"early_exits\", \"skipped\": [\"settings.toml\", \"3 themes\"]}\n}") != std::string::npos,
        "safeMode is the last member: " + json);
  CheckEq(BuildSafeModeJson(safe), "{\"on\": true, \"reason\": \"early_exits\", \"skipped\": [\"settings.toml\", \"3 themes\"]}", "the object on its own");
  safe.skipped = {"a\"b"};
  Check(BuildSafeModeJson(safe).find("\"a\\\"b\"") != std::string::npos, "a quote in a name is escaped");
  plain.safe_mode->on = false;
  Check(BuildStatusJson(plain).find("safeMode") == std::string::npos, "on false is not listed");
  plain.safe_mode->on = true;
  plain.config_sync = ConfigSyncReport();
  const std::string both = BuildStatusJson(plain);
  Check(both.find("\"configSync\"") < both.find("\"safeMode\""), "listed after config sync");
}

#if !defined(_WIN32)
std::string ReadBytes(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return std::string();
  std::string buffer(64, '\0');
  const ssize_t got = ::read(fd, buffer.data(), buffer.size());
  ::close(fd);
  if (got < 0) return std::string();
  buffer.resize(static_cast<size_t>(got));
  return buffer;
}

struct Temp {
  std::string path;
  Temp() {
    char name[] = "/tmp/crescent-safe-mode-XXXXXX";
    char* made = ::mkdtemp(name);
    Check(made != nullptr, "a temporary directory");
    if (made) path = made;
  }
  ~Temp() {
    if (path.empty()) return;
    for (const char* leaf : {"/marker", "/marker.tmp", "/other", "/link", "/pipe", "/second-name"}) ::unlink((path + leaf).c_str());
    ::rmdir((path + "/marker").c_str());  // a folder put where the marker belongs
    ::rmdir(path.c_str());
  }
};

bool MakeFile(const std::string& path, const std::string& bytes) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return false;
  const bool wrote = ::write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
  ::close(fd);
  return wrote;
}

void Marker() {
  Temp temp;
  if (temp.path.empty()) return;
  const std::string marker = temp.path + "/marker";
  const StartMarker missing = ReadStartMarker(marker);
  Check(missing.ok && missing.absent && missing.early_exits == 0, "a missing marker is a count of 0");
  Check(WriteStartMarker(marker, 2), "the marker is written");
  CheckEq(ReadBytes(marker), FormatStartState(2), "the flushed bytes are the marker");
  const StartMarker read = ReadStartMarker(marker);
  Check(read.ok && !read.absent && read.early_exits == 2, "the marker reads back as 2");
  Check(ResetStartMarker(marker), "reset writes");
  Check(ReadStartMarker(marker).ok && ReadStartMarker(marker).early_exits == 0, "reset is 0");
  const int raw = ::open(marker.c_str(), O_WRONLY | O_TRUNC);
  Check(raw >= 0, "the marker can be replaced with garbage");
  if (raw >= 0) {
    const char junk[] = "hello";
    Check(::write(raw, junk, 5) == 5, "the garbage is written");
    ::close(raw);
  }
  Check(!ReadStartMarker(marker).ok && !ReadStartMarker(marker).absent, "garbage is not a count");
  Check(!WriteStartMarker("", 1), "an empty path is not written");
  Check(!ReadStartMarker("").ok, "an empty path is not read");
}

// What a person's tools, or a mistake, can put where the marker belongs. None of them may be read as a count, none may hang the start, and the next write must put a
// real marker there. A wait would not fail a check, it would hang the test, so a timer ends the process loudly instead.
void MarkerThatIsNotAFile() {
  ::alarm(20);
  Temp temp;
  if (temp.path.empty()) return;
  const std::string marker = temp.path + "/marker";
  const std::string other = temp.path + "/other";
  const std::string pipe = temp.path + "/pipe";

  // A pipe: a blocking open would wait for a writer for ever.
  Check(::mkfifo(marker.c_str(), 0600) == 0, "a pipe where the marker belongs");
  const StartMarker piped = ReadStartMarker(marker);
  Check(!piped.ok && !piped.absent, "a pipe is not a marker, and reading it does not wait");
  Check(WriteStartMarker(marker, 1) && ReadStartMarker(marker).ok && ReadStartMarker(marker).early_exits == 1, "a write replaces the pipe with a marker");
  ::unlink(marker.c_str());

  // A folder.
  Check(::mkdir(marker.c_str(), 0700) == 0, "a folder where the marker belongs");
  const StartMarker folder = ReadStartMarker(marker);
  Check(!folder.ok && !folder.absent, "a folder is not a marker");
  Check(!WriteStartMarker(marker, 1), "a folder is not replaced");
  Check(::rmdir(marker.c_str()) == 0, "the folder is removed");

  // A link to a file that holds a good marker: following it would answer 2 for another file.
  Check(MakeFile(other, FormatStartState(2)), "another file holds a valid marker");
  Check(::symlink(other.c_str(), marker.c_str()) == 0, "the marker's name is a link to it");
  const StartMarker linked = ReadStartMarker(marker);
  Check(!linked.ok && !linked.absent, "a link to a valid marker is not read");
  CheckEq(ReadBytes(other), FormatStartState(2), "reading did not touch the file it points to");
  Check(WriteStartMarker(marker, 4), "writing replaces the link");
  CheckEq(ReadBytes(other), FormatStartState(2), "writing did not go through the link");
  Check(ReadStartMarker(marker).ok && ReadStartMarker(marker).early_exits == 4, "the name is a marker afterwards");
  ::unlink(marker.c_str());
  ::unlink(other.c_str());

  // A link to a pipe: no wait, and not read.
  Check(::mkfifo(pipe.c_str(), 0600) == 0, "a pipe elsewhere");
  Check(::symlink(pipe.c_str(), marker.c_str()) == 0, "the marker's name is a link to it");
  const StartMarker to_pipe = ReadStartMarker(marker);
  Check(!to_pipe.ok && !to_pipe.absent, "a link to a pipe is not read, and does not wait");
  ::unlink(marker.c_str());
  ::unlink(pipe.c_str());

  // A link to nothing is not "absent": nobody knows what was meant, and the next write fixes it.
  Check(::symlink((temp.path + "/nowhere").c_str(), marker.c_str()) == 0, "a link to nothing");
  const StartMarker dangling = ReadStartMarker(marker);
  Check(!dangling.ok && !dangling.absent, "a link to nothing is not absent");
  ::unlink(marker.c_str());

  // A second name for the marker (a hard link) is another path to bytes that may be anyone's.
  Check(MakeFile(other, FormatStartState(2)), "another file holds a valid marker again");
  Check(::link(other.c_str(), marker.c_str()) == 0, "the marker has a second name");
  const StartMarker twice = ReadStartMarker(marker);
  Check(!twice.ok && !twice.absent, "a file with two names is not read");
  ::unlink(marker.c_str());
  ::unlink(other.c_str());

  // A file that is too large to be a marker.
  Check(MakeFile(marker, std::string(300, ' ') + FormatStartState(2)), "a large file where the marker belongs");
  const StartMarker large = ReadStartMarker(marker);
  Check(!large.ok && !large.absent, "a file over the cap is not read");
  ::alarm(0);
}
#endif

}  // namespace

int main() {
  Decision();
  Count();
  Sentences();
  Names();
  Status();
#if !defined(_WIN32)
  Marker();
  MarkerThatIsNotAFile();
#endif
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
