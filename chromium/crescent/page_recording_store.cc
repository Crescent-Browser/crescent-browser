// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_store.h"

#include <algorithm>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/json/values_util.h"
#include "base/logging.h"
#include "base/system/sys_info.h"
#include "build/build_config.h"
#include "crescent/page_recording_policy.h"

namespace crescent {
namespace {

constexpr int kVersion = 1;
constexpr base::FilePath::CharType kState[] = FILE_PATH_LITERAL("recording.json");
constexpr base::FilePath::CharType kFilm[] = FILE_PATH_LITERAL("film.mp4");
constexpr base::FilePath::CharType kEvents[] = FILE_PATH_LITERAL("events.jsonl");
constexpr base::FilePath::CharType kMaking[] = FILE_PATH_LITERAL("finished.mp4.making.mp4");
constexpr base::TimeDelta kPartKept = base::Hours(1);
constexpr size_t kLargestState = 8 * 1024 * 1024;

// A folder made for the person's eyes only, and a real one: a link there leads somewhere else.
bool MakePrivate(const base::FilePath& folder) {
  if (!base::CreateDirectory(folder) || base::IsLink(folder)) return false;
#if BUILDFLAG(IS_POSIX)
  return base::SetPosixFilePermissions(folder, 0700);
#else
  return true;
#endif
}

}  // namespace

StoredRecording::StoredRecording() = default;
StoredRecording::StoredRecording(StoredRecording&&) = default;
StoredRecording& StoredRecording::operator=(StoredRecording&&) = default;
StoredRecording::~StoredRecording() = default;
bool StoredRecording::Of(std::string_view owner) const {
  const std::string* by = receipt.FindString("by");
  return owner.empty() || (by && *by == owner);
}

PageRecordingStore::PageRecordingStore(base::FilePath folder) : folder_(std::move(folder)) {}
PageRecordingStore::~PageRecordingStore() = default;

base::FilePath PageRecordingStore::FolderOf(std::string_view id) const {
  return IsRecordingId(id) ? folder_.AppendASCII(id) : base::FilePath();
}

base::FilePath PageRecordingStore::Make(std::string_view id, base::Time started, std::string_view by) {
  const base::FilePath folder = FolderOf(id);
  if (folder.empty() || !MakePrivate(folder_) || base::PathExists(folder) || base::IsLink(folder)) return base::FilePath();
  if (!MakePrivate(folder)) return base::FilePath();
  if (!base::WriteFile(folder.Append(kEvents), "") || !WriteState(folder, id, "recording", started, started, base::DictValue().Set("by", by))) {
    base::DeletePathRecursively(folder);
    return base::FilePath();
  }
  return folder;
}

bool PageRecordingStore::AddEvents(std::string_view id, std::string_view lines) {
  const base::FilePath folder = FolderOf(id);
  return !folder.empty() && base::AppendToFile(folder.Append(kEvents), lines);
}

bool PageRecordingStore::WriteState(const base::FilePath& folder, std::string_view id, std::string_view state, base::Time started, base::Time since, base::DictValue receipt) {
  base::DictValue root;
  root.Set("v", kVersion);
  root.Set("id", id);
  root.Set("state", state);
  root.Set("started", base::TimeToValue(started));
  root.Set("since", base::TimeToValue(since));
  root.Set("receipt", std::move(receipt));
  const std::optional<std::string> text = base::WriteJson(root);
  return text && base::ImportantFileWriter::WriteFileAtomically(folder.Append(kState), *text);
}

bool PageRecordingStore::Finish(std::string_view id, base::Time started, base::Time now, base::DictValue receipt) {
  const base::FilePath folder = FolderOf(id);
  const std::string* said = receipt.FindString("state");
  const std::string state = said ? *said : "done";
  return !folder.empty() && base::DirectoryExists(folder) && WriteState(folder, id, state, started, now, std::move(receipt));
}

std::optional<StoredRecording> PageRecordingStore::Find(std::string_view id, std::string_view by) const {
  if (!id.empty()) {
    std::optional<StoredRecording> one = IsRecordingId(id) ? Read(FolderOf(id)) : std::nullopt;
    return one && one->Of(by) ? std::move(one) : std::nullopt;
  }
  for (StoredRecording& one : List()) {
    if (one.state != "recording" && one.Of(by)) return std::move(one);
  }
  return std::nullopt;
}

bool PageRecordingStore::NoteFinished(std::string_view id, base::DictValue finished) { return Note(id, base::DictValue().Set("finished", std::move(finished))); }

bool PageRecordingStore::Note(std::string_view id, base::DictValue more) {
  std::optional<StoredRecording> one = id.empty() ? std::nullopt : Find(id);
  if (!one || one->state == "recording") return false;
  one->receipt.Merge(std::move(more));
  return WriteState(one->folder, one->id, one->state, one->started, one->since, std::move(one->receipt));
}

bool PageRecordingStore::Remove(std::string_view id) {
  const base::FilePath folder = FolderOf(id);
  // The id is no path, and a link in its place is deleted as a link.
  return !folder.empty() && base::DeletePathRecursively(folder);
}

std::optional<StoredRecording> PageRecordingStore::Read(const base::FilePath& folder) const {
  const std::string id = folder.BaseName().MaybeAsASCII();
  if (!IsRecordingId(id) || base::IsLink(folder)) return std::nullopt;
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(folder.Append(kState), &text, kLargestState)) return std::nullopt;
  std::optional<base::DictValue> root = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!root || root->FindInt("v") != kVersion) return std::nullopt;
  const std::string* said = root->FindString("id");
  const std::string* state = root->FindString("state");
  const std::optional<base::Time> started = base::ValueToTime(root->Find("started"));
  const std::optional<base::Time> since = base::ValueToTime(root->Find("since"));
  if (!said || *said != id || !state || !started || !since) return std::nullopt;
  StoredRecording read;
  read.id = id;
  read.state = *state;
  read.started = *started;
  read.since = *since;
  read.folder = folder;
  if (base::DictValue* receipt = root->FindDict("receipt")) read.receipt = std::move(*receipt);
  return read;
}

