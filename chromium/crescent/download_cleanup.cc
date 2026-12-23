// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_cleanup.h"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"

namespace crescent {
namespace {

// The file is a list of fields, each ended by a NUL, which no path, id or number has, and the last is "E". A file that does not read whole as this is not used at all
// and is kept aside: records that are lost only mean that files stay.
constexpr char kHeader[] = "crescent-download-cleanup/1";
constexpr size_t kRecordFields = 18;

struct Store {
  Store();
  ~Store();
  int64_t last_sweep_ms = 0;
  std::vector<config::CleanupRecord> records;
  std::map<std::string, std::string> guids;  // by the record's path
  std::set<std::string> moving;              // the paths of records whose move was written down before it was made
  std::vector<TrashedDownload> trashed;
};

Store::Store() = default;
Store::~Store() = default;

base::Lock& StoreLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

struct PresentRules {
  PresentRules();
  ~PresentRules();
  base::Lock lock;  // held only to copy: the UI thread takes it
  uint64_t generation = 0;
  config::DownloadsResolved rules;
};

PresentRules::PresentRules() = default;
PresentRules::~PresentRules() = default;

PresentRules& Present() {
  static base::NoDestructor<PresentRules> present;
  return *present;
}

uint64_t RulesGeneration() {
  PresentRules& present = Present();
  base::AutoLock lock(present.lock);
  return present.generation;
}

std::vector<std::string> Fields(const std::string& text) {
  std::vector<std::string> fields;
  size_t start = 0;
  for (size_t end = text.find('\0'); end != std::string::npos; end = text.find('\0', start)) {
    fields.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  return fields;
}

// True: `text` read whole.
bool Parse(const std::string& text, Store* store) {
  const std::vector<std::string> fields = Fields(text);
  if (text.empty() || text.back() != '\0' || fields.size() < 3 || fields[0] != kHeader || !base::StringToInt64(fields[1], &store->last_sweep_ms)) return false;
  size_t at = 2;
  while (at < fields.size()) {
    if (fields[at] == "E") return at + 1 == fields.size();
    if (fields[at] == "R" && at + kRecordFields <= fields.size()) {
      const std::string& moving = fields[at + 3];
      std::array<int64_t, 7> number = {};
      std::array<uint64_t, 6> id = {};
      bool ok = moving == "0" || moving == "1";
      for (size_t i = 0; ok && i < id.size(); ++i) ok = base::StringToUint64(fields[at + 4 + i], &id[i]);
      // size, modified, changed, completed, seen, failed attempts, failed at
      constexpr std::array<size_t, 7> kPlaces = {10, 11, 12, 13, 15, 16, 17};
      for (size_t i = 0; ok && i < kPlaces.size(); ++i) ok = base::StringToInt64(fields[at + kPlaces[i]], &number[i]);
      if (!ok) return false;
      config::CleanupRecord record;
      record.path = fields[at + 1];
      record.folder.real_path = base::FilePath::FromUTF8Unsafe(record.path).DirName().AsUTF8Unsafe();
      record.folder.identity = {id[0], id[1], id[2]};
      record.file = {id[3], id[4], id[5]};
      record.size = number[0];
      record.modified_ns = number[1];
      record.changed_ns = number[2];
      record.completed_ms = number[3];
      record.rule_id = fields[at + 14];
      record.seen_ms = number[4];
      record.failed_attempts = static_cast<int>(number[5]);
      record.failed_ms = number[6];
      store->guids[record.path] = fields[at + 2];
      if (moving == "1") store->moving.insert(record.path);
      store->records.push_back(std::move(record));
      at += kRecordFields;
    } else if (fields[at] == "T" && at + 3 <= fields.size()) {
      store->trashed.push_back({fields[at + 1], fields[at + 2]});
      at += 3;
    } else {
      return false;
    }
  }
  return false;
}

// False: the file is there and cannot be read, or cannot be kept aside, so nothing is done and it is not written over.
bool Load(const base::FilePath& path, Store* store) {
  std::string text;
  if (!base::ReadFileToString(path, &text)) return !base::PathExists(path);
  if (Parse(text, store)) return true;
  store->last_sweep_ms = 0;
  store->records.clear();
  store->guids.clear();
  store->moving.clear();
  store->trashed.clear();
  return base::Move(path, base::GetUniquePath(path.AddExtensionASCII("damaged")));
}

void Remember(Store* store, const config::CleanupRecord& record) {
  store->trashed.push_back({store->guids[record.path], record.rule_id});
  if (store->trashed.size() > kMaxTrashedDownloads) store->trashed.erase(store->trashed.begin());
}

void Drop(Store* store, size_t at) {
  store->guids.erase(store->records[at].path);
  store->moving.erase(store->records[at].path);
  store->records.erase(store->records.begin() + at);
}

bool Save(const base::FilePath& path, const Store& store) {
  std::string text;
  const auto add = [&text](const std::string& field) {
    text += field;
    text.push_back('\0');
  };
  add(kHeader);
  add(base::NumberToString(store.last_sweep_ms));
  for (const config::CleanupRecord& record : store.records) {
    add("R");
    add(record.path);
    const auto guid = store.guids.find(record.path);
    add(guid == store.guids.end() ? std::string() : guid->second);
    add(store.moving.contains(record.path) ? "1" : "0");
    for (const config::FileIdentity& id : {record.folder.identity, record.file}) {
      add(base::NumberToString(id.volume));
      add(base::NumberToString(id.high));
      add(base::NumberToString(id.low));
    }
    add(base::NumberToString(record.size));
    add(base::NumberToString(record.modified_ns));
    add(base::NumberToString(record.changed_ns));
    add(base::NumberToString(record.completed_ms));
    add(record.rule_id);
    add(base::NumberToString(record.seen_ms));
    add(base::NumberToString(record.failed_attempts));
    add(base::NumberToString(record.failed_ms));
  }
  for (const TrashedDownload& entry : store.trashed) {
    add("T");
    add(entry.guid);
    add(entry.rule_id);
  }
  add("E");
  return base::ImportantFileWriter::WriteFileAtomically(path, text);
}

}  // namespace

TrashedDownload::TrashedDownload() = default;
TrashedDownload::TrashedDownload(std::string guid, std::string rule_id) : guid(std::move(guid)), rule_id(std::move(rule_id)) {}
TrashedDownload::TrashedDownload(const TrashedDownload&) = default;
TrashedDownload::TrashedDownload(TrashedDownload&&) = default;
TrashedDownload& TrashedDownload::operator=(const TrashedDownload&) = default;
TrashedDownload& TrashedDownload::operator=(TrashedDownload&&) = default;
TrashedDownload::~TrashedDownload() = default;

CleanupOutcome::CleanupOutcome() = default;
CleanupOutcome::CleanupOutcome(const CleanupOutcome&) = default;
CleanupOutcome::CleanupOutcome(CleanupOutcome&&) = default;
CleanupOutcome& CleanupOutcome::operator=(const CleanupOutcome&) = default;
CleanupOutcome& CleanupOutcome::operator=(CleanupOutcome&&) = default;
CleanupOutcome::~CleanupOutcome() = default;

void SetDownloadCleanupRules(config::DownloadsResolved rules) {
  PresentRules& present = Present();
  base::AutoLock lock(present.lock);
  if (present.rules == rules) return;
  present.rules = std::move(rules);
  ++present.generation;
}

bool RecordDownloadForCleanup(const base::FilePath& store_path, config::CleanupRecord record, const std::string& guid) {
  const std::string path = record.path;
  const config::FileIdentity file = record.file;
  base::AutoLock lock(StoreLock());
  Store store;
  if (!Load(store_path, &store)) return false;
  if (!config::AddCleanupRecord(&store.records, std::move(record), file)) return false;
  store.guids[path] = guid;
  store.moving.erase(path);
  return Save(store_path, store);
}

CleanupOutcome SweepDownloadCleanup(const base::FilePath& store_path, int64_t now_ms, const TrashFile& trash) {
  CleanupOutcome outcome;
  base::AutoLock lock(StoreLock());
  Store store;
  if (!base::PathExists(store_path) || !Load(store_path, &store)) return outcome;
  // A move that was written down and never finished: the browser stopped in between. It is not made again; a file that is no longer there as recorded has its mark.
  for (size_t i = 0; i < store.records.size();) {
    if (!store.moving.contains(store.records[i].path)) {
      ++i;
      continue;
    }
    if (!IsRecordedDownloadFile(store.records[i])) Remember(&store, store.records[i]);
    Drop(&store, i);
  }
  outcome.trashed = store.trashed;
  uint64_t generation = 0;
  {
    PresentRules& present = Present();
    base::AutoLock rules_lock(present.lock);
    generation = present.generation;
    // The days are the rule's as it reads now.
    for (config::CleanupRecord& record : store.records) record.clean_after_days = config::CleanAfterDaysOf(present.rules, record.rule_id);
  }
  const config::CleanupSweep sweep = config::BeginCleanupSweep(&store.records, &store.last_sweep_ms, now_ms);
  // Kept before anything is moved: a sweep that does not end is still a sweep.
  if (!Save(store_path, store)) return outcome;
  size_t moves = 0;
  for (size_t i = 0; i < store.records.size() && RulesGeneration() == generation;) {
    config::CleanupRecord& record = store.records[i];
    const base::FilePath path = base::FilePath::FromUTF8Unsafe(record.path);
    const config::ResolvedFolder folder = ResolveDownloadFolder(path.DirName()).value_or(config::ResolvedFolder());
    const config::CleanupAction action = config::DecideCleanup(record, LookAtDownloadFile(path), folder, sweep);
    if (action == config::CleanupAction::kKeep || (action == config::CleanupAction::kTrash && moves == config::kMaxCleanupPerPass)) {
      ++i;
      continue;
    }
    if (action == config::CleanupAction::kDrop) {
      Drop(&store, i);
      Save(store_path, store);
      continue;
    }
    ++moves;
    store.moving.insert(record.path);
    // Without the note on disk there is no move.
    if (!Save(store_path, store)) break;
    const TrashResult result = trash.Run(record);
    store.moving.erase(record.path);
    if (result == TrashResult::kMoved) {
      outcome.moved.push_back(path.BaseName().AsUTF8Unsafe() + " (rule " + record.rule_id + ")");
      Remember(&store, record);
      Drop(&store, i);
    } else if (result == TrashResult::kNotTheFile || !config::NoteCleanupFailure(&record, now_ms)) {
      Drop(&store, i);
    } else {
      ++i;
    }
    Save(store_path, store);
  }
  outcome.trashed = store.trashed;
  return outcome;
}

std::vector<TrashedDownload> ReadTrashedDownloads(const base::FilePath& store_path) {
  base::AutoLock lock(StoreLock());
  Store store;
  if (!Load(store_path, &store)) return {};
  return store.trashed;
}

}  // namespace crescent
