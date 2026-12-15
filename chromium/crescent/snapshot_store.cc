// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/snapshot_store.h"

#include <algorithm>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/system/sys_info.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_service.h"
#include "crescent/native/core/snapshot/snapshot.h"

namespace crescent {
namespace {

// One sequence for every Profile's store: writes and reads never overlap, and a delete waits for a save before it.
scoped_refptr<base::SequencedTaskRunner> Runner() {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN}));
  return *runner;
}

base::FilePath FileOf(const base::FilePath& folder, const std::string& id) { return folder.AppendASCII(id + ".html"); }

// A file the index doesn't know (the index was lost, or a write stopped between the file and the index), from its head. A file that can't be read
// as a snapshot is still listed, so its space is counted and it can be deleted.
SnapshotEntry EntryOfFile(const base::FilePath& path, const std::string& id, const base::FileEnumerator::FileInfo& file) {
  std::string head;
  head.resize(128 * 1024);
  const std::optional<size_t> read = base::ReadFile(path, base::as_writable_byte_span(head));
  head.resize(read.value_or(0));
  const snapshot::Info info = snapshot::Inspect(head);
  SnapshotEntry e;
  e.id = id;
  if (info.ok) {
    e.url = info.source;
    e.title = info.title;
    e.site = info.site;
  } else {
    e.title = "A damaged snapshot";
  }
  e.mode = info.ok && info.mode == "reader" ? "reader" : "page";
  e.bytes = file.GetSize();
  // When it was taken, from its head (a copied or restored file is newer on the disk); else when the file was written.
  const std::optional<int64_t> captured = info.ok ? SnapshotCapturedMs(info.captured) : std::nullopt;
  e.captured_ms = captured.value_or(file.GetLastModifiedTime().InMillisecondsSinceUnixEpoch());
  return e;
}

// The index, with every snapshot file in the folder: entries whose file is gone are dropped, and files it doesn't know are added from their heads.
// Each entry counts the file's size on the disk, so the limit counts every file.
std::vector<SnapshotEntry> ReadIndex(const base::FilePath& folder) {
  std::string text;
  std::vector<SnapshotEntry> indexed;
  if (base::ReadFileToString(folder.AppendASCII(kSnapshotIndexName), &text)) indexed = ParseSnapshotIndex(text);
  std::vector<SnapshotEntry> entries;
  base::FileEnumerator files(folder, false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("*.html"));
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    const std::string id = path.BaseName().RemoveExtension().MaybeAsASCII();
    if (!IsSnapshotId(id)) continue;
    auto known = std::find_if(indexed.begin(), indexed.end(), [&](const SnapshotEntry& e) { return e.id == id; });
    if (known == indexed.end()) {
      entries.push_back(EntryOfFile(path, id, files.GetInfo()));
      continue;
    }
    SnapshotEntry e = std::move(*known);
    indexed.erase(known);
    e.bytes = files.GetInfo().GetSize();
    entries.push_back(std::move(e));
  }
  std::stable_sort(entries.begin(), entries.end(), [](const SnapshotEntry& a, const SnapshotEntry& b) { return a.captured_ms > b.captured_ms; });
  return entries;
}

bool WriteIndex(const base::FilePath& folder, const std::vector<SnapshotEntry>& entries) {
  return base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(kSnapshotIndexName), SnapshotIndexText(entries),
                                                        "CrescentSnapshotIndex");
}

int64_t DiskFree(const base::FilePath& folder) {
  base::FilePath probe = folder;
  while (!probe.empty() && !base::PathExists(probe) && probe != probe.DirName()) probe = probe.DirName();
  return base::SysInfo::AmountOfFreeDiskSpace(probe).value_or(-1);
}

SnapshotSaveResult SaveOnRunner(base::FilePath folder, int64_t limit, std::string html, SnapshotEntry entry) {
  SnapshotSaveResult result;
  std::vector<SnapshotEntry> entries = ReadIndex(folder);
  entry.bytes = static_cast<int64_t>(html.size());
  result.space = SnapshotFits(SnapshotBytesUsed(entries), entry.bytes, limit, DiskFree(folder));
  if (result.space != SnapshotSpace::kFits) return result;
  if (!base::CreateDirectory(folder)) return result;
  if (!base::ImportantFileWriter::WriteFileAtomically(FileOf(folder, entry.id), html, "CrescentSnapshot")) return result;
  const std::string id = entry.id;
  std::erase_if(entries, [&](const SnapshotEntry& e) { return e.id == id; });
  entries.insert(entries.begin(), std::move(entry));
  result.written = WriteIndex(folder, entries);
  // No file the index doesn't know: it would take space the limit doesn't count.
  if (!result.written) base::DeleteFile(FileOf(folder, id));
  return result;
}

