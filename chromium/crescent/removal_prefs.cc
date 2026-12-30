// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/removal_prefs.h"

#include "crescent/removal_ledger.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "components/prefs/pref_service.h"
#include "crescent/folder_registry.h"
#include "crescent/browser_import.h"
#include "crescent/imported_state.h"
#include "crescent/phone_sync_files.h"
#include "crescent/workspace_registry.h"

namespace crescent {

namespace {
std::set<PrefService*>& RemovedTogether() {
  static base::NoDestructor<std::set<PrefService*>> prefs;
  return *prefs;
}
}  // namespace

ScopedOneRemoval::ScopedOneRemoval(PrefService* prefs) : prefs_(prefs) { RemovedTogether().insert(prefs); }
ScopedOneRemoval::~ScopedOneRemoval() {
  RemovedTogether().erase(prefs_);
  prefs_->CommitPendingWrite();
}
void CommitRemoval(PrefService* prefs) {
  if (!RemovedTogether().contains(prefs)) prefs->CommitPendingWrite();
}

namespace {

std::string Text(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

std::set<std::string> IdsOf(const base::DictValue& dict, const char* list) {
  std::set<std::string> out;
  const base::ListValue* records = dict.FindList(list);
  if (!records) return out;
  for (const base::Value& value : *records) {
    const base::DictValue* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (id && !id->empty()) out.insert(*id);
  }
  return out;
}

// The ids of the Spaces that are drafts (a Space the person is still making): never marked, whatever the reason.
std::set<std::string> DraftIds(const base::DictValue& registry) {
  std::set<std::string> out;
  const base::ListValue* spaces = registry.FindList("spaces");
  if (!spaces) return out;
  for (const base::Value& value : *spaces) {
    const base::DictValue* record = value.GetIfDict();
    if (record && IsDraftSpaceRecord(*record) && record->FindString("id")) out.insert(*record->FindString("id"));
  }
  return out;
}

// What a write named a reason for, by Profile, since the check last looked (QA only).
std::map<PrefService*, std::set<std::string>>& Declared() {
  static base::NoDestructor<std::map<PrefService*, std::set<std::string>>> declared;
  return *declared;
}
// The ids each Profile's two lists held when the check last looked (QA only).
struct Seen {
  bool known = false;
  std::set<std::string> spaces, folders;
};
std::map<PrefService*, Seen>& SeenLists() {
  static base::NoDestructor<std::map<PrefService*, Seen>> seen;
  return *seen;
}
int g_undeclared = 0;

void Complain(const char* list, const std::set<std::string>& ids) {
  if (ids.empty()) return;
  g_undeclared += static_cast<int>(ids.size());
  LOG(ERROR) << "removals: " << ids.size() << " " << list << " id(s) left a list with no marker and no named reason";
}

void WriteList(PrefService* prefs, const char* key, base::DictValue value, removals::Why why, bool spaces) {
  const base::DictValue& old = prefs->GetDict(key);
  const char* list = spaces ? "spaces" : "folders";
  const std::set<std::string> before = IdsOf(old, list), after = IdsOf(value, list);
  std::set<std::string> dropped;
  for (const std::string& id : before)
    if (!after.count(id)) dropped.insert(id);
  if (spaces) {
    for (const std::string& draft : DraftIds(old)) dropped.erase(draft);
  }
  std::vector<removals::Marker> added;
  if (!dropped.empty()) {
    if (removals::WritesMarker(why)) {
      for (const std::string& id : dropped) added.push_back(NewMarker(spaces ? removals::kSpace : removals::kFolder, id, prefs));
    }
    if (CheckingRemovals()) Declared()[prefs].insert(dropped.begin(), dropped.end());  // (a marker or a named reason: the check at the next look finds nothing to say of these)
  }
  if (!added.empty()) AddMarkers(prefs, added);
  prefs->SetDict(key, std::move(value));
  // A thing that is in the list again is not deleted: its marker ends.
  std::vector<removals::Marker> markers = ReadRemovalMarkers(prefs);
  if (!markers.empty()) {
    removals::Present present;
    (spaces ? present.spaces : present.folders) = after;
    std::set<std::string> withdrawn;
    removals::DropPresent(&markers, present, false, !spaces, spaces, &withdrawn);
    if (!withdrawn.empty()) RemovalLedger::Get()->Ended(withdrawn);
  }
  if (!added.empty()) CommitRemoval(prefs);
}

}  // namespace

namespace {
// One entry of the list as a marker; false when it is not whole (an id that cannot be carried, a thing that is too long, a type that is none).
bool MarkerOf(const base::Value& value, removals::Marker* marker) {
  const base::DictValue* dict = value.GetIfDict();
  if (!dict) return false;
  marker->id = Text(*dict, "id");
  marker->thing = Text(*dict, "thing");
  marker->type = Text(*dict, "type");
  marker->vault = Text(*dict, "vault");
  marker->hub = Text(*dict, "hub");
  removals::SetMovedTo(marker, Text(*dict, "to"), Text(*dict, "to_profile"));
  return removals::MarkerIsWhole(*marker);
}
size_t g_invalid_markers = 0;
}  // namespace

std::vector<removals::Marker> ReadRemovalMarkers(PrefService* prefs) {
  std::vector<removals::Marker> out;
  if (!prefs->FindPreference(kRemovalMarkersPref)) return out;
  size_t invalid = 0;
  for (const base::Value& value : prefs->GetList(kRemovalMarkersPref)) {
    removals::Marker marker;
    if (MarkerOf(value, &marker)) out.push_back(std::move(marker));
    else ++invalid;
  }
  // An entry that is not whole is not used, and is not thrown away: it stays in the list (WriteRemovalMarkers) and is told, once for each change of how many there are.
  if (invalid != g_invalid_markers) LOG(ERROR) << "removals: " << invalid << " deletion marker(s) in the preferences are not valid; they are kept and not used";
  g_invalid_markers = invalid;
  return out;
}

size_t InvalidMarkerCount() {
  return g_invalid_markers;
}

void WriteRemovalMarkers(PrefService* prefs, const std::vector<removals::Marker>& markers) {
  base::ListValue list;
  // What the list holds that is not a whole marker stays as it is.
  if (prefs->FindPreference(kRemovalMarkersPref)) {
    for (const base::Value& value : prefs->GetList(kRemovalMarkersPref)) {
      removals::Marker unused;
      if (!MarkerOf(value, &unused)) list.Append(value.Clone());
    }
  }
  for (const removals::Marker& marker : markers) {
    base::DictValue dict;
    dict.Set("id", marker.id);
    dict.Set("thing", marker.thing);
    dict.Set("type", marker.type);
    if (!marker.vault.empty()) dict.Set("vault", marker.vault);
    if (!marker.hub.empty()) dict.Set("hub", marker.hub);
    if (!marker.to.empty()) {
      dict.Set("to", marker.to);
      dict.Set("to_profile", marker.to_profile);
    }
    list.Append(std::move(dict));
  }
  prefs->SetList(kRemovalMarkersPref, std::move(list));
}

namespace {
std::map<std::pair<const PrefService*, std::string>, std::pair<std::string, std::string>>& MovedAway() {
  static base::NoDestructor<std::map<std::pair<const PrefService*, std::string>, std::pair<std::string, std::string>>> moved;
  return *moved;
}
}  // namespace

ScopedMovedAway::ScopedMovedAway(const PrefService* from, const std::map<std::string, std::string>& to, const std::string& to_profile) {
  for (const auto& [thing, there] : to) {
    MovedAway()[{from, thing}] = {there, to_profile};
    things_.emplace(from, thing);
  }
}
ScopedMovedAway::~ScopedMovedAway() {
  for (const auto& thing : things_) MovedAway().erase(thing);
}

removals::Marker NewMarker(const char* type, const std::string& thing, const PrefService* of) {
  removals::Marker marker;
  marker.id = base::HexEncode(base::RandBytesAsVector(8));  // 16 characters of 0-9 and A-F
  marker.type = type;
  marker.thing = thing;
  if (const auto moved = MovedAway().find({of, thing}); moved != MovedAway().end()) removals::SetMovedTo(&marker, moved->second.first, moved->second.second);
  return marker;
}

namespace {
enum class SyncKnown { kUnknown, kNone, kInUse };
SyncKnown g_sync_known = SyncKnown::kUnknown;
std::vector<base::OnceClosure>& WaitForSyncKnown() {
  static base::NoDestructor<std::vector<base::OnceClosure>> waiting;
  return *waiting;
}
void SetSyncKnown(SyncKnown known) {
  g_sync_known = known;
  for (base::OnceClosure& then : std::exchange(WaitForSyncKnown(), {})) std::move(then).Run();
}
RemovalLedger::PrefsSource& Source();  // (defined with the ledger below)
}  // namespace

bool MarkersAreWanted() {
  return g_sync_known != SyncKnown::kNone;
}

void WhenSyncIsKnown(base::OnceClosure then) {
  if (g_sync_known != SyncKnown::kUnknown) std::move(then).Run();
  else WaitForSyncKnown().push_back(std::move(then));
}

void NoteSyncInUse() {
  SetSyncKnown(SyncKnown::kInUse);
}

void NoteThisComputerDoesNotSync() {
  if (g_sync_known == SyncKnown::kInUse) return;  // a role started meanwhile
  SetSyncKnown(SyncKnown::kNone);
  // Markers written before this was known (the start) are cleared: nothing will ever read them.
  if (Source())
    for (PrefService* prefs : Source().Run()) {
      if (!prefs->FindPreference(kRemovalMarkersPref) || ReadRemovalMarkers(prefs).empty()) continue;
      WriteRemovalMarkers(prefs, {});
      prefs->CommitPendingWrite();
    }
}

void AddMarkers(PrefService* prefs, const std::vector<removals::Marker>& added) {
  if (!prefs->FindPreference(kRemovalMarkersPref)) return;
  if (!MarkersAreWanted()) return;  // (this computer is known not to sync: a deletion has no Hub to follow to)
  std::vector<removals::Marker> markers = ReadRemovalMarkers(prefs);
  // A marker that has ended (and waits for its write) is never taken away here: it stays until the file says it is finished. A thing deleted again after an undo gets a marker of its own beside it.
  bool changed = false;
  for (const removals::Marker& marker : added) {
    const auto open_one = std::find_if(markers.begin(), markers.end(), [&](const removals::Marker& have) { return have.thing == marker.thing && have.type == marker.type && !RemovalLedger::Get()->IsEnded(have.id); });
    if (open_one != markers.end() && open_one->to.empty() && !marker.to.empty()) {  // (it says where the thing went from now on)
      open_one->to = marker.to;
      open_one->to_profile = marker.to_profile;
      changed = true;
    }
    if (open_one != markers.end() || !removals::MarkerIsWhole(marker)) continue;
    markers.push_back(marker);
    changed = true;
  }
  if (markers.size() > kMaxMarkers) {  // (a Profile no Hub ever reads: never more than this, the oldest go)
    markers.erase(markers.begin(), markers.begin() + static_cast<std::ptrdiff_t>(markers.size() - kMaxMarkers));
    changed = true;
  }
  if (changed) WriteRemovalMarkers(prefs, markers);
}

void SetImportedLibrary(PrefService* prefs, base::DictValue library, removals::Why why) {
  std::vector<removals::Marker> added;
  if (removals::WritesMarker(why))
    for (const std::string& page : ImportedPinsGoneBetween(prefs->GetDict(kImportedLibraryPref), library)) added.push_back(NewMarker(removals::kPin, page, prefs));
  if (!added.empty()) AddMarkers(prefs, added);
  if (library.empty()) prefs->ClearPref(kImportedLibraryPref);
  else prefs->SetDict(kImportedLibraryPref, std::move(library));
  if (!added.empty()) CommitRemoval(prefs);
}

void SetSpaceRegistry(PrefService* prefs, base::DictValue registry, removals::Why why) {
  WriteList(prefs, kWorkspaceRegistryPref, std::move(registry), why, /*spaces=*/true);
}

void SetSidebarFolders(PrefService* prefs, base::DictValue folders, removals::Why why) {
  WriteList(prefs, kSidebarFoldersPref, std::move(folders), why, /*spaces=*/false);
}

bool CheckingRemovals() {
  static const bool on = [] {
    if (!base::CommandLine::InitializedForCurrentProcess()) return false;
#if !defined(OFFICIAL_BUILD)
    // A test's check: never in an official (release) build, and only with --use-mock-keychain, like the other QA switches.
    const base::CommandLine* line = base::CommandLine::ForCurrentProcess();
    return line && line->HasSwitch("use-mock-keychain") && (line->HasSwitch("crescent-check-removals") || line->HasSwitch("crescent-phone-sync-qa"));
#else
    return false;
#endif
  }();
  return on;
}

void CheckRemovals(PrefService* prefs) {
  if (!CheckingRemovals() || !prefs->FindPreference(kWorkspaceRegistryPref) || !prefs->FindPreference(kSidebarFoldersPref)) return;
  Seen now;
  now.known = true;
  now.spaces = IdsOf(prefs->GetDict(kWorkspaceRegistryPref), "spaces");
  now.folders = IdsOf(prefs->GetDict(kSidebarFoldersPref), "folders");
  std::set<std::string> marked;
  for (const removals::Marker& marker : ReadRemovalMarkers(prefs)) marked.insert(marker.thing);
  std::set<std::string> declared;
  if (const auto it = Declared().find(prefs); it != Declared().end()) {
    declared = std::move(it->second);
    Declared().erase(it);
  }
  Seen& last = SeenLists()[prefs];
  if (last.known) {
    for (const std::string& draft : DraftIds(prefs->GetDict(kWorkspaceRegistryPref))) marked.insert(draft);
    // (a marker may have ended since the drop: the ledger's file says so; what ended was marked when it left)
    std::set<std::string> ended = marked;
    ended.insert(declared.begin(), declared.end());
    Complain("Space", removals::UndeclaredDrops(last.spaces, now.spaces, ended, false));
    Complain("folder", removals::UndeclaredDrops(last.folders, now.folders, ended, false));
  }
  last = std::move(now);
}

void DeclareDropped(PrefService* prefs, const std::set<std::string>& ids) {
  if (CheckingRemovals()) Declared()[prefs].insert(ids.begin(), ids.end());
}

void CheckDropped(PrefService* prefs, const std::set<std::string>& dropped, const std::set<std::string>& marked) {
  if (!CheckingRemovals()) return;
  std::set<std::string> declared;
  if (const auto it = Declared().find(prefs); it != Declared().end()) declared = it->second;
  std::set<std::string> ended = marked;
  ended.insert(declared.begin(), declared.end());
  Complain("pin", removals::UndeclaredDrops(dropped, {}, ended, false));
}

int UndeclaredDropCount() {
  return g_undeclared;
}

void EndMarkers(const std::set<std::string>& ids) {
  RemovalLedger::Get()->Ended(ids);
}

// ---------------------------------------------------------------- removals.json --

namespace {

constexpr int kFileVersion = 1;

std::string Serialize(const removals::File& file) {
  base::DictValue dict;
  dict.Set("version", kFileVersion);
  dict.Set("vault", file.vault);
  base::ListValue finished;
  for (const std::string& id : file.finished) finished.Append(id);
  dict.Set("finished", std::move(finished));
  if (!file.bound.empty()) {
    base::DictValue bound;
    for (const auto& [marker, hub] : file.bound) bound.Set(marker, hub);
    dict.Set("bound", std::move(bound));
  }
  std::string text;
  base::JSONWriter::Write(dict, &text);
  return text;
}

std::optional<removals::File> Parse(const std::string& text) {
  std::optional<base::DictValue> dict = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!dict || dict->FindInt("version") != kFileVersion) return std::nullopt;
  removals::File file;
  file.vault = Text(*dict, "vault");
  if (const base::ListValue* finished = dict->FindList("finished")) {
    for (const base::Value& value : *finished)
      if (value.is_string() && removals::ValidMarkerId(value.GetString())) file.finished.push_back(value.GetString());
  }
  if (const base::DictValue* bound = dict->FindDict("bound")) {
    for (const auto [marker, hub] : *bound)
      if (removals::ValidMarkerId(marker) && hub.is_string() && !hub.GetString().empty()) file.bound[marker] = hub.GetString();
  }
  return file;
}

bool WriteFile(base::FilePath path, std::string text) {
  base::CreateDirectory(path.DirName());
  return base::ImportantFileWriter::WriteFileAtomically(path, text, "CrescentRemovals");
}

scoped_refptr<base::SequencedTaskRunner> FileRunner() {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN}));
  return *runner;
}

