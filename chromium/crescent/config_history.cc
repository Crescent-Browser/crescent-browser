// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_history.h"

#include <errno.h>

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/strings/string_split.h"
#include "base/threading/sequence_local_storage_slot.h"
#include "base/time/time.h"
#include <native/core/config/code_item.h>
#include <native/core/config/unicode_normalize.h>
#include <native/core/fs/fs.h>

namespace crescent {

namespace {

base::SequenceLocalStorageSlot<ConfigHistory*>& ServingSlot() {
  static base::SequenceLocalStorageSlot<ConfigHistory*> slot;
  return slot;
}

// The history that serves the sequence this runs on; null when none does.
ConfigHistory* ServingThisSequence() {
  ConfigHistory* const* const serving = ServingSlot().GetValuePointer();
  return serving ? *serving : nullptr;
}

config::HistoryTextReader ReaderOf(const base::FilePath& data_folder) {
  return [data = data_folder.value()](const config::HistoryVersion& version) { return config::ReadHistoryVersion(data, version); };
}

int64_t NowSeconds() { return (base::Time::Now() - base::Time::UnixEpoch()).InSeconds(); }

constexpr char kInsideConfig[] = "Crescent's data folder is in the config folder, or it cannot be told that it is not";
constexpr char kPersonsFolder[] = "this is the config folder of your own Crescent, or it cannot be told that it is not, and this run has a data folder of its own";
constexpr char kNowhere[] = "it cannot be told where the config folder really is";
constexpr char kOtherData[] = "Crescent's data folder is not the one that was there when Crescent started";
constexpr int kMaxNotedDepth = 32;
// A restore by the `crescent` tool takes milliseconds.
constexpr base::TimeDelta kLockWait = base::Milliseconds(250);
constexpr int kLockTries = 20;

// Where a path leads, links followed: the nearest folder on the way that is there, with every folder above it, and the names that are still missing below it.
struct Place {
  std::vector<fs::Identity> chain;
  std::vector<std::string> missing;
  base::FilePath path;  // all of it, with no link in it
};

// None: it cannot be told.
std::optional<Place> PlaceOf(base::FilePath path) {
  Place place;
  path = path.StripTrailingSeparators();
  if (!path.IsAbsolute()) return std::nullopt;
  while (true) {
    int error = 0;
    const fs::PathKind kind = fs::KindOf(path.value(), &error);
    if (kind == fs::PathKind::kInaccessible) return std::nullopt;
    if (kind != fs::PathKind::kAbsent) break;
    const std::string name = path.BaseName().value();
    if (path.DirName() == path || name == "." || name == "..") return std::nullopt;
    place.missing.insert(place.missing.begin(), name);
    path = path.DirName();
  }
  // A link that leads nowhere has no real path.
  base::FilePath real(fs::Canonical(path.value()));
  if (!real.IsAbsolute()) return std::nullopt;
  place.path = real;
  for (const std::string& name : place.missing) place.path = place.path.Append(name);
  while (true) {
    fs::Identity identity;
    if (!fs::IdentityOf(real.value(), &identity)) return std::nullopt;
    place.chain.push_back(identity);
    if (real.DirName() == real) return place;
    real = real.DirName();
  }
}

// Whether a disk may take the two names for one.
bool SameName(const std::string& a, const std::string& b) {
  const std::optional<std::string> key = config::CaselessKey(a);
  return a == b || (key && key == config::CaselessKey(b));
}

// The entry `name` of an open folder: itself when it is a file, and every file below it when it is a folder. Nothing of a link. `*left` is how many more names may be listed.
void FilesAt(const fs::Folder& folder, const std::string& name, const std::string& shown, int depth, size_t* left, std::vector<std::string>* files) {
  const fs::PathKind kind = folder.Kind(name);
  if (kind == fs::PathKind::kFile) files->push_back(shown);
  if (kind != fs::PathKind::kFolder || depth == 0 || *left == 0) return;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder inside = folder.OpenChild(name, &opened);
  if (!inside.ok()) return;
  bool more = false;
  int error = 0;
  const std::vector<std::string> names = inside.NamesUpTo(*left, &more, &error);
  *left -= std::min(*left, names.size());
  for (const std::string& child : names) FilesAt(inside, child, shown + "/" + child, depth - 1, left, files);
}

// Which store is in the data folder now.
std::optional<fs::Identity> StoreOf(const base::FilePath& data_folder) {
  fs::Identity identity;
  return fs::IdentityOf(data_folder.Append(config::kHistoryFolderName).value(), &identity) ? std::optional<fs::Identity>(identity) : std::nullopt;
}

}  // namespace

ConfigHistoryState::ConfigHistoryState() = default;
ConfigHistoryState::ConfigHistoryState(const ConfigHistoryState&) = default;
ConfigHistoryState& ConfigHistoryState::operator=(const ConfigHistoryState&) = default;
ConfigHistoryState::~ConfigHistoryState() = default;
bool ConfigHistoryState::operator==(const ConfigHistoryState&) const = default;
ConfigHistoryRows::ConfigHistoryRows() = default;
ConfigHistoryRows::ConfigHistoryRows(ConfigHistoryRows&&) = default;
ConfigHistoryRows& ConfigHistoryRows::operator=(ConfigHistoryRows&&) = default;
ConfigHistoryRows::~ConfigHistoryRows() = default;
ConfigHistoryChange::ConfigHistoryChange() = default;
ConfigHistoryChange::ConfigHistoryChange(ConfigHistoryChange&&) = default;
ConfigHistoryChange& ConfigHistoryChange::operator=(ConfigHistoryChange&&) = default;
ConfigHistoryChange::~ConfigHistoryChange() = default;
ConfigUndo::ConfigUndo() = default;
ConfigUndo::ConfigUndo(ConfigUndo&&) = default;
ConfigUndo& ConfigUndo::operator=(ConfigUndo&&) = default;
ConfigUndo::~ConfigUndo() = default;
ConfigUndoResult::ConfigUndoResult() = default;
ConfigUndoResult::ConfigUndoResult(ConfigUndoResult&&) = default;
ConfigUndoResult& ConfigUndoResult::operator=(ConfigUndoResult&&) = default;
ConfigUndoResult::~ConfigUndoResult() = default;

ConfigHistoryRows ReadConfigHistoryRows(const base::FilePath& data_folder, size_t most) {
  ConfigHistoryRows out;
  const config::HistoryRead read = config::ReadHistory(data_folder.value());
  if (read.status == config::HistoryRead::Status::kOk) {
    out.rows = config::HistoryRows(read.index, most, &out.more);
  } else if (read.status != config::HistoryRead::Status::kNone) {
    out.problem = read.why;
  }
  return out;
}

ConfigHistoryChange ReadConfigHistoryChange(const base::FilePath& data_folder, uint64_t n) {
  ConfigHistoryChange out;
  const config::HistoryRead read = config::ReadHistory(data_folder.value());
  if (read.status == config::HistoryRead::Status::kOk) {
    out.files = config::ViewHistoryChange(read.index, n, ReaderOf(data_folder), &out.problem);
  } else {
    out.problem = read.status == config::HistoryRead::Status::kNone ? "This change is not kept any more." : read.why;
  }
  return out;
}

ConfigHistory::ConfigHistory(const base::FilePath& data_folder, const base::FilePath& config_folder, const base::FilePath& persons_folder, Tell tell)
    : data_folder_(data_folder), config_folder_(config_folder), persons_folder_(persons_folder), tell_(std::move(tell)) {}

ConfigHistory::~ConfigHistory() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (serves_) ServingSlot().emplace(nullptr);
}

