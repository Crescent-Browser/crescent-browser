// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_entries.h"

#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_service.h"
#include "crescent/account_home.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_sync_files.h"
#include "crescent/link_file_routes.h"
#include "crescent/workspace_prefs.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/layout_map.h>
#include <native/core/config/menus_map.h>
#include <native/core/config/rules_map.h>
#include <native/core/config/settings_map.h>
#include <native/core/fs/fs.h>
#include <native/core/sync/entry_host.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {

namespace {

constexpr char kNoAdapter[] = " has no entries that sync";
constexpr char kFolderGone[] = "A change was being written in the config folder that had this name before. That folder is gone, so nothing syncs until you put it back: a save of yours may be in it.";
constexpr char kFolderClosed[] = "The config folder could not be opened";
constexpr char kFolderAway[] = "The config folder is not there, so nothing in it syncs. Put it back, or make a new one.";
constexpr char kFolderReplaced[] = "Another config folder was put in the place of this one. It is looked at again shortly.";
constexpr char kMarkerNotRead[] = "Crescent’s marker in the config folder (.sync-marker) could not be read, so it cannot be told which folder this is";
constexpr char kMarkerNotWritten[] = "Crescent’s marker in the config folder (.sync-marker) could not be written. Is the folder read-only?";
constexpr char kNotesNotKnown[] = "What Crescent remembers of your synced customizations is missing or old, and it is not known yet what your other computers have";
constexpr char kNotesNotSaved[] = "What Crescent remembers of your synced customizations could not be saved";

// The paths of the home folder that a command may not hold when it leaves (docs/plans/v0.2/step-9.md, section 6). None when they are not known: then no command leaves. Reads the disk: each is
// there as it is written and as it is with its links followed, since a program can have put either one into a text.
std::vector<std::string> HomePaths() {
  std::vector<std::string> homes;
  const std::string home = base::Environment::Create()->GetVar("HOME").value_or(std::string());
  if (home.starts_with('/') && home.find_first_not_of('/') != std::string::npos) homes.push_back(home);
#if BUILDFLAG(IS_MAC)
  homes.push_back(base::GetHomeDir().value());  // elsewhere it is HOME again, or the folder for temporary files when there is none
#endif
  // HOME can be set to something else, and a text can have the path that the account has. Asked once in a run: the system's list of users can be on a server, and the file sequence waits for it.
  static const base::NoDestructor<std::optional<std::string>> account(AccountHome(geteuid()));
  if (*account && std::find(homes.begin(), homes.end(), **account) == homes.end()) homes.push_back(**account);
  const std::vector<std::string> written = homes;
  for (const std::string& path : written) {
    const std::string resolved = base::MakeAbsoluteFilePath(base::FilePath(path)).value();
    if (resolved.find_first_not_of('/') != std::string::npos && std::find(homes.begin(), homes.end(), resolved) == homes.end()) homes.push_back(resolved);
  }
  return homes;
}

// The notes on the disk. The folder was chosen by the browser, and may be reached through a link of the person's; the file itself may not be one.
class NotesFile {
 public:
  explicit NotesFile(const base::FilePath& path) : name_(path.BaseName().value()) {
    fs::OpenResult opened = fs::OpenResult::kFailed;
    if (path.IsAbsolute()) folder_ = fs::Folder::Open(path.DirName().value(), &opened, /*error=*/nullptr, /*follow_link=*/true);
  }
  // Why they cannot be used, as a sentence; empty when they were read.
  std::string Load(sync::EntryNotes* notes) const {
    switch (sync::ReadEntryNotesFile(folder_, name_, notes)) {
      case sync::EntryNotesRead::kOk:
        return {};
      case sync::EntryNotesRead::kNewer:
        return "What Crescent remembers of your synced customizations was written by a later version";
      case sync::EntryNotesRead::kDamaged:
        return "What Crescent remembers of your synced customizations is damaged";
      case sync::EntryNotesRead::kUnreadable:
        break;
    }
    return "What Crescent remembers of your synced customizations could not be read";
  }
  bool Save(sync::EntryNotes* notes) const { return sync::SaveEntryNotesFile(folder_, name_, notes); }