// The preferences of the Profiles that are loaded: supplied by the host that reads Profiles (SetLoadedPrefsSource).
RemovalLedger::PrefsSource& Source() {
  static base::NoDestructor<RemovalLedger::PrefsSource> source;
  return *source;
}

}  // namespace

// static
RemovalLedger* RemovalLedger::Get() {
  static base::NoDestructor<RemovalLedger> ledger;
  return ledger.get();
}

RemovalLedger::RemovalLedger() = default;
RemovalLedger::~RemovalLedger() = default;

void RemovalLedger::SetLoadedPrefsSource(PrefsSource source) {
  Source() = std::move(source);
}

void RemovalLedger::Bind(const base::FilePath& file, const std::string& vault) {
  if (vault.empty() || file.empty()) {
    Unbind();
    return;
  }
  if (ready_ && path_ == file && file_.vault == vault) return;
  if (!ready_ && path_ == file && reading_vault_ == vault) return;  // being read
  ++generation_;
  path_ = file;
  ready_ = false;
  binding_.clear();
  ending_.clear();
  writing_.clear();
  reading_vault_ = vault;
  FileRunner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&phone_sync::ReadSyncFile, file),
                                           base::BindOnce(&RemovalLedger::OnRead, weak_factory_.GetWeakPtr(), generation_, file, vault));
}