// static
const char* ConfigHistory::WhyNone(const base::FilePath& data_folder, const base::FilePath& config_folder, const base::FilePath& persons_folder) {
  if (!Possible(data_folder, config_folder)) return kInsideConfig;
  return !persons_folder.empty() && SameFolder(config_folder, persons_folder) ? kPersonsFolder : nullptr;
}

// static
bool ConfigHistory::Possible(const base::FilePath& data_folder, const base::FilePath& config_folder) {
  if (data_folder.empty() || config_folder.empty()) return false;
  const std::optional<Place> data = PlaceOf(data_folder), folder = PlaceOf(config_folder);
  if (!data || !folder) return false;
  if (folder->missing.empty()) return std::ranges::find(data->chain, folder->chain.front()) == data->chain.end();
  // The config folder is not there: the data folder would be made in it when the same folder is the last one that is there, and the names below it begin with the config folder's.
  return data->chain.front() != folder->chain.front() || data->missing.size() < folder->missing.size() ||
         !std::equal(folder->missing.begin(), folder->missing.end(), data->missing.begin(), SameName);
}

// static
bool ConfigHistory::SameFolder(const base::FilePath& a, const base::FilePath& b) {
  const std::optional<Place> one = PlaceOf(a), other = PlaceOf(b);
  return !one || !other || (one->chain.front() == other->chain.front() && std::ranges::equal(one->missing, other->missing, SameName));
}

