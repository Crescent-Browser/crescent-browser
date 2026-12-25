// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's access to the config folder (docs/plans/v0.2/entry-sync.md, section 3): ConfigService::ReadEntries, WriteEntries and NoteEntrySend, what they answer, and the work behind them, which is
// native/core/sync/entry_files.h with the copy in config-backups/ (config_sync_files.h). POSIX only: this file is not in the Windows build. Its one caller is entry_sync_host.h.
//
// The notes are one file, and that file is what counts: every call reads it, on the config folder's own file sequence, where Settings' writes run too. No caller holds notes that a call uses,
// so a read that was asked for before the answer to a write arrived has the notes of after that write, and what was planned from older notes is not written. A change that arrives this way is read like an edit of the person's; it runs no hook and no template
// by itself, and none of the settings that sync changes what those look at (config_entries_smoke).
#ifndef CRESCENT_CONFIG_ENTRIES_H_
#define CRESCENT_CONFIG_ENTRIES_H_

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include <native/core/fs/fs.h>
#include <native/core/sync/entry_adapter.h>
#include <native/core/sync/entry_files.h>
#include <native/core/sync/entry_modes.h>
#include <native/core/sync/entry_sync.h>
#include <native/core/sync/entry_tables.h>

class PrefService;

namespace crescent {

namespace sync {
struct EntryNoteChange;  // native/core/sync/entry_host.h
}
class ConfigSaves;  // crescent/config_sync_files.h

// One for each pass, shared by the UI sequence, the config folder's file sequence and the vault's. Set when the pass is given up or its ground is gone (the switch, the Hub, the account link, no
// answer for too long, the end of the browser). It is looked at again right before each thing that lasts: a file is not exchanged and a command not made once it is set, also when the task was
// posted before.
using ConfigEntriesCancel = base::RefCountedData<std::atomic<bool>>;

// Whose notes the caller takes them for.
struct ConfigEntriesPlace {
  ConfigEntriesPlace();
  ConfigEntriesPlace(const ConfigEntriesPlace&);
  ConfigEntriesPlace(ConfigEntriesPlace&&);
  ConfigEntriesPlace& operator=(const ConfigEntriesPlace&);
  ConfigEntriesPlace& operator=(ConfigEntriesPlace&&);
  ~ConfigEntriesPlace();

  std::string vault, device;
  std::vector<std::string> told;  // files in another config folder that the person was told of (ConfigEntriesRead::tell)
};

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
  // Binds the notes to this vault, device and config folder, and compares and renews the folder's marker (sync::PrepareEntryNotes). None: the notes are used only where they are.
  std::optional<ConfigEntriesPlace> place;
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
  bool folder_changed = false;  // the same, because the config folder is another one, or an older copy
  // With `place`. Files that a write cut short may have left in another config folder, and that nobody was told of: nothing else was done, since the notes are the last to know them.
  std::vector<std::string> tell;
  std::vector<std::string> left;   // those of ConfigEntriesPlace::told that may be there still
  std::vector<std::string> saves;  // the person's saves that are not in place, the newest first (ConfigSaves), also with a problem
  std::string set_aside;   // a sentence for the person when a save of theirs was moved into config-backups/saves/: where it is, and why
  sync::EntryFile file;
  sync::EntryModeFiles modes;  // each mode, when all of them were asked for (sync::kEntryModesFile)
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

  std::string problem;   // why the change was not made, or may not have been; nothing that depends on it may be done then
  bool changed = false;  // NoteConfigEntrySend: the setting, the folder or its marker is not as it was at the read any more, or the pass was given up. Nothing was noted: make no command
  sync::EntryNotes notes;  // as they are on the disk now. Empty with a problem and with `changed`: nobody may take the checkpoint from notes that were not checked
  sync::EntryCommands commands;  // ConfigService::NoteEntrySend: what the file was read with, for ConfigEntryStillSends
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
  std::map<std::string, sync::EntryWriteResult> files;  // of the modes: each file that was tried (sync::EntryModesWritten)
  sync::EntryNotes notes;  // as they are on the disk now. Empty when they are not the ones of the read: those were not checked
};

// The adapter of a config file whose entries sync; null for every other file. Of sync::kEntryModesFile the one of all modes, and of `modes/<id>.toml` that mode's. `commands`: those of this computer
// now, which menus.toml and layout.toml are read with. commands.jsonc takes the local ones (`local`) from it, for the limit of both files; no other file needs them.
std::unique_ptr<sync::EntryAdapter> ConfigEntryAdapter(const std::string& file, sync::EntryCommands commands = {});

// Whether what an entry of `file` may do is decided by the commands of this computer. Then no command for one is made once the files of the commands are others than the ones it was read with.
bool ReadWithCommands(const std::string& file);

