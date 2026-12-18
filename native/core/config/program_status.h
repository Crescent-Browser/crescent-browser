// Copyright 2026 Crescent Authors. MIT License.
// What config-status.json says about the programs Crescent runs for the person (docs/plans/v0.2/files-and-rules.md 0.5, "Status"): one item for each declared
// program. It is the shape of the hooks section, kept apart from program_rules.h so that the status document (loader.h) can hold it.
//
// The `run` entries and `run` steps of commands.jsonc declare programs; with none declared the list is empty and the document leaves the key out.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "native/core/config/hooks.h"

namespace crescent::config {

struct ProgramEntry {
  std::string kind;     // "command", "provider", "live_folder" or "widget" (ScriptKindName)
  std::string id;       // the entry's id
  std::string file;     // the file that declares it, with local/ when it is the twin: "commands.jsonc"
  std::string program;  // argv[0] as written
  std::string skipped;  // why it does not run; empty when it does
  std::optional<HookRun> last_run;
  // "printed more than 64 KiB" when the last run printed more than its kind keeps (ProgramOverLimitText), whatever its exit; else empty.
  std::string over_limit;
  // The program's full path as the places resolve it now ("scripts/note.sh" is <config folder>/scripts/note.sh; `{path:tools}/run` is wherever local/paths.toml puts
  // `tools`). Whoever declares the entry fills it. It is not written to config-status.json.
  std::string resolved;
  // `resolved` with every link followed (the real path of the file), looked at when the status is written, on the file sequence: a link to a folder can be pointed
  // elsewhere while the written path stays the same. It ties a run to the entry that declares it (LastRunIsOf). Empty: it could not be worked out, and then no run is
  // shown for the entry.
  std::string real;
  bool operator==(const ProgramEntry&) const = default;
};

// The last run of a program, as the runner tells it: what it was asked to run (the same four words an entry has) and how it ended.
struct ProgramLastRun {
  std::string kind;
  std::string id;
  std::string file;      // the file that declared it, as ProgramEntry::file says it
  std::string program;   // argv[0] as it was given
  std::string resolved;  // the full path of the file that was run, as it was named
  std::string real;      // the real path of that file at the moment it was started (every link followed). Empty: it could not be worked out
  HookRun run;
  std::string over_limit;  // as ProgramEntry::over_limit
  bool operator==(const ProgramLastRun&) const = default;
};

// Whether `last` is a run of the program `entry` declares now: the same kind and id, declared in the same file, and the same real path (known on both sides: if either is
// empty, no run is shown). A `local/` entry that replaces a shared one with another program is a different program, so what the shared one last did is not its last run;
// nor is a `scripts/` folder link that was pointed at another folder between two runs (the written path is the same, the file is not). The program as it is written is not
// compared: the same file named another way (`scripts/a.sh`, then its full path) is the same program.
bool LastRunIsOf(const ProgramLastRun& last, const ProgramEntry& entry);

// The value of "programs": an array, one item for each entry, indented to sit in the status document.
std::string BuildProgramsJson(const std::vector<ProgramEntry>& programs);

// One Live Folder that a person's program fills (live_folders_map.h), as config-status.json tells it under "liveFolders". The program itself is also listed in "programs"
// with kind "live_folder", which has the exit code and the last line it wrote to stderr; this says what came of the run.
struct LiveFolderStatus {
  std::string id;          // the entry's id: "review" for [live.review]
  std::string profile;     // the name of the Profile the folder is in (the same entry may fill a folder in each Profile that has the Space); empty for an entry with no Profile to speak of
  std::string last_run;    // when the program last ended (ISO 8601); empty when it has not run
  std::string last_ok;     // when a run last gave a list the folder was filled from; empty when none did
  int items = 0;           // how many items the folder was last filled with
  int skipped = 0;         // how many items of that last answer were left out because they were not a page address
  std::string problem;     // why the folder does not update ("no Space named Work in this Profile"); empty when it does
  bool operator==(const LiveFolderStatus&) const = default;
};

// The value of "liveFolders": an array, one item for each entry, indented to sit in the status document. "lastRun" and "lastOk" are left out when empty, "profile" and
// "problem" likewise.
std::string BuildLiveFoldersJson(const std::vector<LiveFolderStatus>& folders);

}  // namespace crescent::config