void ConfigHistory::ServeThisSequence() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  serves_ = true;
  ServingSlot().emplace(this);
}

void ConfigHistory::Take(config::HistoryRecorded recorded) {
  if (!recorded.recorded && (!state_.looked || state_.recorded || state_.why != recorded.why)) {
    LOG(WARNING) << "Crescent config: changes are not being recorded: " << recorded.why;
  }
  state_.looked = true;
  state_.recorded = recorded.recorded;
  state_.why = std::move(recorded.why);
  state_.not_looked_at = std::move(recorded.not_looked_at_lines);
  state_.not_looked_at_count = recorded.not_looked_at;
  state_.names_left_out = recorded.names_left_out;
  state_.not_pruned = std::move(recorded.not_pruned);
  state_.not_forgotten = std::move(recorded.not_forgotten);
  state_.left_alone = std::move(recorded.left_alone);
  // Said once, by the look that found it: kept until the next one.
  if (!recorded.damaged.empty()) state_.damaged = std::move(recorded.damaged);
  if (!recorded.changes.empty() || recorded.new_base) ++state_.changes;
  if (state_ == told_) return;
  told_ = state_;
  tell_.Run(state_);
}

void ConfigHistory::Refuse(std::string why) {
  config::HistoryRecorded none;
  none.why = std::move(why);
  Take(std::move(none));
}

void ConfigHistory::Start(std::map<std::string, std::pair<std::string, std::string>> migrated, std::string migrated_folder) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  migrated_ = std::move(migrated);
  migrated_folder_ = std::move(migrated_folder);
  Record();
}

const char* ConfigHistory::Resolve() {
  const std::optional<Place> place = PlaceOf(config_folder_);
  if (!place) return kInsideConfig;
  base::FilePath real = place->path;
  if (place->missing.empty()) {
    // One folder can have several real paths (another case, a firmlink). The open folder says one of them, whichever it was opened by.
    fs::OpenResult opened = fs::OpenResult::kFailed;
    real = base::FilePath(fs::Folder::Open(real.value(), &opened).PathNow());
    if (real.empty()) return kNowhere;
  }
  if (const char* const why = WhyNone(data_folder_, real, persons_folder_)) return why;
  if (recorder_ && real == real_folder_) return nullptr;
  real_folder_ = real;
  recorder_.emplace(data_folder_.value(), real_folder_.value());
  return nullptr;
}

bool ConfigHistory::HoldsDataFolder() const {
  fs::Identity there;
  const std::optional<fs::Identity> held = locked_.Id();
  return held && fs::IdentityOf(data_folder_.value(), &there) && *held == there;
}

bool ConfigHistory::TakeLock() {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  fs::Folder data = fs::Folder::Open(data_folder_.value(), &opened, &error);
  if (data.ok()) error = data.TryLock();
  if (!data.ok() || error != 0) {
    config::HistoryRecorded none;
    none.why = opened == fs::OpenResult::kLink ? "the data folder is a link, which is not followed"
               : !data.ok()                    ? "the data folder could not be opened: " + fs::ErrnoText(error)
               : error == EWOULDBLOCK          ? "another program works on the history in Crescent's data folder, such as \"crescent config restore\""
                                               : "it cannot be made sure that no other program works on the history in Crescent's data folder: " + fs::ErrnoText(error);
    if (lock_tries_ >= kLockTries) {
      Take(std::move(none));  // it stays that way
      return false;
    }
    // Known to who asks for an undo, and not said on the page yet.
    state_.recorded = false;
    state_.why = std::move(none.why);
    if (lock_timer_.IsRunning()) return false;
    ++lock_tries_;
    lock_timer_.Start(FROM_HERE, kLockWait, base::BindOnce(&ConfigHistory::Record, base::Unretained(this)));
    return false;
  }
  locked_ = std::move(data);
  lock_timer_.Stop();
  return true;
}