std::optional<std::string> ReadOnRunner(base::FilePath folder, std::string id) {
  std::string html;
  if (!IsSnapshotId(id) || !base::ReadFileToStringWithMaxSize(FileOf(folder, id), &html, 64 * 1024 * 1024)) return std::nullopt;
  return html;
}

SnapshotListing ListOnRunner(base::FilePath folder) {
  SnapshotListing listing;
  listing.entries = ReadIndex(folder);
  std::stable_sort(listing.entries.begin(), listing.entries.end(),
                   [](const SnapshotEntry& a, const SnapshotEntry& b) { return a.captured_ms > b.captured_ms; });
  listing.used = SnapshotBytesUsed(listing.entries);
  listing.disk_free = DiskFree(folder);
  return listing;
}

std::vector<SnapshotFileFact> FilesOnRunner(base::FilePath folder) {
  std::vector<SnapshotFileFact> facts;
  base::FileEnumerator files(folder, false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("*.html"));
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    const std::string id = path.BaseName().RemoveExtension().MaybeAsASCII();
    if (!IsSnapshotId(id)) continue;
    // A file with no readable time is kept: its time comes out before 1970, which the rule reads as unknown.
    facts.push_back({id, files.GetInfo().GetLastModifiedTime().InMillisecondsSinceUnixEpoch()});
  }
  return facts;
}

void DeleteOnRunner(base::FilePath folder, std::vector<std::string> ids, bool all) {
  std::vector<SnapshotEntry> entries = ReadIndex(folder);
  if (all) {
    base::FileEnumerator files(folder, false, base::FileEnumerator::FILES, FILE_PATH_LITERAL("*.html"));
    for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
      if (IsSnapshotId(path.BaseName().RemoveExtension().MaybeAsASCII())) base::DeleteFile(path);
    }
    entries.clear();
  } else {
    for (const std::string& id : ids) {
      if (!IsSnapshotId(id)) continue;
      base::DeleteFile(FileOf(folder, id));
      std::erase_if(entries, [&](const SnapshotEntry& e) { return e.id == id; });
    }
  }
  if (base::PathExists(folder)) WriteIndex(folder, entries);
}

}  // namespace

base::FilePath SnapshotFolder(Profile* profile) { return profile->GetPath().AppendASCII(kSnapshotFolderName); }

void SaveSnapshot(Profile* profile, std::string html, SnapshotEntry entry, base::OnceCallback<void(SnapshotSaveResult)> done) {
  const int limit_gb = profile->GetPrefs()->GetInteger(kSnapshotLimitPref);
  Runner()->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&SaveOnRunner, SnapshotFolder(profile), SnapshotLimitBytes(IsSnapshotLimitChoice(limit_gb) ? limit_gb : kDefaultSnapshotLimitGb),
                                std::move(html), std::move(entry)),
      std::move(done));
}

void ReadSnapshot(Profile* profile, std::string id, base::OnceCallback<void(std::optional<std::string>)> done) {
  Runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadOnRunner, SnapshotFolder(profile), std::move(id)), std::move(done));
}

void ListSnapshots(Profile* profile, base::OnceCallback<void(SnapshotListing)> done) {
  Runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ListOnRunner, SnapshotFolder(profile)), std::move(done));
}

void ListSnapshotFiles(Profile* profile, base::OnceCallback<void(std::vector<SnapshotFileFact>)> done) {
  Runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&FilesOnRunner, SnapshotFolder(profile)), std::move(done));
}

void DeleteSnapshots(Profile* profile, std::vector<std::string> ids, bool all, base::OnceClosure done) {
  Runner()->PostTaskAndReply(FROM_HERE, base::BindOnce(&DeleteOnRunner, SnapshotFolder(profile), std::move(ids), all), std::move(done));
}

std::string NewSnapshotId() { return base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16))); }

}  // namespace crescent