 private:
  std::string name_;
  fs::Folder folder_;
};

// Moves what a write left beside the file into config-backups/ of `folder`, the open config folder. It is in `from`, the open modes/, for a mode, and else (null) in `folder`. `told` gets the
// sentence when it is a save of the person's.
bool MoveAside(const base::FilePath& config_folder, const std::string& file, const fs::Folder& folder, const fs::Folder* from, const std::string& name, sync::EntryAside what, std::string* told) {
  const bool save = what == sync::EntryAside::kSave;
  const std::string where = MoveToConfigBackups(config_folder, name, file, save ? ConfigMoved::kSave : ConfigMoved::kReplaced, base::Time::Now(), &folder, from);
  if (save && !where.empty()) {
    *told = sync::EntryFileShown(file) + " was saved twice while a change from your other computers was written, and Crescent cannot be sure which save is the later. One is in place, and the other is " + where;
  }
  return !where.empty();
}
// `folder` outlives this.
sync::SetEntryAside Aside(const base::FilePath& config_folder, const std::string& file, const fs::Folder& folder, std::string* told) {
  return [config_folder, file, &folder, told](const std::string& name, sync::EntryAside what) { return MoveAside(config_folder, file, folder, /*from=*/nullptr, name, what, told); };
}

std::string FreshId() { return base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16))); }

// Not only what is there: also what cannot be looked at, and what is in a folder that is not there now and may come back.
bool MayBeThere(const std::string& file) {
  struct stat found;
  auto absent = [&found](const std::string& path) { return lstat(path.c_str(), &found) != 0 && (errno == ENOENT || errno == ENOTDIR); };
  return !absent(file) || absent(base::FilePath(file).DirName().value());
}

bool GivenUp(const ConfigEntriesCancel* cancel) { return cancel && cancel->data.load(); }

bool ChangesTheFile(const sync::EntryStep& step) { return step.action == sync::EntryStep::Action::kTake || step.action == sync::EntryStep::Action::kRemove; }

// Puts the marker into the open `folder`, and never into one that has got its place since. False: `problem` says why. Then the notes are not saved: they would say that another one has it.
bool Mark(const base::FilePath& config_folder, const fs::Folder& folder, const sync::RecordMarker& marker, std::string* problem) {
  if (!WriteFolderMarker(folder, marker)) {
    *problem = kMarkerNotWritten;
    return false;
  }
  if (!FolderIsAt(folder, config_folder)) {
    *problem = kFolderReplaced;
    return false;
  }
  return true;
}

// Brings the notes to `place` and this folder, which stays open in `prepared_in`. False: `read` says why, and nothing was saved. `marker_after`: to be written into it once the notes are saved.
bool Prepare(const base::FilePath& config_folder, const ConfigEntriesPlace& place, const std::vector<std::string>& rows, ConfigEntriesRead* read, fs::Folder* prepared_in,
             std::optional<sync::RecordMarker>* marker_after) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  *prepared_in = fs::Folder::Open(config_folder.value(), &opened);
  const fs::Folder& folder = *prepared_in;
  if (!folder.ok() && opened != fs::OpenResult::kMissing) {
    read->problem = kFolderClosed;
    return false;
  }
  FolderMarkerRead marker;
  if (folder.ok()) marker = ReadFolderMarker(folder);
  if (marker.kind == FolderMarkerRead::Kind::kError) {
    read->problem = kMarkerNotRead;
    return false;
  }
  const sync::EntryPreparation prepared =
      sync::PrepareEntryNotes(place.vault, place.device, config_folder.value(), place.told, folder.ok(), marker.Found(), FreshId(), rows, &read->notes);
  switch (prepared.kind) {
    case sync::EntryPreparation::Kind::kTell:
      read->tell = prepared.left_behind;
      return false;
    case sync::EntryPreparation::Kind::kFolderGone:
      read->problem = kFolderAway;
      return false;
    case sync::EntryPreparation::Kind::kReady:
      break;
  }
  read->folder_changed = prepared.folder_changed;
  if (prepared.folder_changed) {
    *marker_after = prepared.marker;
  } else if (prepared.marker && !Mark(config_folder, folder, *prepared.marker, &read->problem)) {
    return false;
  }
  return true;
}