void ConfigHistory::Record() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A folder can be moved, and a link can lead elsewhere, while the browser runs.
  if (const char* const why = Resolve()) return Refuse(why);
  if (!locked_.ok() && !TakeLock()) return;
  if (!HoldsDataFolder()) return Refuse(kOtherData);
  // Until it is written down, the state from before the migrations goes before everything else, and only in the folder that they ran in.
  config::HistoryTexts were;
  if (!migrated_.empty() && fs::FolderIdentity(real_folder_.value()) == migrated_folder_) {
    for (const auto& [file, texts] : migrated_) were[file] = texts.first;
  }
  config::HistoryRecorded recorded = recorder_->Record(started_ ? config::HistoryMoment::kReload : config::HistoryMoment::kStart, NowSeconds(), were);
  const bool written = recorded.recorded;
  started_ = started_ || written;
  Take(std::move(recorded));
  if (!written || were.empty()) return;
  for (const auto& [file, texts] : migrated_) recorder_->NoteWrite(file, texts.second, config::HistorySource::kUpdate);
  migrated_.clear();
  Take(recorder_->Record(config::HistoryMoment::kReload, NowSeconds()));
}

void ConfigHistory::NoteWrite(const std::string& path, const std::optional<std::string>& bytes, config::HistorySource source) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (recorder_) recorder_->NoteWrite(path, bytes, source);
}

void ConfigHistory::NoteMod(const std::string& id, config::HistorySource source) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (recorder_) recorder_->NoteMod(id, source);
}

void ConfigHistory::DropNote(const std::string& path) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (recorder_) recorder_->DropNote(path);
}

ConfigUndo ConfigHistory::Plan(uint64_t n, config::UndoKind kind) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ConfigUndo undo;
  // What is there now has to be in the history before anything is put over it.
  Record();
  if (!state_.recorded) {
    undo.problem = "Changes are not being recorded, so nothing can be undone: " + state_.why;
    return undo;
  }
  const config::HistoryRead read = config::ReadHistory(data_folder_.value());
  if (read.status != config::HistoryRead::Status::kOk) {
    undo.problem = "The history cannot be read: " + read.why;
    return undo;
  }
  const config::HistoryTextReader reader = ReaderOf(data_folder_);
  undo.plan = config::PlanUndo(read.index, n, kind, real_folder_.value(), config::LookAtConfigFolder(real_folder_.value()), reader);
  if (!undo.plan.ok) {
    undo.problem = "This cannot be undone: " + undo.plan.why + ".";
    return undo;
  }
  undo.view = config::ViewUndo(&undo.plan, reader);
  undo.n = n;
  undo.change = config::FormatHistoryLine(*read.index.Change(n));
  undo.store = StoreOf(data_folder_);
  undo.forgets = forgets_;
  return undo;
}

std::string ConfigHistory::WhyNotNow(const ConfigUndo& undo) {
  // Also when nothing could be forgotten: the person asked for these versions to be gone.
  if (undo.forgets != forgets_) return "Forget history was asked for since this undo was shown";
  // It also says whether anything can be recorded: what is put back has to be a change that can be undone itself.
  Record();
  if (!state_.recorded) return "changes are not being recorded: " + state_.why;
  const config::HistoryRead read = config::ReadHistory(data_folder_.value());
  const config::HistoryLine* const change = read.status == config::HistoryRead::Status::kOk ? read.index.Change(undo.n) : nullptr;
  if (!change || !undo.store || undo.store != StoreOf(data_folder_) || config::FormatHistoryLine(*change) != undo.change) {
    return "this change is not in the history any more";
  }
  if (!read.index.InNewestFolder(undo.n)) return "the config folder is another one now";
  // With nothing new to write down, that record wrote nothing. An empty text at the end of the index asks the disk for the right to, and leaves the file as it is.
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder store = fs::Folder::Open(data_folder_.Append(config::kHistoryFolderName).value(), &opened, &error);
  fs::EntryStat stat;
  if (store.ok() && store.StatOfEntry(config::kHistoryIndexName, &stat) == fs::PathKind::kFile) {
    error = store.AppendToEntry(config::kHistoryIndexName, stat.size, std::string(), &stat);
  } else if (error == 0) {
    error = ENOENT;
  }
  return error == 0 ? std::string() : "the change could not be recorded: " + fs::ErrnoText(error);
}