void RemovalLedger::Unbind() {
  ++generation_;
  ready_ = false;
  ending_.clear();
  writing_.clear();
  path_.clear();
  reading_vault_.clear();
  file_ = removals::File();
}

void RemovalLedger::OnRead(uint64_t generation, base::FilePath file, std::string vault, std::optional<std::string> text) {
  if (generation != generation_ || file != path_) return;
  unreadable_ = false;
  removals::File read;
  if (!text) {
    unreadable_ = true;  // taken for an empty file: nothing is lost by it (docs/plans/removals-without-questions.md, 7.2)
  } else if (!text->empty()) {
    if (std::optional<removals::File> parsed = Parse(*text)) {
      read = std::move(*parsed);
    } else {
      unreadable_ = true;
    }
  }
  file_ = removals::ForVault(std::move(read), vault);
  ready_ = true;
  reading_vault_.clear();
  if (!waiting_ended_.empty()) {
    std::set<std::string> ended = std::move(waiting_ended_);
    waiting_ended_.clear();
    Ended(ended);
  }
}

void RemovalLedger::Write(removals::File content, base::OnceCallback<void(bool)> then) {
  FileRunner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&WriteFile, path_, Serialize(content)), std::move(then));
}

void RemovalLedger::Ended(const std::set<std::string>& ids) {
  if (ids.empty()) return;
  if (!ready_) {
    waiting_ended_.insert(ids.begin(), ids.end());
    return;
  }
  std::set<std::string> on_disk, fresh;
  for (const std::string& id : ids) {
    if (file_.IsFinished(id)) on_disk.insert(id);
    else if (!writing_.count(id)) fresh.insert(id);
    if (!file_.IsFinished(id)) ending_.insert(id);
  }
  if (!on_disk.empty()) DropEnded(on_disk);  // the file says it: dropped now
  if (fresh.empty()) return;
  writing_.insert(fresh.begin(), fresh.end());
  // The file as it will be: what is on disk, what is being written and these (a write started before this one may not have come back, and this one must not leave its ids out).
  removals::File next = file_;
  next.bound.insert(binding_.begin(), binding_.end());
  removals::Finish(&next, writing_);
  Write(next, base::BindOnce(&RemovalLedger::OnWritten, weak_factory_.GetWeakPtr(), generation_, next, fresh));
}

