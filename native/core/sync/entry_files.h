// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's files (docs/plans/v0.2/entry-sync.md, section 3): reading a config file for the plan, writing what the plan takes into it, and putting right a write that was cut short.
// A file is replaced by fs::PublishFile only: a save made between the look and the write stays, and a file that was swapped for a link is never followed. What is about to happen is in
// the notes before it happens, so a stop at any moment is settled from that record and never from a guess about the files. POSIX only, like the file layer.
//
// A file that had the config file's name is never removed here, whatever it holds: an editor that opened it can still write into it. It is moved, as the same file, to the caller's copies.
// Nothing is written on a volume that cannot swap two files, rename without replacing, or flush a folder: there no order of steps is safe against a stop.
//
// `folder` holds the file, and an adapter's name is the path below the config folder: for a mode (entry_modes.h, which calls these for each of them) it is modes/.
//
// The order for one file, by the caller, on the config folder's own file sequence: SettleEntryFile, ReadEntryFile, PlanEntries, NoteEntryPlan and save, WriteEntryFile. A take whose row has
// another journal number by the time of the write than the step has (EntryStep::record_seq) is dropped by the caller, and the file planned again.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "native/core/fs/fs.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_sync.h"

namespace crescent::sync {

enum class EntryFileState {
  kReady,
  kNotThere,      // nothing has the name: a file without entries
  kNotPlain,      // a link (also one that leads nowhere), a folder, a file with a second name, another user's
  kUnreadable,    // the file system failed: it is not known what is there
  kTooLarge,
  kDoesNotParse,
};
struct EntryFile {
  EntryFileState state = EntryFileState::kUnreadable;
  std::string text;      // kReady
  bool writable = true;  // the owner may write to it
  EntryListing listing;
  std::optional<fs::Identity> folder;  // the folder it was read from: a plan is written into no other, also when that one has the same path
  std::optional<fs::Identity> modes;   // of all modes together (entry_modes.h): modes/, as `folder` is the config folder; none: it was not there
  bool Usable() const { return state == EntryFileState::kReady || state == EntryFileState::kNotThere; }  // EntryPlanInput::usable, together with the quiet time
};
EntryFile ReadEntryFile(const fs::Folder& folder, const EntryAdapter& adapter);
// The steps, with the ones that cannot be written doing nothing: the trial that WriteEntryFile makes, without a write. `held` gets those, by row key, with the reason. A caller does this before
// it notes anything, so that a change that is held for good does not renew the folder's marker and the notes at every pass.
std::vector<EntryStep> WritableEntrySteps(const crescent_crypto* crypto, const EntryAdapter& adapter, const EntryFile& seen, std::vector<EntryStep> steps, std::map<std::string, std::string>* held);
// Whether the entry of a kSend or kSendDeletion still is in `now` what it was in the file that the step was made from: the same value, or still absent. What the rest of the file says does
// not matter. Asked right before each command: what was edited or undone since is not published.
bool EntryStillAsPlanned(const crescent_crypto* crypto, const EntryFile& now, const EntryStep& step);

enum class EntryWrite {
  kWritten,
  kNothing,     // no step changes this file, or none could be made (`held`)
  kChanged,     // the file, or the folder, is not the one that was read: plan again
  kNotPlain,    // it is a link or the like by now, or was when it was read
  kReadOnly,    // when it was read, or by the last look before the exchange
  kNoCopy,      // the old file could not be kept
  kNotNoted,    // the notes could not be saved
  kNoExchange,  // this volume cannot swap two files at once, or give a new file its name in one step, and there is no other safe way
  kNoFlush,     // this volume cannot say when a new name is on the disk, so a stop could bring the old text back under the new notes
  kUnsettled,   // an earlier write of this file is not settled yet
  kFailed,
};
struct EntryWriteResult {
  EntryWrite outcome = EntryWrite::kFailed;
  std::map<std::string, std::string> held;  // by row key: entries that could not be changed, with the reason (kEntryNotEditable, or what the reader says of the entry with this computer's commands)
  bool settled = true;                      // false: the notes still have the intent, and SettleEntryFile has to be called before the next plan
  std::string detail;                       // for a log: the step that failed
  std::string text;                         // kWritten: what the file holds now, for the caller's quiet time and for the history of the config files
  bool removed = false;                     // kWritten by RemoveEntryFile: there is no file now
};
// `notes` change only when a save said that it was done. After one that failed the disk may hold either: read them again before the next step.
// The save raises `count` in what it is given, and a file that was saved has that.
using SaveEntryNotes = std::function<bool(EntryNotes* notes)>;
// Moves the entry `name` out of the config folder and into the copies, by a rename: the same file, whatever it is by now. False: it is where it was.
enum class EntryAside {
  kReplaced,  // it had the name before or for a moment, and is not needed: kept for some time, for an editor that still writes into it
  kSave,      // a save of the person's that is not in place: kept for good, and the person is told
};
using SetEntryAside = std::function<bool(const std::string& name, EntryAside what)>;
// Renews the folder's marker (NextEntryMarker) and puts the new one into `next`, the notes that are saved right after it. Called only when these have other bases, and only once the file has its new
// text and the folder is flushed: the marker comes last, so a backup made in between has the new settings with the old marker, and is asked about when it is put back. The other way round it would
// have the old settings with the new marker, and pass for the folder as it is. False: not renewed; the intent stays, and SettleEntryFile does it the next time.
using MarkEntryFolder = std::function<bool(EntryNotes* next)>;

// The notes on the disk, one file, for the one place that keeps them. It is written whole beside its name, flushed, given the name, and then the folder is flushed. A file that is not
// there gives empty notes and kOk. False: not saved, or not known to be; the file is whole all the same, with the old notes or the new ones.
EntryNotesRead ReadEntryNotesFile(const fs::Folder& folder, const std::string& name, EntryNotes* notes);
// `notes->count` is one more after a save that was done. A volume that cannot flush a folder saves nothing: entry sync does not run with its notes there.
bool SaveEntryNotesFile(const fs::Folder& folder, const std::string& name, EntryNotes* notes);

// Carries out the kTake and kRemove steps of this file (others are ignored). `seen`: the read the plan was made from. `keep_copy` keeps a copy of the file as it is now (config-backups/)
// and is called before anything is written; false stops the write. The new text is read back by the adapter first: every entry that changes must have its record's version, every other
// one the version it had, and there may be no new warning and no entry that is held back for it. An entry that fails this is left out, and the others are written. When a save at the last moment made it take the exchange back, what is left beside the file is settled at once (SettleEntryFile).
// `config_folder`: the path `folder` was opened by, as BindEntryNotes gets it. The intent keeps it. `still_wanted` (may be empty) is asked right before the file is exchanged; false: nothing is
// written, the outcome is kChanged and nothing of the write is left. It is not asked before a save of the person's is put back. `mark` may be empty (the notes are of no marked folder).
EntryWriteResult WriteEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* crypto, const EntryAdapter& adapter, const EntryFile& seen, const std::vector<EntryStep>& steps,
                                const std::function<bool()>& keep_copy, const SetEntryAside& set_aside, const SaveEntryNotes& save_notes, EntryNotes* notes, const std::function<bool()>& still_wanted = nullptr,
                                const MarkEntryFolder& mark = nullptr);