ConfigUndoResult ConfigHistory::CarryOut(const ConfigUndo& undo) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ConfigUndoResult result;
  const auto refuse = [&result](std::string why) {
    result.summary = "Nothing was changed: " + std::move(why) + ".";
    return std::move(result);
  };
  if (!undo.plan.ok) return refuse("there is no plan");
  if (std::string not_now = WhyNotNow(undo); !not_now.empty()) return refuse(std::move(not_now));
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder root = fs::Folder::Open(real_folder_.value(), &opened, &error);
  if (!root.ok()) return refuse(opened == fs::OpenResult::kMissing ? "the config folder is not there" : "the config folder could not be opened");
  std::string why;
  const fs::Folder backups = config::OpenConfigBackups(root, &why);
  if (!backups.ok()) return refuse(why);
  config::NoteUndo(&*recorder_, undo.plan);
  const std::vector<config::UndoDone> done =
      config::CarryOutUndo(root, undo.plan, backups, config::UndoBy::kPerson, (base::Time::Now() - base::Time::UnixEpoch()).InMilliseconds());
  // One answer for each step, in the order of the steps: a file that was left after all was not written.
  for (size_t i = 0; i < done.size() && i < undo.plan.steps.size(); ++i) {
    if (done[i].what == config::UndoDone::What::kLeft && undo.plan.steps[i].action != config::UndoAction::kLeave) recorder_->DropNote(done[i].path);
  }
  result.summary = config::UndoSummary(done);
  result.lines = config::UndoResultLines(done);
  // Here, so that the answer can say it. The caller's read of the files tries again.
  Record();
  if (!state_.recorded && std::ranges::any_of(done, [](const config::UndoDone& file) { return file.what != config::UndoDone::What::kLeft; })) {
    result.lines.insert(result.lines.begin(), "This undo could not be written into the history, so it cannot be undone there: " + config::WholeCodeText(state_.why) +
                                                  ". What was there before is in config-backups/replaced, in your config folder, as each line says.");
  }
  return result;
}

std::string ConfigHistory::Forget() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ++forgets_;
  if (const char* const why = Resolve()) return why;
  if (!locked_.ok() && !TakeLock()) return state_.why;
  if (!HoldsDataFolder()) {
    Refuse(kOtherData);
    return kOtherData;
  }
  config::HistoryRecorder::Forgotten done = recorder_->Forget(NowSeconds());
  std::string why;
  if (!done.forgotten) {
    why = !done.recorded.not_forgotten.empty() ? done.recorded.not_forgotten : done.recorded.why;
    if (why.empty()) why = "some of it is still there";
  } else {
    started_ = true;
    migrated_.clear();
    state_.damaged.clear();  // it went too
  }
  ++state_.changes;  // whatever happened, the list is another one
  Take(std::move(done.recorded));
  return why;
}

std::vector<std::string> ConfigHistory::FilesBelow(const std::string& path) const {
  std::vector<std::string> files;
  std::vector<std::string> names = base::SplitString(path, "/", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  const std::string last = names.back();
  names.pop_back();
  fs::OpenResult opened = fs::OpenResult::kFailed;
  fs::Folder above = fs::Folder::Open(config_folder_.value(), &opened, nullptr, /*follow_link=*/true);
  for (const std::string& name : names) {
    if (above.ok()) above = above.OpenChild(name, &opened);
  }
  size_t left = kMaxNotedEntries - 1;  // and this one
  if (above.ok()) FilesAt(above, last, path, kMaxNotedDepth, &left, &files);
  return files;
}

std::vector<std::string> NoteConfigWrite(const std::string& path, const std::optional<std::string>& bytes, config::HistorySource source) {
  ConfigHistory* const history = ServingThisSequence();
  if (!history) return {};
  if (!bytes && history->FilesBelow(path) != std::vector<std::string>{path}) return {};
  history->NoteWrite(path, bytes, source);
  return {path};
}

std::vector<std::string> NoteConfigReplace(const std::string& path, const std::map<std::string, std::string>& files, config::HistorySource source) {
  ConfigHistory* const history = ServingThisSequence();
  if (!history) return {};
  std::vector<std::string> noted;
  for (const std::string& there : history->FilesBelow(path)) {
    if (files.contains(there)) continue;
    history->NoteWrite(there, std::nullopt, source);
    noted.push_back(there);
  }
  for (const auto& [name, bytes] : files) {
    history->NoteWrite(name, bytes, source);
    noted.push_back(name);
  }
  return noted;
}

void DropConfigNotes(const std::vector<std::string>& paths) {
  ConfigHistory* const history = ServingThisSequence();
  if (!history) return;
  for (const std::string& path : paths) history->DropNote(path);
}

void NoteConfigMod(const std::string& id, config::HistorySource source) {
  if (ConfigHistory* const history = ServingThisSequence()) history->NoteMod(id, source);
}

}  // namespace crescent