// The notes' file, in the user data directory, and what Local State (kEntrySyncPref) keeps of them: none when there is nothing that can be read.
inline constexpr char kEntryNotesFileName[] = "Crescent Entry Sync.json";
std::optional<sync::EntryCheckpoint> ReadEntryCheckpoint(const PrefService* local_state);
// The nodes of menus.toml that came from another computer (sync::ArrivedMenuNodes), by the notes on the disk. All of them when the notes are not there although there were some, are damaged, older
// than the checkpoint or of a later version, or cannot be read. None before the first use. `shared` and `local`: the two files as they are in use. Blocking.
std::set<std::string> ArrivedConfigMenuNodes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, const config::Value& shared, const config::Value& local);

// The work of ConfigService::ReadEntries, WriteEntries, NoteEntrySend and ChangeEntryNotes, without its checks of the folder. Blocking. `notes_file` is in a folder of the browser's own, which is there. A
// file that is not there, or is older than the checkpoint, is lost notes (or the first use); one that is damaged, of a later version or cannot be read is a problem, and nothing is done.
// Notes that were bound to another folder are not used, and neither is the intent of one: `settled` is false until sync::BindEntryNotes (through ChangeConfigEntryNotes) has taken them to this
// one. An intent waits, too, for as long as its folder is not there, or another one is in its place (sync::EntryIntentIsHere): it may be on a disk that comes back, with a save of the person's
// in it. That is a problem, and nothing is changed: not the notes, and not the folder that is there. With `known.place` the rows have to be known as well. `saves` keeps the list of the saves.
// `cancel` is asked right before settling exchanges the files; once it is set, the write that was cut short is settled another time.
// With sync::kEntryModesFile as `file` it is all of that for every mode at once, here and in WriteConfigEntries: `modes` has each file, and what cannot be told of one holds that one alone.
ConfigEntriesRead ReadConfigEntries(const base::FilePath& config_folder, const std::string& file, const base::FilePath& notes_file, const ConfigEntriesKnown& known, ConfigSaves* saves,
                                    const ConfigEntriesCancel* cancel = nullptr, const sync::EntryCommands& commands = {});
// `read`: what the steps were planned from, its file and its notes. When the notes are others by now, or another folder is at the path, nothing is written and the outcome is kChanged. The
// notes of the steps are taken over (NoteEntryPlan) and saved first, also when no step changes the file. A change that cannot be written is left out before that (sync::WritableEntrySteps) and is in
// `result.held`, so that one that is held for good does not renew the notes and the marker at every pass. When a base moves, the folder's marker is renewed too, so that an older copy of the
// folder is known as one later: before those notes for what is in step already (sync::EntryBasesMove), and after the file for what is written into it (sync::MarkEntryFolder). Once `cancel` is
// set (it may be null) nothing is noted or written: it is asked at the start and right before the exchange.
ConfigEntriesWritten WriteConfigEntries(const base::FilePath& config_folder,
                                        const std::string& file,
                                        const base::FilePath& notes_file,
                                        const ConfigEntriesRead& read,
                                        const std::vector<sync::EntryStep>& steps,
                                        const ConfigEntriesCancel* cancel,
                                        const sync::EntryCommands& commands = {});
// Right before each command: notes that it is about to be made (sync::EntryNoteChange::kSend), when `file` still says what the step was made from, in the folder it was read from
// (sync::EntrySendHolds). Only then there is an attempt to make the command with. `modes_from`, for a mode, whose `file` is its own one: the modes/ of that read (sync::EntryFile::modes).
ConfigEntryNotes NoteConfigEntrySend(const base::FilePath& config_folder,
                                     const std::string& file,
                                     const base::FilePath& notes_file,
                                     const std::optional<sync::EntryCheckpoint>& checkpoint,
                                     const std::optional<fs::Identity>& read_from,
                                     const sync::EntryNoteChange& change,
                                     const ConfigEntriesCancel* cancel,
                                     const sync::EntryCommands& commands = {},
                                     const std::optional<fs::Identity>& modes_from = std::nullopt);
// The same look once more (sync::EntryLastLook), for the vault, which asks it on its own sequence after it has pulled and right before it makes and sends the command. False once `cancel` is set, too.
// For a file that is read with the commands (ReadWithCommands) it is false, too, when commands.jsonc or local/commands.jsonc is another one by now than `commands` says: what an entry starts may be
// another thing, and the next pass looks at it again. It opens the folder and reads the file each time, and waits for no other sequence. Never on the UI thread.
std::function<bool()> ConfigEntryStillSends(const base::FilePath& config_folder,
                                            const std::string& file,
                                            const std::optional<fs::Identity>& read_from,
                                            const sync::RecordMarker& marker,
                                            const sync::EntryStep& step,
                                            scoped_refptr<ConfigEntriesCancel> cancel,
                                            sync::EntryCommands commands = {},
                                            const std::optional<fs::Identity>& modes_from = std::nullopt);
// For a command that was answered, or another vault. Notes that are not the ones of the checkpoint are not changed: ReadConfigEntries
// comes first.
ConfigEntryNotes ChangeConfigEntryNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, base::OnceCallback<void(sync::EntryNotes* notes)> change);

}  // namespace crescent

#endif  // CRESCENT_CONFIG_ENTRIES_H_