// The folder at the path now, and its marker. False: `problem` says why it cannot be told.
bool OpenMarked(const base::FilePath& config_folder, fs::Folder* folder, std::optional<sync::RecordMarker>* found, std::string* problem) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  *folder = fs::Folder::Open(config_folder.value(), &opened);
  if (!folder->ok() && opened != fs::OpenResult::kMissing) {
    *problem = kFolderClosed;
    return false;
  }
  if (!folder->ok()) return true;
  const FolderMarkerRead marker = ReadFolderMarker(*folder);
  if (marker.kind == FolderMarkerRead::Kind::kError) {
    *problem = kMarkerNotRead;
    return false;
  }
  *found = marker.Found();
  return true;
}

// The marker comes last (sync::MarkEntryFolder): called when the file has its new text. Only into the very `folder` that was written into, with the marker it had.
sync::MarkEntryFolder Marks(const base::FilePath& config_folder, const fs::Folder& folder, std::string* problem) {
  return [config_folder, id = folder.Id(), problem](sync::EntryNotes* next) {
    if (next->marker.empty()) return true;  // of a folder that was not there at the read: it is marked at the next one
    fs::Folder now;
    std::optional<sync::RecordMarker> found;
    if (!OpenMarked(config_folder, &now, &found, problem) || !id || now.Id() != id || !sync::EntryMarkerHolds(*next, found)) return false;
    const sync::RecordMarker marker = sync::NextEntryMarker(*next, found, FreshId());
    if (!Mark(config_folder, now, marker, problem)) return false;
    next->marker = marker;
    return true;
  };
}

bool IsModes(const std::string& file) { return file == sync::kEntryModesFile; }

// What is done for each mode while all of them are looked at or written. `folder`, `kept`, `cancel` and the two texts outlive it. (More than one mode with two saves in one look: the last is told, and
// every one of them is listed, ConfigSaves.)
sync::EntryModeHands ModeHands(const base::FilePath& config_folder, const fs::Folder& folder, const NotesFile& kept, const ConfigEntriesCancel* cancel, std::string* told, std::string* problem) {
  sync::EntryModeHands hands;
  hands.keep_copy = [config_folder, &folder](const std::string& file) { return KeepConfigCopy(config_folder, file, base::Time::Now(), &folder).Ok(); };
  hands.set_aside = [config_folder, &folder, told](const fs::Folder& modes, const std::string& file, const std::string& name, sync::EntryAside what) {
    return MoveAside(config_folder, file, folder, &modes, name, what, told);
  };
  hands.save_notes = [&kept](sync::EntryNotes* next) { return kept.Save(next); };
  hands.still_wanted = [cancel] { return !GivenUp(cancel); };
  hands.mark = Marks(config_folder, folder, problem);
  return hands;
}

// A write of this file was begun, or of any mode, and what became of it is not known yet. Only for a folder that is not there: in one that is, each mode waits for itself (kEntryUnsettled).
bool AnyUnsettled(const sync::EntryNotes& notes, const std::string& file) {
  if (!IsModes(file)) return notes.intents.contains(file);
  return std::ranges::any_of(notes.intents, [](const auto& intent) { return intent.first.starts_with(sync::kEntryModesFolder); });
}

// Only the notes that the checkpoint vouches for are changed, and only what was saved is given back.
ConfigEntryNotes ChangeCheckedNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, const std::function<void(sync::EntryNotes*)>& change) {
  ConfigEntryNotes changed;
  const NotesFile kept(notes_file);
  sync::EntryNotes on_disk;
  changed.problem = kept.Load(&on_disk);
  if (!changed.problem.empty()) return changed;
  sync::EntryNotes next = on_disk;
  if (sync::CheckEntryNotes(checkpoint, std::nullopt, std::string(), &next) != sync::EntryNotesCheck::kGood) {
    changed.problem = kNotesNotKnown;
    return changed;
  }
  change(&next);
  if (next != on_disk && !kept.Save(&next)) {
    changed.problem = kNotesNotSaved;
    return changed;
  }
  changed.notes = std::move(next);
  return changed;
}

}  // namespace

ConfigEntriesPlace::ConfigEntriesPlace() = default;
ConfigEntriesPlace::ConfigEntriesPlace(const ConfigEntriesPlace&) = default;
ConfigEntriesPlace::ConfigEntriesPlace(ConfigEntriesPlace&&) = default;
ConfigEntriesPlace& ConfigEntriesPlace::operator=(const ConfigEntriesPlace&) = default;
ConfigEntriesPlace& ConfigEntriesPlace::operator=(ConfigEntriesPlace&&) = default;
ConfigEntriesPlace::~ConfigEntriesPlace() = default;