void RemovalLedger::KeepBindings(const std::map<std::string, std::string>& bindings) {
  if (!ready_) return;  // (asked again by the next send)
  bool fresh = false;
  for (const auto& [marker, hub] : bindings) {
    if (file_.bound.count(marker) || file_.IsFinished(marker) || writing_.count(marker)) continue;
    fresh = binding_.emplace(marker, hub).second || fresh;
  }
  if (!fresh) return;
  removals::File next = file_;
  next.bound.insert(binding_.begin(), binding_.end());
  removals::Finish(&next, writing_);
  Write(next, base::BindOnce(&RemovalLedger::OnBound, weak_factory_.GetWeakPtr(), generation_, next));
}

void RemovalLedger::OnBound(uint64_t generation, removals::File written, bool ok) {
  if (generation != generation_) return;
  write_failed_ = !ok;
  if (!ok) {
    LOG(WARNING) << "removals: removals.json could not be kept; the markers of a Profile that is not loaded wait";
    binding_.clear();  // (the next send asks again)
    return;
  }
  for (const auto& [marker, hub] : written.bound) binding_.erase(marker);
  bound_ = true;
  file_ = std::move(written);
}

void RemovalLedger::OnWritten(uint64_t generation, removals::File written, std::set<std::string> ids, bool ok) {
  if (generation != generation_) return;
  for (const std::string& id : ids) writing_.erase(id);
  write_failed_ = !ok;
  if (!ok) {
    LOG(WARNING) << "removals: removals.json could not be kept; the markers stay";  // they stay in the preferences and in `ending_`
    // Tried again by itself, after a wait that grows (2 s, 4 s ... 5 minutes): nothing else would ask once the gate has taken the snapshot for sent.
    const int64_t wait_ms = std::min<int64_t>(int64_t{2000} << std::min(failed_writes_++, 8), 300000);
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<RemovalLedger> self, uint64_t generation, std::set<std::string> ids) {
      if (self && self->generation_ == generation) self->Ended(ids);
    }, weak_factory_.GetWeakPtr(), generation, ids), base::Milliseconds(wait_ms));
    return;
  }
  failed_writes_ = 0;
  file_ = std::move(written);
  for (const std::string& id : ids) ending_.erase(id);
  DropEnded(ids);  // the file first, then the preferences
}

void RemovalLedger::DropEnded(const std::set<std::string>& ids) {
  if (!Source()) return;
  for (PrefService* prefs : Source().Run()) {
    if (!prefs->FindPreference(kRemovalMarkersPref)) continue;
    std::vector<removals::Marker> markers = ReadRemovalMarkers(prefs);
    if (removals::DropEnded(&markers, ids) == 0) continue;
    WriteRemovalMarkers(prefs, markers);
    prefs->CommitPendingWrite();
  }
}

}  // namespace crescent
