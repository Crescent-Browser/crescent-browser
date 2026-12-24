// Copyright 2026 Crescent Authors. MIT License.
// The crash note (docs/plans/v0.2/step-8.md, section 4): what is known about the last stop, as one text that a person copies or saves and gives to whomever they like.
// Facts in, text out. Nothing is read, started or sent here.
//
// What never comes out: an address, a title, the name of a Profile, a Space, a SuperBoost or a file that a person named, the text of a config file or of its error
// message, the home folder and the user's name. The rule is a list of what may come out, not of what may not:
//   - a file is shown by its name only when Crescent knows that name (loader.h, kKnownFiles); any other is counted by its kind ("1 theme", "2 other files")
//   - mods, SuperBoosts and hooks are only counted: a mod's id can be the name of a person or a company
//   - a version is shown only when it looks like one, and the system only by a name that is known here
//   - a folder is shown only below the home folder, written "~", where a system keeps an app's data, and with no name in it but Crescent's and the system's own
// Every fact may be missing: the note says "not known" there, and always comes out whole.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/safe_mode.h"

namespace crescent::config {

inline constexpr size_t kCrashNoteMaxBytes = 8 * 1024;  // the bounds below keep every note under it
inline constexpr size_t kCrashNoteFiles = 5;
inline constexpr size_t kCrashNoteProblems = 10;
inline constexpr size_t kCrashNoteChanges = 10;
inline constexpr int64_t kCrashFileOldSeconds = 24 * 60 * 60;

// A time as this computer's clock shows it.
struct CrashNoteTime {
  int year = 0;
  int month = 0;  // 1 to 12
  int day = 0;
  int hour = 0;
  int minute = 0;
  bool operator==(const CrashNoteTime&) const = default;
};

struct CrashNoteProblem {
  enum class Kind { kMistake, kUnreadable, kTooLarge };
  std::string file;  // as config-status.json names it
  Kind kind = Kind::kMistake;
  size_t line = 0;    // kMistake; 0 when there is none
  size_t column = 0;
};

// Where a change of the config folder came from (step-8.md, section 1, "The source").
enum class CrashNoteSource { kFileEdit, kSettings, kSync, kApproval, kUpdate, kUndo, kSharedFile, kWhileClosed };
struct CrashNoteChange {
  CrashNoteTime when;
  CrashNoteSource source = CrashNoteSource::kFileEdit;
  std::vector<std::string> files;  // relative to the config folder, with "/"
};

struct CrashNoteFacts {
  std::optional<bool> stopped_unexpectedly;  // the run before this one; none also when there was none
  bool session_to_restore = false;           // of that run or of an earlier one
  std::optional<std::string> version;        // Crescent's
  std::optional<std::string> build;
  std::optional<std::string> chromium;
  std::optional<std::string> system;  // "macOS", "Linux", "Windows"; or as base::SysInfo names them
  std::optional<std::string> system_version;
  std::optional<std::string> architecture;
  std::optional<CrashNoteTime> now;  // a time of another year is shown with its year

  std::optional<std::vector<CrashNoteTime>> crash_files;  // the newest first
  bool crash_files_incomplete = false;                    // there may be others: nothing is said about their age then
  bool crash_files_old = false;                           // CrashFilesAreOld for the newest
  std::optional<int> early_stops;
  std::optional<bool> safe_mode;
  SafeModeReason safe_mode_reason = SafeModeReason::kNone;

  std::optional<std::vector<CrashNoteProblem>> problems;  // none also while the config folder is not read
  size_t theme_problems = 0;                              // counted with `problems`

  std::optional<int> mods;  // that are on
  std::optional<int> boosts;
  std::optional<int> hooks;
  std::optional<bool> programs;  // Run my programs

  // The newest first, from the history of the config folder (history_page.h, ChangesBeforeStart). None where none is kept.
  std::optional<std::vector<CrashNoteChange>> changes;

  std::optional<std::string> system_reports;  // the folder of the system's own reports; none where there is no such folder
  std::optional<std::string> crash_folder;

  std::string home;  // never shown: it becomes "~"
};

// The whole note, in lines, ending in a line end. At most kCrashNoteMaxBytes, UTF-8, with no control character but the line end.
std::string CrashNoteText(const CrashNoteFacts& facts);

// Whether the newest crash file is from more than a day before this start, so that the last stop may have written none.
bool CrashFilesAreOld(int64_t newest, int64_t started);

// How many mods are on, given the ids that are on in each loaded Profile that can have mods: one that is on in two Profiles is one mod. None ("not known") as long as one of
// them has not answered, and when there is no such Profile.
std::optional<int> CrashNoteModsOn(const std::vector<std::optional<std::set<std::string>>>& profiles);

// The parts, for the tests and for whoever shows one alone.
// "23 Dec 09:14", or "23 Dec 2025 09:14" when `now` is of another year or missing. "at a time that is not known" for a time that is none.
std::string CrashNoteTimeText(const CrashNoteTime& time, const std::optional<CrashNoteTime>& now);
// "rules.toml, 1 mod, 2 other files".
std::string CrashNoteFilesText(const std::vector<std::string>& files);
// "~/Library/…", or none when `folder` is not in a usual place below `home`, or has a name in it that is not Crescent's or the system's.
std::optional<std::string> CrashNoteFolderText(std::string_view folder, std::string_view home);

}  // namespace crescent::config
