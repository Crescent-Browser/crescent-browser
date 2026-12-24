// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_entries.h"

#include <utility>

#include "base/files/file_util.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "crescent/config_sync_files.h"
#include <native/core/config/settings_map.h>
#include <native/core/fs/fs.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {

namespace {

constexpr char kNoAdapter[] = " has no entries that sync";
constexpr char kFolderGone[] = "The config folder is not there, and a change was being written in it. Put the folder back, or make a new one.";
constexpr char kFolderClosed[] = "The config folder could not be opened";
constexpr char kNotesNotKnown[] = "What Crescent remembers of your synced settings is missing or old, and it is not known yet what your other computers have";
constexpr char kNotesNotSaved[] = "What Crescent remembers of your synced settings could not be saved";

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
        return "What Crescent remembers of your synced settings was written by a later version";
      case sync::EntryNotesRead::kDamaged:
        return "What Crescent remembers of your synced settings is damaged";
      case sync::EntryNotesRead::kUnreadable:
        break;
    }
    return "What Crescent remembers of your synced settings could not be read";
  }
  bool Save(sync::EntryNotes* notes) const { return sync::SaveEntryNotesFile(folder_, name_, notes); }

 private:
  std::string name_;
  fs::Folder folder_;
};

// Moves what a write left beside the file into config-backups/. `told` gets the sentence when it is a save of the person's.
sync::SetEntryAside Aside(const base::FilePath& config_folder, const std::string& file, std::string* told) {
  return [config_folder, file, told](const std::string& name, sync::EntryAside what) {
    const bool save = what == sync::EntryAside::kSave;
    const std::string where = MoveToConfigBackups(config_folder, name, file, save ? ConfigMoved::kSave : ConfigMoved::kReplaced, base::Time::Now());
    if (save && !where.empty()) {
      *told = file + " was saved twice while a change from your other computers was written, and Crescent cannot be sure which save is the later. One is in place, and the other is " + where;
    }
    return !where.empty();
  };
}

}  // namespace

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

std::unique_ptr<sync::EntryAdapter> ConfigEntryAdapter(const std::string& file) {
  return file == config::kSettingsFileName ? sync::MakeSettingsAdapter() : nullptr;
}

ConfigEntriesRead ReadConfigEntries(const base::FilePath& config_folder, const std::string& file, const base::FilePath& notes_file, const ConfigEntriesKnown& known) {
  ConfigEntriesRead read;
  const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file);
  if (!adapter) {
    read.problem = file + kNoAdapter;
    return read;
  }
  const NotesFile kept(notes_file);
  read.problem = kept.Load(&read.notes);
  if (!read.problem.empty()) return read;
  const std::string fresh_id = base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16)));
  switch (sync::CheckEntryNotes(known.checkpoint, known.rows, fresh_id, &read.notes)) {
    case sync::EntryNotesCheck::kGood:
      break;
    case sync::EntryNotesCheck::kNotYet:
      read.problem = kNotesNotKnown;
      return read;
    case sync::EntryNotesCheck::kLost:
      read.notes_lost = true;
      [[fallthrough]];
    case sync::EntryNotesCheck::kFirstUse:
      if (!kept.Save(&read.notes)) {
        read.problem = kNotesNotSaved;
        return read;
      }
      break;
  }
  if (!read.notes.config_folder.empty() && read.notes.config_folder != config_folder.value()) return read;  // not settled: what they know is of another folder
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  if (opened == fs::OpenResult::kMissing) {
    // No folder yet: no file. With an intent there was one, and it may come back with what the write left.
    read.settled = !read.notes.intents.contains(file);
    if (read.settled) read.file.state = sync::EntryFileState::kNotThere;
    else read.problem = kFolderGone;
    return read;
  }
  if (!folder.ok()) {
    read.problem = kFolderClosed;
    return read;
  }
  const sync::providers::OpenSslCrypto crypto;
  read.settled = sync::SettleEntryFile(folder, config_folder.value(), crypto.table(), *adapter, Aside(config_folder, file, &read.set_aside), [&kept](sync::EntryNotes* next) { return kept.Save(next); }, &read.notes);
  if (read.settled) read.file = sync::ReadEntryFile(folder, *adapter);
  return read;
}

ConfigEntriesWritten WriteConfigEntries(const base::FilePath& config_folder,
                                        const std::string& file,
                                        const base::FilePath& notes_file,
                                        const ConfigEntriesRead& read,
                                        const std::vector<sync::EntryStep>& steps) {
  ConfigEntriesWritten written;
  const std::unique_ptr<sync::EntryAdapter> adapter = ConfigEntryAdapter(file);
  if (!adapter) {
    written.problem = file + kNoAdapter;
    return written;
  }
  const NotesFile kept(notes_file);
  written.problem = kept.Load(&written.notes);
  if (!written.problem.empty()) return written;
  written.result.settled = !written.notes.intents.contains(file);
  if (!read.settled || !written.result.settled) {
    written.result.outcome = sync::EntryWrite::kUnsettled;
    return written;
  }
  if (written.notes != read.notes) {
    written.result.outcome = sync::EntryWrite::kChanged;
    written.result.detail = "the notes changed since the plan was made";
    return written;
  }
  sync::EntryNotes planned = written.notes;
  sync::NoteEntryPlan(steps, &planned);
  if (planned != written.notes) {
    if (!kept.Save(&planned)) {
      written.result.outcome = sync::EntryWrite::kNotNoted;
      return written;
    }
    written.notes = std::move(planned);
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  if (folder.ok() ? !read.file.folder : read.file.folder && opened == fs::OpenResult::kMissing) {
    written.result.outcome = sync::EntryWrite::kChanged;
    written.result.detail = "the config folder came or went since the plan was made";
    return written;
  }
  if (opened == fs::OpenResult::kMissing && base::CreateDirectory(config_folder)) folder = fs::Folder::Open(config_folder.value(), &opened);
  if (!folder.ok()) {
    written.problem = kFolderClosed;
    return written;
  }
  const sync::providers::OpenSslCrypto crypto;
  written.result = sync::WriteEntryFile(
      folder, config_folder.value(), crypto.table(), *adapter, read.file, steps, [&] { return KeepConfigCopy(config_folder, file, base::Time::Now()).Ok(); },
      Aside(config_folder, file, &written.set_aside), [&kept](sync::EntryNotes* next) { return kept.Save(next); }, &written.notes);
  return written;
}

ConfigEntryNotes ChangeConfigEntryNotes(const base::FilePath& notes_file, const std::optional<sync::EntryCheckpoint>& checkpoint, base::OnceCallback<void(sync::EntryNotes* notes)> change) {
  ConfigEntryNotes changed;
  const NotesFile kept(notes_file);
  changed.problem = kept.Load(&changed.notes);
  if (!changed.problem.empty()) return changed;
  sync::EntryNotes next = changed.notes;
  if (sync::CheckEntryNotes(checkpoint, std::nullopt, std::string(), &next) != sync::EntryNotesCheck::kGood) {
    changed.problem = kNotesNotKnown;
    return changed;
  }
  std::move(change).Run(&next);
  if (next == changed.notes) return changed;
  if (kept.Save(&next)) {
    changed.notes = std::move(next);
  } else {
    changed.problem = kNotesNotSaved;
  }
  return changed;
}

}  // namespace crescent