ConfigEntriesKnown::ConfigEntriesKnown() = default;
ConfigEntriesKnown::ConfigEntriesKnown(const ConfigEntriesKnown&) = default;
ConfigEntriesKnown::ConfigEntriesKnown(ConfigEntriesKnown&&) = default;
ConfigEntriesKnown& ConfigEntriesKnown::operator=(const ConfigEntriesKnown&) = default;
ConfigEntriesKnown& ConfigEntriesKnown::operator=(ConfigEntriesKnown&&) = default;
ConfigEntriesKnown::~ConfigEntriesKnown() = default;

ConfigEntriesRead::ConfigEntriesRead() = default;
ConfigEntriesRead::ConfigEntriesRead(const ConfigEntriesRead&) = default;
ConfigEntriesRead::ConfigEntriesRead(ConfigEntriesRead&&) = default;
ConfigEntriesRead& ConfigEntriesRead::operator=(const ConfigEntriesRead&) = default;
ConfigEntriesRead& ConfigEntriesRead::operator=(ConfigEntriesRead&&) = default;
ConfigEntriesRead::~ConfigEntriesRead() = default;

ConfigEntryNotes::ConfigEntryNotes() = default;
ConfigEntryNotes::ConfigEntryNotes(const ConfigEntryNotes&) = default;
ConfigEntryNotes::ConfigEntryNotes(ConfigEntryNotes&&) = default;
ConfigEntryNotes& ConfigEntryNotes::operator=(const ConfigEntryNotes&) = default;
ConfigEntryNotes& ConfigEntryNotes::operator=(ConfigEntryNotes&&) = default;
ConfigEntryNotes::~ConfigEntryNotes() = default;

ConfigEntriesWritten::ConfigEntriesWritten() = default;
ConfigEntriesWritten::ConfigEntriesWritten(const ConfigEntriesWritten&) = default;
ConfigEntriesWritten::ConfigEntriesWritten(ConfigEntriesWritten&&) = default;
ConfigEntriesWritten& ConfigEntriesWritten::operator=(const ConfigEntriesWritten&) = default;
ConfigEntriesWritten& ConfigEntriesWritten::operator=(ConfigEntriesWritten&&) = default;
ConfigEntriesWritten::~ConfigEntriesWritten() = default;

std::unique_ptr<sync::EntryAdapter> ConfigEntryAdapter(const std::string& file, sync::EntryCommands commands) {
  if (file == config::kSettingsFileName) return sync::MakeSettingsAdapter();
  if (file == config::kRulesFileName) return sync::MakeRulesAdapter(FileRouteNormalizer());
  if (file == config::kCommandsFileName) return sync::MakeCommandsAdapter(CommandSiteNormalizer(), HomePaths(), std::move(commands.local));
  if (file == config::kMenusFileName) return sync::MakeMenusAdapter(std::move(commands));
  if (file == config::kLayoutFileName) return sync::MakeLayoutAdapter(std::move(commands));
  if (IsModes(file)) return sync::MakeModesAdapter(FileRouteNormalizer());
  if (const std::string id = sync::EntryModeId(file); !id.empty()) return sync::MakeModeAdapter(id, FileRouteNormalizer());
  return nullptr;
}

bool ReadWithCommands(const std::string& file) { return file == config::kMenusFileName || file == config::kLayoutFileName; }

std::optional<sync::EntryCheckpoint> ReadEntryCheckpoint(const PrefService* local_state) {
  if (!local_state || !local_state->FindPreference(kEntrySyncPref)) return std::nullopt;
  const base::DictValue& stored = local_state->GetDict(kEntrySyncPref);
  const std::string* const id = stored.FindString("id");
  const std::string* const count = stored.FindString("count");
  int64_t number = 0;
  if (!id || id->empty() || !count || !base::StringToInt64(*count, &number)) return std::nullopt;
  return sync::EntryCheckpoint{*id, number};
}

