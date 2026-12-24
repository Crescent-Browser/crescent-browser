// Copyright 2026 Crescent Authors. MIT License.
// The history of the config folder in the browser (docs/plans/v0.2/step-8.md, sections 1 and 2): the one recorder (native/core/config/config_history.h), and undo
// (native/core/config/config_undo.h) for Settings > Advanced > Changes. POSIX only, like the file layer: this file is not compiled on Windows.
//
// The config service (config_service.h) makes one ConfigHistory, on its file sequence, and only in a run that may change the person's files: not in safe mode, and not in a run with a
// data folder of its own on the person's own config folder. The history is of the folder and not of a window, so a private or Guest window adds nothing to it and shows nothing of it.
//
// Whoever writes a file of the config folder for the person says so, with the very bytes: the config service right after its write and before it reads the files again, so that nothing is hashed
// between its last look at a file and the rename; the writers beside it right before (NoteConfigWrite and the others below). The change is then listed as theirs. What nobody said is "a file
// edit". A note that is missing or too much changes one word in a list and nothing else.
//
// THE FOLDERS ARE COMPARED BY WHAT THEY ARE, and not by how they are written: links resolved, by volume and number, up to the root. A store that would lie in the config folder is not made, read or
// written, however the path of either leads there. The history knows the config folder by what the open folder says of itself (fs::Folder::PathNow), as `crescent config` does: another
// spelling of its path is the same folder, and a link that leads elsewhere later is another folder.
//
// ONE PROGRAM AT A TIME. `crescent config restore` records too, while no browser runs. So the lock of the data folder (fs::Folder::TryLock) is taken before the first record and kept for as long
// as this object lives. While another program has it nothing is recorded, undone or forgotten, and nothing waits: it is asked for again a little later, a few times by itself, and then with each
// later read of the files. The first record is made when the lock is there. When the data folder is replaced by another one meanwhile, the lock is not that one's: nothing is done there either.
//
// AN UNDO APPROVES NOTHING. The files are put back as an editor would, and the reload that follows judges them by the rules for any edit: the script of a SuperBoost runs only if the Profile's
// record names these very bytes, code from elsewhere whose files are not the approved ones counts as local code, a program of commands.jsonc needs "Run my programs", and a hook or a
// script that was gone comes back without the right to run.
#ifndef CRESCENT_CONFIG_HISTORY_H_
#define CRESCENT_CONFIG_HISTORY_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/sequence_checker.h"
#include "base/timer/timer.h"
#include <native/core/config/config_history.h>
#include <native/core/config/config_undo.h>
#include <native/core/config/history_page.h>
#include <native/core/fs/fs.h>

namespace crescent {

// How the recording is going, for Settings: the answer of the last look (config::HistoryRecorded).
struct ConfigHistoryState {
  ConfigHistoryState();
  ConfigHistoryState(const ConfigHistoryState&);
  ConfigHistoryState& operator=(const ConfigHistoryState&);
  ~ConfigHistoryState();
  bool operator==(const ConfigHistoryState&) const;

  bool looked = false;  // false: nothing was recorded yet in this run, and the rest says nothing
  bool recorded = false;
  std::string why;
  std::vector<std::string> not_looked_at;  // "themes/x: Permission denied", the first 20
  size_t not_looked_at_count = 0;
  size_t names_left_out = 0;
  std::string not_pruned;
  std::string not_forgotten;
  std::vector<std::string> left_alone;  // folders in the data folder that are named like an old history of Crescent's and do not have its mark
  std::string damaged;  // the name of a damaged store that was put aside in this run
  int changes = 0;      // goes up whenever there is a new change or a new beginning
};

// What the page lists.
struct ConfigHistoryRows {
  ConfigHistoryRows();
  ConfigHistoryRows(ConfigHistoryRows&&);
  ConfigHistoryRows& operator=(ConfigHistoryRows&&);
  ~ConfigHistoryRows();

  std::vector<config::HistoryRow> rows;
  bool more = false;
  std::string problem;  // why there is no list; empty when there is one, also an empty one
};
// One change as its dialog shows it.
struct ConfigHistoryChange {
  ConfigHistoryChange();
  ConfigHistoryChange(ConfigHistoryChange&&);
  ConfigHistoryChange& operator=(ConfigHistoryChange&&);
  ~ConfigHistoryChange();

  std::vector<config::HistoryBlock> files;
  std::string problem;
};
// Both read the store in `data_folder` and write nothing. They may block, and may run beside the recorder on any sequence.
ConfigHistoryRows ReadConfigHistoryRows(const base::FilePath& data_folder, size_t most);
ConfigHistoryChange ReadConfigHistoryChange(const base::FilePath& data_folder, uint64_t n);

// An undo that was planned and shown. What is carried out is this very plan.
struct ConfigUndo {
  ConfigUndo();
  ConfigUndo(ConfigUndo&&);
  ConfigUndo& operator=(ConfigUndo&&);
  ~ConfigUndo();

  config::UndoPlan plan;
  config::UndoView view;
  std::string problem;  // not empty: there is no plan, and this says why
  // What it was planned from: the change, as its line in the index, and which store that was.
  uint64_t n = 0;
  std::string change;
  std::optional<fs::Identity> store;
  int forgets = 0;  // how often "Forget history" was asked for before it
};
struct ConfigUndoResult {
  ConfigUndoResult();
  ConfigUndoResult(ConfigUndoResult&&);
  ConfigUndoResult& operator=(ConfigUndoResult&&);
  ~ConfigUndoResult();