std::vector<StoredRecording> PageRecordingStore::List() const {
  std::vector<StoredRecording> found;
  base::FileEnumerator folders(folder_, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    if (std::optional<StoredRecording> read = Read(folder)) found.push_back(std::move(*read));
  }
  std::ranges::sort(found, [](const StoredRecording& a, const StoredRecording& b) { return a.started != b.started ? a.started > b.started : a.id < b.id; });
  return found;
}

std::vector<std::string> PageRecordingStore::Recover(base::Time now, const LookAtFilm& look, std::string_view running, std::string_view finishing) {
  std::vector<std::string> kept;
  // Cut off between the folder and its state: nothing was filmed yet.
  base::FileEnumerator folders(folder_, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string id = folder.BaseName().MaybeAsASCII();
    if (IsRecordingId(id) && id != running && !base::IsLink(folder) && !base::PathExists(folder.Append(kState)) && !base::PathExists(folder.Append(kFilm))) Remove(id);
  }
  for (StoredRecording& one : List()) {
    if (one.id == running) continue;
    // What was left of a video when Crescent ended while it was made. One that is being made is written to all the time.
    if (const base::FilePath part = one.folder.Append(kMaking); one.id != finishing) {
      if (base::File::Info info; base::GetFileInfo(part, &info) && now - info.last_modified > kPartKept) base::DeleteFile(part);
    }
    if (one.state == "recording") {
      if (base::GetFileSize(one.folder.Append(kFilm)).value_or(0) == 0) {
        Remove(one.id);
        continue;
      }
      const std::optional<RecordingFilmFacts> film = look.Run(one.folder.Append(kFilm));
      base::DictValue receipt;
      if (const std::string* by = one.receipt.FindString("by")) receipt.Set("by", *by);
      receipt.Set("reason", RecordingEndName(RecordingEnd::kStoppedWorking));
      receipt.Set("verified", film.has_value());
      receipt.Set("film", one.folder.Append(kFilm).AsUTF8Unsafe());
      if (film) {
        receipt.Set("durationMs", film->length.InMillisecondsF());
        receipt.Set("bytes", static_cast<double>(film->bytes));
        receipt.Set("width", film->size.width());
        receipt.Set("height", film->size.height());
      }
      if (WriteState(one.folder, one.id, "unfinished", one.started, now, std::move(receipt))) kept.push_back(one.id);
      continue;
    }
    // A clock that was set back does not make anything older.
    if (now - one.since > kRecordingKept && one.id != finishing) Remove(one.id);
  }
  return kept;
}

int64_t PageRecordingStore::FreeBytes() const {
  // The folder may not be there yet: its nearest parent that is.
  base::FilePath at = folder_;
  while (!base::PathExists(at) && at != at.DirName()) at = at.DirName();
  return base::SysInfo::AmountOfFreeDiskSpace(at).value_or(-1);
}

}  // namespace crescent