std::set<std::string> ArrivedConfigMenuNodes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, const config::Value& shared, const config::Value& local) {
  sync::EntryNotes notes;
  bool known = NotesFile(notes_file).Load(&notes).empty();
  if (known) {
    const sync::EntryNotesCheck check = sync::CheckEntryNotes(checkpoint, std::nullopt, std::string(), &notes);
    known = check == sync::EntryNotesCheck::kGood || check == sync::EntryNotesCheck::kFirstUse;
  }
  const sync::providers::OpenSslCrypto provider;
  return sync::ArrivedMenuNodes(sync::Crypto(provider.table()), known ? &notes : nullptr, shared, local);
}

ConfigEntriesRead ReadConfigEntries(const base::FilePath& config_folder, const std::string& file, const base::FilePath& notes_file, const ConfigEntriesKnown& known, ConfigSaves* saves,
                                    const ConfigEntriesCancel* cancel, const sync::EntryCommands& commands) {
  ConfigEntriesRead read;
  const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file, commands);
  if (!adapter || !sync::EntryModeId(file).empty()) {  // (one mode alone is only looked at before a send)
    read.problem = file + kNoAdapter;
    return read;
  }
  if (known.place) read.saves = IsModes(file) ? saves->ListOfFolder(config_folder, file) : saves->List(config_folder, file);
  const NotesFile kept(notes_file);
  read.problem = kept.Load(&read.notes);
  if (!read.problem.empty()) return read;
  const sync::EntryNotes on_disk = read.notes;
  switch (sync::CheckEntryNotes(known.checkpoint, known.rows, FreshId(), &read.notes)) {
    case sync::EntryNotesCheck::kGood:
    case sync::EntryNotesCheck::kFirstUse:
      break;
    case sync::EntryNotesCheck::kNotYet:
      read.problem = kNotesNotKnown;
      return read;
    case sync::EntryNotesCheck::kLost:
      read.notes_lost = true;
      break;
  }
  // Before anything is changed for it: the folder at the path is the very one that the write was begun in. (Of a mode the notes know its modes/, and sync::SettleModeFiles looks at that.)
  if (const auto intent = read.notes.intents.find(file); intent != read.notes.intents.end() && intent->second.folder == config_folder.value()) {
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
    if (folder.ok() && !sync::EntryIntentIsHere(folder, file, intent->second)) {
      read.problem = kFolderGone;
      return read;
    }
  }
  fs::Folder prepared_in;
  std::optional<sync::RecordMarker> marker_after;
  if (known.place) {
    if (!known.rows) {
      read.problem = kNotesNotKnown;
      return read;
    }
    if (!Prepare(config_folder, *known.place, *known.rows, &read, &prepared_in, &marker_after)) return read;
    std::ranges::copy_if(known.place->told, std::back_inserter(read.left), &MayBeThere);
  }
  if (read.notes != on_disk && !kept.Save(&read.notes)) {
    read.problem = kNotesNotSaved;
    return read;
  }
  if (marker_after && !Mark(config_folder, prepared_in, *marker_after, &read.problem)) return read;
  if (!read.notes.config_folder.empty() && read.notes.config_folder != config_folder.value()) return read;  // not settled: what they know is of another folder
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  if (known.place && (folder.ok() || opened == fs::OpenResult::kMissing) && folder.Id() != prepared_in.Id()) {  // the notes were brought to the one that was there a moment ago
    read.problem = kFolderReplaced;
    return read;
  }
  if (opened == fs::OpenResult::kMissing) {
    // No folder yet: no file. With an intent there was one, and it may come back with what the write left.
    read.settled = !AnyUnsettled(read.notes, file);
    if (read.settled) read.file.state = sync::EntryFileState::kNotThere;
    else read.problem = kFolderGone;
    return read;
  }
  if (!folder.ok()) {
    read.problem = kFolderClosed;
    return read;
  }
  const sync::providers::OpenSslCrypto crypto;
  if (IsModes(file)) {
    std::string not_marked;  // that holds the mode it was for, with its own reason, and is no problem of the others: a write and a send look at the marker themselves
    read.settled = sync::SettleModeFiles(folder, config_folder.value(), crypto.table(), FileRouteNormalizer(), ModeHands(config_folder, folder, kept, cancel, &read.set_aside, &not_marked), &read.notes);
    if (read.settled) read.file = sync::ReadModeFiles(folder, FileRouteNormalizer(), read.notes, known.rows.value_or(std::vector<std::string>()), &read.modes);
    return read;
  }
  read.settled = sync::SettleEntryFile(folder, config_folder.value(), crypto.table(), *adapter, Aside(config_folder, file, folder, &read.set_aside), [&kept](sync::EntryNotes* next) { return kept.Save(next); }, &read.notes,
                                       [cancel] { return !GivenUp(cancel); }, Marks(config_folder, folder, &read.problem));
  if (read.settled) read.file = sync::ReadEntryFile(folder, *adapter);
  return read;
}