  std::string summary;
  std::vector<std::string> lines;  // one for each file; before them, when it is so, that the undo could not be written into the history
};

// Names of one folder that a writer beside the service replaces: files, folders and links together.
inline constexpr size_t kMaxNotedEntries = 5000;

class ConfigHistory {
 public:
  using Tell = base::RepeatingCallback<void(ConfigHistoryState)>;

  // `tell` hears of every state that is not the one before. `persons_folder`: WhyNone.
  ConfigHistory(const base::FilePath& data_folder, const base::FilePath& config_folder, const base::FilePath& persons_folder, Tell tell);
  ConfigHistory(const ConfigHistory&) = delete;
  ConfigHistory& operator=(const ConfigHistory&) = delete;
  ~ConfigHistory();

  // Why a run with these folders has no history, or null: not Possible, or the config folder is `persons_folder`. That is the one of the person's own browser, in a run with a data folder of
  // its own, which leaves it alone; empty in that browser itself. Blocks; asked again each time the config folder is resolved, for a link can lead there later.
  static const char* WhyNone(const base::FilePath& data_folder, const base::FilePath& config_folder, const base::FilePath& persons_folder);
  // Whether these two can have a history. Not when one is not named, and not when the store would lie in the config folder, or that cannot be told: nothing is written
  // there. Either folder may not be there yet. Blocks.
  static bool Possible(const base::FilePath& data_folder, const base::FilePath& config_folder);
  // Whether the two are one folder, there or to be made. Also true when that cannot be told. Blocks.
  static bool SameFolder(const base::FilePath& a, const base::FilePath& b);

  // From now until it goes this is the history that NoteConfigWrite and the others below find on this sequence.
  void ServeThisSequence();

  // The first record of this run: what changed while Crescent was closed, and then, as a change of its own, what the migrations of this start did. They ran before this on another thread.
  // `migrated`: each file they changed, with its text from before and from after; `migrated_folder`: the folder they did it in (fs::FolderIdentity). These are kept until the text from
  // before is written down, and are used in that folder only.
  void Start(std::map<std::string, std::pair<std::string, std::string>> migrated, std::string migrated_folder);
  // Records what is there now. What nobody noted is a file edit.
  void Record();
  void NoteWrite(const std::string& path, const std::optional<std::string>& bytes, config::HistorySource source);
  void NoteMod(const std::string& id, config::HistorySource source);
  void DropNote(const std::string& path);

  // Records what is there now, and says what an undo would do. With no record there is no plan.
  ConfigUndo Plan(uint64_t n, config::UndoKind kind);
  // The person said yes to `undo`. Nothing is written when "Forget history" was asked for since, also in vain, when the store is another one by now, the change is not in it any more, or nothing
  // can be recorded. Records what it did, and says when that failed. The caller reads the files again after it.
  ConfigUndoResult CarryOut(const ConfigUndo& undo);
  // "Forget history". Empty when it is done; else why some of it is still there.
  std::string Forget();

  // The files at and below `path` as they are on the disk, relative to the config folder. No link below that folder is followed, and at most kMaxNotedEntries names are listed.
  std::vector<std::string> FilesBelow(const std::string& path) const;

 private:
  // Finds where the config folder is now. When that is another folder than before, the recorder is a new one, and its history begins with a new base. Not null: why there is no history here.
  const char* Resolve();
  // False: another program has it. Then it is tried again.
  bool TakeLock();
  // Whether the path of the data folder still leads to the folder whose lock this has. The store is reached by that path.
  bool HoldsDataFolder() const;
  // Nothing is recorded now, and the page says why.
  void Refuse(std::string why);
  void Take(config::HistoryRecorded recorded);
  // Why `undo` cannot be carried out any more, or empty.
  std::string WhyNotNow(const ConfigUndo& undo);

  const base::FilePath data_folder_;
  const base::FilePath config_folder_;  // as it was given; it may be a link
  const base::FilePath persons_folder_;
  const Tell tell_;
  base::FilePath real_folder_;  // where that leads, asked of the open folder (PathNow): what the store and the undo know the folder by, as the `crescent` tool gives it too
  std::optional<config::HistoryRecorder> recorder_;  // of these two folders; none before the first record
  fs::Folder locked_;     // the data folder, once this has its lock
  bool started_ = false;  // the first record is made
  std::map<std::string, std::pair<std::string, std::string>> migrated_;  // until the text from before is written down
  std::string migrated_folder_;
  int forgets_ = 0;
  int lock_tries_ = 0;
  base::OneShotTimer lock_timer_;  // the next try
  ConfigHistoryState state_;
  ConfigHistoryState told_;
  bool serves_ = false;
  SEQUENCE_CHECKER(sequence_checker_);
};

// ---- For the writers outside the config service that run on its file sequence (theme sync, an approval) ----
// They do nothing where no history is recorded. Each gives the paths it made a note of; DropConfigNotes takes these back when the write was not made.

// `path` is about to hold `bytes`. None: it is about to go; a file that is not there gets no note.
std::vector<std::string> NoteConfigWrite(const std::string& path, const std::optional<std::string>& bytes, config::HistorySource source);
// The folder or file `path` is about to hold exactly `files` (paths below the config folder, with their bytes): whatever else is there goes.
std::vector<std::string> NoteConfigReplace(const std::string& path, const std::map<std::string, std::string>& files, config::HistorySource source);
void DropConfigNotes(const std::vector<std::string>& paths);
// mods/<id> was just put in place. A mod has no text in the history, only that it changed.
void NoteConfigMod(const std::string& id, config::HistorySource source);

}  // namespace crescent

#endif  // CRESCENT_CONFIG_HISTORY_H_
