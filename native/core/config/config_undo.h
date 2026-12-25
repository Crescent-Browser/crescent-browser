// Copyright 2026 Crescent Authors. MIT License.
// Undo for the config folder (v0.2 step 8, row 8.8): what putting back an older version would do, and doing it. Design: docs/plans/v0.2/step-8.md, section 2. The history it is
// made from is in config_history.h. In the browser chromium/crescent/config_history.h calls this.
//
// WHAT A CALLER DOES (Settings, row 8.10; `crescent config restore`, row 8.9)
//   1. HistoryRecorder::Record, so that what is there now is in the history: an edit that was made while Crescent was closed is then the newest change, and can be undone itself. If
//      its answer is not `recorded`, stop. In the browser it is Record(kReload). The CLI does it itself, with Record(kStart), when no browser runs with this data folder; when one runs, it
//      asks that one. Nothing is ever put over a state that is not in the history: a file that was changed since the last record is left, with a sentence that says so.
//   2. Read the history, look at the folder, PlanUndo. Show the plan, every step of it, the ones that leave a file too, and which steps bring back or take away code or a program (`runs`).
//   3. When the person says yes: open the config folder once (fs::Folder::Open, a link at its end followed), OpenConfigBackups, NoteUndo (the browser), CarryOutUndo with that very plan.
//   4. Show what CarryOutUndo says of each file. Then Record(kReload), or the reload that the watcher brings.
//   Nothing else is a caller's to do or to check. No request, no copy and no look at the file again: CarryOutUndo does all of it.
//
// THE PROMISES OF CarryOutUndo
//   * Everything is done through the handle of the config folder it is given, and each part of a path is opened below the one before without following a link. The folder must be the
//     one the plan was made from (volume and number), and config-backups in it must be the open folder that the copies go to, and no link: else nothing at all is done. Just before a file
//     goes in place, its path is opened again and must lead to the same folder.
//   * What the plan said a file can run is still so. What a command id does is in commands.jsonc and local/commands.jsonc: both are read again before each step, and when one is neither
//     what the plan saw nor what this undo made of it, nothing more is done.
//   * A file is written or taken away only while it is, byte for byte, what the plan saw. What was displaced is looked at again; if it is something else (a save at the last moment),
//     it is put back, and never over a file that has the name by then. The older version had the name for that moment, and a program may have opened it: so it is not deleted, but goes to
//     config-backups/saves/, and what that program saves later is there.
//   * The file that was there is kept: the very file, by one rename, in config-backups/replaced/<path>/<UTC time>/<name>. A program that still has it open writes into that. The folders
//     down to it are flushed before, and the last of them after; if that fails, the file is where it was. Nothing is ever deleted, but for old ones of these (see below).
//   * A new file appears in one step and only where nothing has the name. It gets 0644 and no right to run: a hook or a script that is put back does not run until the person allows it.
//     A folder that was missing is made, 0755. An existing file keeps its permission bits, and one that is read-only is left.
//   * Each file stands for itself. One that is left does not stop the others, and the answer says of each what happened.
//   * A stop at any moment leaves each file as it was or as it was to be, and the displaced one in config-backups/.
//   Where the disk cannot exchange two files, rename without replacing, or say that a folder is on it, nothing is done.
//
//   KNOWN LIMITS. config-backups is looked at once, at the start: when it is moved elsewhere after that, the copies go where it is then. A stop can leave a temporary file (".crescent-tmp-...") or an empty folder in config-backups/. A folder that a removal empties stays. Between the last look at the path
//   and the exchange, a folder above the file can be moved elsewhere: the file is then exchanged in that very folder, wherever it is. Nobody but the person can do any of that.
//
//   Of config-backups/replaced/<path>/ the newest kUndoCopiesKept stay, and every one that is younger than kUndoCopyDays days. The age of a copy counts from the last of three times: the
//   one in its name, and the times of the last change of the file's bytes and of the file. So a save through an old handle starts its days anew.
//   Only the file itself goes, and its folder when nothing else is in it. Nothing in config-backups/saves/ is ever removed.
//
// POSIX only, like the file layer. C++20, standard library only, no exceptions.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/config_history.h"
#include "native/core/fs/fs.h"

namespace crescent::config {

// ---- The plan ----

enum class UndoKind {
  kThisChange,    // each file of the change that still holds what the change made
  kBackToBefore,  // every file that is not as it was before the change
};
enum class UndoAction { kWrite, kRemove, kLeave };
enum class UndoWhy {
  kNone,
  kAlready,      // it is as it was before
  kNotInChange,  // kThisChange, for a path of `only`
  kEditedSince,  // kThisChange: it is not what the change made
  kNotRecorded,  // what is there now is not in the history yet: an undo would lose it from there
  kNotKept,      // the older version was pruned, or cannot be read
  kHeldThen,     // the older version was held
  kHeldNow,      // what is there now is held, or what the change made was: so nobody can say what would be replaced
  kMod,
  kUnknown,      // it could not be looked at
  kInTheWay,     // a folder, a file or a link is where the file or its folder would be
  kOtherCase,    // something is there whose name differs only by case, or by how a letter is put together
  kNotOurs,      // a path that the history does not keep
};
// What a step touches, by what is there now and by what would be. When it cannot be told it is the worse one: a marked step costs a look, one that is not marked can cost more.
enum class UndoRuns {
  kNothing,
  kNamesProgram,  // a data file that names a program or a mod (as program_check.h judges it), or switches a script on, or that cannot be read to tell. Every boost.toml
  kCode,          // it is code itself: anything in hooks/ and scripts/, and in a SuperBoost all but its boost.toml and its stylesheets; those too when they load something
};

struct UndoStep {
  UndoStep();
  UndoStep(const UndoStep&);
  UndoStep(UndoStep&&) noexcept;
  UndoStep& operator=(const UndoStep&);
  UndoStep& operator=(UndoStep&&) noexcept;
  ~UndoStep();

