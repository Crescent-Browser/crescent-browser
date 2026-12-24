// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's access to the config folder (docs/plans/v0.2/entry-sync.md, section 3): ConfigService::ReadEntries and WriteEntries, what they answer, and the work behind them, which is
// native/core/sync/entry_files.h with the copy in config-backups/ (config_sync_files.h). POSIX only: this file is not in the Windows build. Nothing calls it yet.
//
// The notes are one file, and that file is what counts: every call reads it, on the config folder's own file sequence, where Settings' writes run too. No caller holds notes that a call uses,
// so a read that was asked for before the answer to a write arrived has the notes of after that write, and what was planned from older notes is not written. A change that arrives this way is read like an edit of the person's; it runs no hook and no template
// by itself, and none of the settings that sync changes what those look at (config_entries_smoke).
#ifndef CRESCENT_CONFIG_ENTRIES_H_
#define CRESCENT_CONFIG_ENTRIES_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include <native/core/sync/entry_adapter.h>
#include <native/core/sync/entry_files.h>
#include <native/core/sync/entry_sync.h>

namespace crescent {

// What the caller knows beside the notes, which tells notes that are missing or old from new ones (sync::CheckEntryNotes).
struct ConfigEntriesKnown {
  ConfigEntriesKnown();
  ConfigEntriesKnown(const ConfigEntriesKnown&);
  ConfigEntriesKnown(ConfigEntriesKnown&&);
  ConfigEntriesKnown& operator=(const ConfigEntriesKnown&);
  ConfigEntriesKnown& operator=(ConfigEntriesKnown&&);
  ~ConfigEntriesKnown();

  // From the Profile's preferences: `id` and `count` of the notes of the last answer, whichever call it was to. For the same id the count never goes back.
  std::optional<sync::EntryCheckpoint> checkpoint;
  // The keys of every `cfg.` row the vault has here, and of every command of this computer's for one that waits; none while that is not known.
  std::optional<std::vector<std::string>> rows;
};

struct ConfigEntriesRead {
  ConfigEntriesRead();
  ConfigEntriesRead(const ConfigEntriesRead&);
  ConfigEntriesRead(ConfigEntriesRead&&);
  ConfigEntriesRead& operator=(const ConfigEntriesRead&);
  ConfigEntriesRead& operator=(ConfigEntriesRead&&);
  ~ConfigEntriesRead();

  std::string problem;     // why the folder, the file or the notes are left alone, as a sentence; empty when it was read
  bool settled = false;    // false: nothing may be planned for this file now
  bool notes_lost = false;  // the notes were missing or old: every difference is asked now, and the person should hear why
  std::string set_aside;   // a sentence for the person when a save of theirs was moved into config-backups/saves/: where it is, and why
  sync::EntryFile file;
  sync::EntryNotes notes;  // as they are on the disk now, unless there is a problem
};
// What a change of the notes left on the disk.
struct ConfigEntryNotes {
  ConfigEntryNotes();
  ConfigEntryNotes(const ConfigEntryNotes&);
  ConfigEntryNotes(ConfigEntryNotes&&);
  ConfigEntryNotes& operator=(const ConfigEntryNotes&);
  ConfigEntryNotes& operator=(ConfigEntryNotes&&);
  ~ConfigEntryNotes();

  std::string problem;  // why the change was not made, or may not have been; nothing that depends on it may be done then
  sync::EntryNotes notes;
};
struct ConfigEntriesWritten {
  ConfigEntriesWritten();
  ConfigEntriesWritten(const ConfigEntriesWritten&);
  ConfigEntriesWritten(ConfigEntriesWritten&&);
  ConfigEntriesWritten& operator=(const ConfigEntriesWritten&);
  ConfigEntriesWritten& operator=(ConfigEntriesWritten&&);
  ~ConfigEntriesWritten();

  std::string problem;
  std::string set_aside;  // as for a read
  sync::EntryWriteResult result;
  sync::EntryNotes notes;
};

// The adapter of a config file whose entries sync; null for every other file.
std::unique_ptr<sync::EntryAdapter> ConfigEntryAdapter(const std::string& file);

// The work of ConfigService::ReadEntries, WriteEntries and ChangeEntryNotes, without its checks of the folder. Blocking. `notes_file` is in a folder of the browser's own, which is there. A
// file that is not there, or is older than the checkpoint, is lost notes (or the first use); one that is damaged, of a later version or cannot be read is a problem, and nothing is done.
// Notes that were bound to another folder are not used, and neither is the intent of one: `settled` is false until sync::BindEntryNotes (through ChangeConfigEntryNotes) has taken them to this
// one. An intent waits, too, for as long as its folder is not there: it may be on a disk that comes back, with a save of the person's in it.
ConfigEntriesRead ReadConfigEntries(const base::FilePath& config_folder, const std::string& file, const base::FilePath& notes_file, const ConfigEntriesKnown& known);
// `read`: what the steps were planned from, its file and its notes. When the notes are others by now, or another folder is at the path, nothing is written and the outcome is kChanged. The
// notes of the steps are taken over (NoteEntryPlan) and saved first, also when no step changes the file.
ConfigEntriesWritten WriteConfigEntries(const base::FilePath& config_folder,
                                        const std::string& file,
                                        const base::FilePath& notes_file,
                                        const ConfigEntriesRead& read,
                                        const std::vector<sync::EntryStep>& steps);
// For a command that is about to be made or was answered, an answer of the person's, or another vault. Notes that are not the ones of the checkpoint are not changed: ReadConfigEntries
// comes first.
ConfigEntryNotes ChangeConfigEntryNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, base::OnceCallback<void(sync::EntryNotes* notes)> change);

}  // namespace crescent

#endif  // CRESCENT_CONFIG_ENTRIES_H_