ConfigEntriesWritten WriteConfigEntries(const base::FilePath& config_folder,
                                        const std::string& file,
                                        const base::FilePath& notes_file,
                                        const ConfigEntriesRead& read,
                                        const std::vector<sync::EntryStep>& planned_steps,
                                        const ConfigEntriesCancel* cancel,
                                        const sync::EntryCommands& commands) {
  ConfigEntriesWritten written;
  if (GivenUp(cancel)) {
    written.result.outcome = sync::EntryWrite::kChanged;
    written.result.detail = "the pass that planned this was given up";
    return written;
  }
  const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file, commands);
  if (!adapter || !sync::EntryModeId(file).empty()) {
    written.problem = file + kNoAdapter;
    return written;
  }
  const NotesFile kept(notes_file);
  sync::EntryNotes on_disk;
  written.problem = kept.Load(&on_disk);
  if (!written.problem.empty()) return written;
  written.result.settled = !on_disk.intents.contains(file);  // (of the modes one can be unsettled: WriteModeFiles leaves that one out)
  if (!read.settled || !written.result.settled) {
    written.result.outcome = sync::EntryWrite::kUnsettled;
    return written;
  }
  if (on_disk != read.notes) {
    written.result.outcome = sync::EntryWrite::kChanged;
    written.result.detail = "the notes changed since the plan was made";
    return written;
  }
  written.notes = std::move(on_disk);  // the ones that were checked at the read
  fs::OpenResult opened = fs::OpenResult::kFailed;
  fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  if (folder.ok() ? !read.file.folder || folder.Id() != read.file.folder : read.file.folder && opened == fs::OpenResult::kMissing) {
    written.result.outcome = sync::EntryWrite::kChanged;
    written.result.detail = "the config folder came or went since the plan was made";
    return written;
  }
  const sync::providers::OpenSslCrypto crypto;
  std::map<std::string, std::string> held;
  const std::vector<sync::EntryStep> steps = IsModes(file) ? sync::WritableModeSteps(crypto.table(), FileRouteNormalizer(), read.file, read.modes, planned_steps, &held)
                                                           : sync::WritableEntrySteps(crypto.table(), *adapter, read.file, planned_steps, &held);
  sync::EntryNotes planned = written.notes;
  // (Notes without a marker are of a folder that was not there at the read. It is marked at the next one.)
  const bool moves = sync::EntryBasesMove(steps, planned);
  if (folder.ok() && !planned.marker.empty() && (moves || std::ranges::any_of(steps, &ChangesTheFile))) {
    const FolderMarkerRead marker = ReadFolderMarker(folder);
    if (marker.kind == FolderMarkerRead::Kind::kError) {
      written.problem = kMarkerNotRead;
      return written;
    }
    if (!sync::EntryMarkerHolds(planned, marker.Found())) {
      written.result.outcome = sync::EntryWrite::kChanged;
      written.result.detail = "the config folder is another one since the plan was made";
      return written;
    }
    // Only for what is in step already. What is written into the file has its own one, after the file.
    if (moves) {
      planned.marker = sync::NextEntryMarker(planned, marker.Found(), FreshId());
      if (!Mark(config_folder, folder, planned.marker, &written.problem)) return written;
    }
  }
  sync::NoteEntryPlan(steps, &planned);
  if (planned != written.notes) {
    if (!kept.Save(&planned)) {
      written.result.outcome = sync::EntryWrite::kNotNoted;
      return written;
    }
    written.notes = std::move(planned);
  }
  if (std::ranges::none_of(steps, &ChangesTheFile)) {  // and no folder is made for nothing
    written.result.outcome = sync::EntryWrite::kNothing;
    written.result.held = std::move(held);
    return written;
  }
  if (opened == fs::OpenResult::kMissing && base::CreateDirectory(config_folder)) folder = fs::Folder::Open(config_folder.value(), &opened);
  if (!folder.ok()) {
    written.problem = kFolderClosed;
    return written;
  }
  std::string not_marked;  // the read that settles it says it, if it still is so then
  if (IsModes(file)) {
    sync::EntryModesWritten all = sync::WriteModeFiles(folder, config_folder.value(), crypto.table(), FileRouteNormalizer(), read.file, read.modes, steps,
                                                       ModeHands(config_folder, folder, kept, cancel, &written.set_aside, &not_marked), &written.notes);
    written.result = std::move(all.result);
    written.files = std::move(all.files);
    written.result.held.merge(held);
    return written;
  }
  written.result = sync::WriteEntryFile(
      folder, config_folder.value(), crypto.table(), *adapter, read.file, steps, [&] { return KeepConfigCopy(config_folder, file, base::Time::Now(), &folder).Ok(); },
      Aside(config_folder, file, folder, &written.set_aside), [&kept](sync::EntryNotes* next) { return kept.Save(next); }, &written.notes,
      // Asked right before the exchange, after the copy was made: the commands are still the ones that the steps were looked at with.
      [&] { return !GivenUp(cancel) && (!ReadWithCommands(file) || sync::EntryCommandFiles(crypto.table(), config_folder.value()) == commands.files); }, Marks(config_folder, folder, &not_marked));
  written.result.held.merge(held);
  return written;
}