  std::string path;
  UndoAction action = UndoAction::kLeave;
  UndoWhy why = UndoWhy::kNone;  // kLeave only
  std::string sentence;          // kLeave: "rules.toml was edited since, and is left as it is."
  UndoRuns runs = UndoRuns::kNothing;
  HistoryVersion now;   // what the look found. kWrite and kRemove are for exactly this and nothing else
  HistoryVersion then;  // what an undo wants
  std::string text;     // kWrite only
};

struct UndoPlan {
  UndoPlan();
  UndoPlan(UndoPlan&&) noexcept;
  UndoPlan& operator=(UndoPlan&&) noexcept;
  ~UndoPlan();

  bool ok = false;
  std::string why;                       // when not ok, a sentence: there are no steps then
  std::optional<fs::Identity> identity;  // the config folder that was looked at
  std::vector<UndoStep> steps;           // what runs nothing, then what names a program, then code; by path in each
  // The other files that `runs` was judged by, as they were: commands.jsonc and local/commands.jsonc say what a command id does. None: it could not be looked at, and then, as for one that is
  // held, every id was taken for one that runs something. CarryOutUndo does nothing more once the state of one of these files is another, also when it can be read by then.
  std::map<std::string, std::optional<HistoryVersion>, std::less<>> judged_by;
};

// What an undo of change `n` would do to the files that `look` saw. Every file of the change is a step (kThisChange), or every file that is not as it was, or of which that cannot
// be told (kBackToBefore). With `only`, the plan is for that one path, and always has one step. Reads through `read` alone (ReadHistoryVersion of the store that `index` is from).
// `config_folder` is the folder of `look`: another one than the index's is refused, and so is a change that was made in another one.
using HistoryTextReader = std::function<HistoryText(const HistoryVersion& version)>;
UndoPlan PlanUndo(const HistoryIndex& index, uint64_t n, UndoKind kind, const std::string& config_folder, const HistoryLook& look, const HistoryTextReader& read,
                  const std::string& only = std::string());

// ---- Doing it ----

inline constexpr char kUndoBackupsFolderName[] = "config-backups";  // of the config folder; the same one that sync uses (native/core/sync/record_host.h)
inline constexpr char kUndoReplacedFolderName[] = "replaced";
inline constexpr char kUndoSavesFolderName[] = "saves";
inline constexpr size_t kUndoCopiesKept = 10;
inline constexpr int64_t kUndoCopyDays = 30;

// config-backups/ of the open config folder, made if it is missing. Not ok, with `why`: no undo is possible.
fs::Folder OpenConfigBackups(const fs::Folder& root, std::string* why);

// Moves the folder `name` out of `from`, which is the folder `place` of the open config folder `root`: itself, by one rename, to config-backups/<place>/<name>/<UTC time>/<name>, where the
// version that an approved one replaced is kept too. Empty, with where it is now, below the config folder, in *kept. Else why not, and the folder is where it was.
// `seen` is the folder that was looked at: another folder, a link or a file in its place by then is left alone.
std::string MoveFolderToConfigBackups(const fs::Folder& root, const std::string& place, const fs::Folder& from, const std::string& name, const fs::Identity& seen, int64_t now_ms,
                                      std::string* kept);

// Tells the recorder what an undo is about to write and remove. Before CarryOutUndo, on the recorder's sequence.
void NoteUndo(HistoryRecorder* recorder, const UndoPlan& plan);

enum class UndoBy {
  kPerson,       // in Settings, after a look at the plan: every step
  kCommandLine,  // `crescent config restore`: no code (kCode) and no removal. Both are left, with a sentence
};

struct UndoDone {
  UndoDone();
  UndoDone(const UndoDone&);
  UndoDone(UndoDone&&) noexcept;
  UndoDone& operator=(const UndoDone&);
  UndoDone& operator=(UndoDone&&) noexcept;
  ~UndoDone();

  enum class What { kWritten, kRemoved, kLeft };
  std::string path;
  What what = What::kLeft;
  std::string sentence;   // always for kLeft: why. For the others only when there is something to say
  std::string kept_as;    // where the file that was there is now, below the config folder. Empty when there was none, or when it is still in its place
  std::string set_aside;  // where something is, below the config folder, that is kept beside: a save of the last moment that could not go back to its place, or the older version, when it had
                          // the place for a moment and gave it back
};
// Carries out the steps of the plan, in their order, and says of each what happened: one answer for each step, also for the ones that leave a file. `now_ms`: since 1970, for the
// names of the copies.
std::vector<UndoDone> CarryOutUndo(const fs::Folder& root, const UndoPlan& plan, const fs::Folder& backups, UndoBy by, int64_t now_ms);

}  // namespace crescent::config