// The same for a file that is one entry and whose entry `key` goes (a mode): the file is taken out of the folder, as the same file, after a copy of it was kept. It is looked at once more where it
// went; a save that was made at the last moment gets the name again. `folder`: the one that holds the file, and `config_folder` the config folder's path all the same. Its intent has no new text.
EntryWriteResult RemoveEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* crypto, const EntryAdapter& adapter, const EntryFile& seen, const std::string& key,
                                 const std::function<bool()>& keep_copy, const SetEntryAside& set_aside, const SaveEntryNotes& save_notes, EntryNotes* notes, const std::function<bool()>& still_wanted = nullptr,
                                 const MarkEntryFolder& mark = nullptr);

// What commands.jsonc and local/commands.jsonc hold, as one short text to compare: another one when either has other bytes, came or went, and when a linked local/ leads nowhere any more. What a menu entry starts is written there, so an entry that
// was read with these commands is only sent while they are the same. A link is followed, as the browser follows it. Never empty.
std::string EntryCommandFiles(const crescent_crypto* crypto, const std::string& config_folder);

// EntryIntent::folder_id. Empty when it cannot be told.
std::string EntryFolderId(const fs::Folder& folder);
// Whether `folder`, opened by the intent's path, is the very folder in which the write of `file` was begun: device and inode. The number of a device can be another one after a restart, which is just
// when an intent is settled, so with the same inode one of the write's own files counts for it: that file has its inode and its time too.
bool EntryIntentIsHere(const fs::Folder& folder, const std::string& file, const EntryIntent& intent);

// Settles the intent of this file, when there is one. Two texts of the person's, one with the name and one beside it: which is the later cannot be told after a stop, so both are kept, every
// entry of the file is unsure, and `set_aside` tells the person. `config_folder`: as for the write. False: it cannot be settled now (something could not
// be read, moved or saved, or the folder is not there or not the very one of the intent, which then stays as it is), so nothing may be planned for this file.
// Settling exchanges the files too, to put a save back that the write had taken out. `still_wanted` (may be empty) is asked right before that, as for the write; false: nothing is exchanged, and the
// intent stays for the next time. (WriteEntryFile does not ask again when it settles its own exchange: that only puts back what it had just taken out itself.)
bool SettleEntryFile(const fs::Folder& folder, const std::string& config_folder, const crescent_crypto* crypto, const EntryAdapter& adapter, const SetEntryAside& set_aside, const SaveEntryNotes& save_notes,
                     EntryNotes* notes, const std::function<bool()>& still_wanted = nullptr, const MarkEntryFolder& mark = nullptr);

}  // namespace crescent::sync
