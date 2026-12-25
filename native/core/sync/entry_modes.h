// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of modes/ (docs/plans/v0.2/entry-sync.md, row 7): one `cfg.mode.<id>` for each modes/<id>.toml, whose value is the whole file. Every other file of the config folder has many
// entries. Here there are many files with one each, so what can go wrong with a file is held by that mode alone: a link, a file that does not parse, a name in capital letters, a write that is
// not finished.
//
// The files are found in two ways that are compared. The names of the folder say what is there, and each mode that the vault or the notes know is looked up by its name as well. On a disk that
// does not tell capital letters apart, "Focus.toml" is found as focus.toml, and is no mode: nothing is written over it, and the mode is not taken for gone.
//
// That modes/ itself is missing is no answer about any mode, once this computer had one: a checkout, a tool for dotfiles or a slow disk can take it away for a moment. Nothing is planned
// then (EntryHost). A new modes/ is made only for the first mode of a computer.
//
// A mode that arrives starts nothing. The format has no program, no command, no hook, no key and no script (modes_map.h), and which mode is on is not in any file and does not travel. What
// may travel is held to that at both ends: only the settings that sync, rules, and widgets that are a mod's line or hidden (EntryMayTravel), and nothing that the reader leaves out, so a field
// that a later version would run is held here.
//
// POSIX only, like entry_files.h, which does the work for each file.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/links_map.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_files.h"

namespace crescent::sync {

// What the passes, the browser and the notes' callers call all modes together, in the place of a file's name.
inline constexpr char kEntryModesFile[] = "modes";
// "focus" of "modes/focus.toml"; empty for what is no mode's file.
std::string EntryModeId(const std::string& file);
// The name of a file of the config folder as it may be shown: a mode's holds its id (config::IdWithoutSecret).
std::string EntryFileShown(const std::string& file);

// All modes, for EntryHost: whose keys these are, and which records can be used. It reads and edits no text.
std::unique_ptr<EntryAdapter> MakeModesAdapter(config::PatternNormalizer normalizer);
// One mode, modes/<id>.toml.
std::unique_ptr<EntryAdapter> MakeModeAdapter(const std::string& id, config::PatternNormalizer normalizer);

// Each file as it was read, by its name below the config folder, also one that is not there and that the vault or the notes know.
using EntryModeFiles = std::map<std::string, EntryFile>;
// What the caller does for each file. `file`: "modes/focus.toml".
struct EntryModeHands {
  EntryModeHands();
  EntryModeHands(const EntryModeHands&);
  EntryModeHands& operator=(const EntryModeHands&);
  ~EntryModeHands();

  std::function<bool(const std::string& file)> keep_copy;
  std::function<bool(const fs::Folder& modes, const std::string& file, const std::string& name, EntryAside what)> set_aside;  // `name` is in `modes`, the open folder
  SaveEntryNotes save_notes;
  std::function<bool()> still_wanted;  // may be empty
  MarkEntryFolder mark;                // may be empty. The marker is the config folder's
};

// All modes together. `state`: kNotThere when there is no modes/, kNotPlain when that is a link or a file, kUnreadable when it cannot be read; else kReady, with every mode in `listing` and
// what the quiet time compares in `text`. A mode of which nothing can be said has no value, and the reason. `row_keys`: of every row of the vault.
EntryFile ReadModeFiles(const fs::Folder& config, const config::PatternNormalizer& normalizer, const EntryNotes& notes, const std::vector<std::string>& row_keys, EntryModeFiles* files);

// SettleEntryFile for each mode with an intent. False: nothing may be planned for any mode, because there is no modes/ to look into or the notes could not be saved. An intent that cannot be
// settled stays, and holds its own mode (kEntryUnsettled). When another folder has the place of the modes/ it was begun in, what became of the write cannot be known, and it is not waited for: the
// config folder is the same one. The mode is unsure then, so it is asked about where it differs, and a file the write left is kept.
bool SettleModeFiles(const fs::Folder& config, const std::string& config_folder, const crescent_crypto* crypto, const config::PatternNormalizer& normalizer, const EntryModeHands& hands, EntryNotes* notes);

// WritableEntrySteps for the modes.
std::vector<EntryStep> WritableModeSteps(const crescent_crypto* crypto, const config::PatternNormalizer& normalizer, const EntryFile& seen, const EntryModeFiles& files, std::vector<EntryStep> steps,
                                         std::map<std::string, std::string>* held);

struct EntryModesWritten {
  EntryWriteResult result;                        // all together: kWritten when one was, and `text` for the quiet time
  std::map<std::string, EntryWriteResult> files;  // each one that was tried; for one that is gone `text` is empty. After a save of the notes that failed nothing more is tried
};
// WriteEntryFile or RemoveEntryFile for each mode that changes, one after another: what goes first, so that there is room for what comes.
EntryModesWritten WriteModeFiles(const fs::Folder& config, const std::string& config_folder, const crescent_crypto* crypto, const config::PatternNormalizer& normalizer, const EntryFile& seen,
                                 const EntryModeFiles& files, const std::vector<EntryStep>& steps, const EntryModeHands& hands, EntryNotes* notes);

// Whether the mode of `step`, and of `adapter` (MakeModeAdapter), still is what the step was made from, in the very modes/ of that read (EntryFile::modes).
bool ModeStillAsPlanned(const fs::Folder& config, const crescent_crypto* crypto, const EntryAdapter& adapter, const std::optional<fs::Identity>& modes, const EntryStep& step);

}  // namespace crescent::sync