ConfigEntryNotes NoteConfigEntrySend(const base::FilePath& config_folder,
                                     const std::string& file,
                                     const base::FilePath& notes_file,
                                     const std::optional<sync::EntryCheckpoint>& checkpoint,
                                     const std::optional<fs::Identity>& read_from,
                                     const sync::EntryNoteChange& change,
                                     const ConfigEntriesCancel* cancel,
                                     const sync::EntryCommands& commands,
                                     const std::optional<fs::Identity>& modes_from) {
  ConfigEntryNotes noted;
  const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file, commands);
  if (!adapter) {
    noted.problem = file + kNoAdapter;
    return noted;
  }
  fs::Folder folder;
  std::optional<sync::RecordMarker> found;
  if (!OpenMarked(config_folder, &folder, &found, &noted.problem)) return noted;
  const sync::providers::OpenSslCrypto crypto;
  bool holds = false;
  noted = ChangeCheckedNotes(notes_file, checkpoint, [&](sync::EntryNotes* notes) {
    holds = sync::EntrySendHolds(crypto.table(), *adapter, folder, found, read_from, change.step, *notes, modes_from) && !GivenUp(cancel);
    if (holds) sync::ChangeEntryNote(change, notes);
  });
  if (noted.problem.empty() && !holds) {
    noted.changed = true;
    noted.notes = sync::EntryNotes();
  }
  return noted;
}

std::function<bool()> ConfigEntryStillSends(const base::FilePath& config_folder,
                                            const std::string& file,
                                            const std::optional<fs::Identity>& read_from,
                                            const sync::RecordMarker& marker,
                                            const sync::EntryStep& step,
                                            scoped_refptr<ConfigEntriesCancel> cancel,
                                            sync::EntryCommands commands,
                                            const std::optional<fs::Identity>& modes_from) {
  return [config_folder, file, read_from, marker, step, cancel, commands = std::move(commands), modes_from] {
    if (GivenUp(cancel.get())) return false;
    const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file, commands);
    fs::Folder folder;
    std::optional<sync::RecordMarker> found;
    std::string problem;
    if (!adapter || !OpenMarked(config_folder, &folder, &found, &problem)) return false;
    const sync::providers::OpenSslCrypto crypto;
    if (ReadWithCommands(file) && sync::EntryCommandFiles(crypto.table(), config_folder.value()) != commands.files) return false;
    return sync::EntryLastLook(crypto.table(), *adapter, folder, found, read_from, step, marker, modes_from);
  };
}

ConfigEntryNotes ChangeConfigEntryNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, base::OnceCallback<void(sync::EntryNotes* notes)> change) {
  return ChangeCheckedNotes(notes_file, checkpoint, [&change](sync::EntryNotes* notes) { std::move(change).Run(notes); });
}

}  // namespace crescent
