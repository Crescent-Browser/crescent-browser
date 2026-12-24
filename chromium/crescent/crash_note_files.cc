// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_note_files.h"

#include <algorithm>
#include <ctime>
#include <functional>
#include <string>

#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#else
#include <native/core/fs/fs.h>
#endif

namespace crescent {

namespace {

bool IsCrashFileName(const base::FilePath& name) { return name.MatchesExtension(FILE_PATH_LITERAL(".dmp")); }

#if BUILDFLAG(IS_WIN)
enum class Found { kFolder, kAbsent, kLink, kNotKnown };
// Asked of the system itself: base::IsLink says "no link" when it could not look, and Chromium's "not found" stands for a path that is gone too.
Found LookAt(const base::FilePath& path) {
  const DWORD attributes = ::GetFileAttributesW(path.value().c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) return ::GetLastError() == ERROR_FILE_NOT_FOUND ? Found::kAbsent : Found::kNotKnown;
  if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return Found::kLink;  // a link or a junction
  return attributes & FILE_ATTRIBUTE_DIRECTORY ? Found::kFolder : Found::kNotKnown;
}
#endif

}  // namespace

#if BUILDFLAG(IS_WIN)
std::optional<std::vector<base::Time>> CrashFileTimes(const base::FilePath& folder, bool& complete) {
  complete = true;
  if (LookAt(folder) != Found::kFolder) return std::nullopt;
  std::vector<base::Time> times;
  const base::FilePath reports = folder.AppendASCII("reports");  // where Crashpad keeps its files on Windows
  switch (LookAt(reports)) {
    case Found::kFolder: break;
    case Found::kAbsent: return times;
    case Found::kLink: return std::nullopt;
    case Found::kNotKnown: complete = false; return times;
  }
  // On Windows this gives one entry after the other, as the system does. (Elsewhere it reads the whole folder first.)
  base::FileEnumerator entries(reports, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                               base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  size_t read = 0;
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (++read == kMostCrashEntries) {
      complete = false;
      break;
    }
    if (!IsCrashFileName(path)) continue;
    const base::FileEnumerator::FileInfo what = entries.GetInfo();
    if (!what.IsDirectory() && !(what.find_data().dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) times.push_back(what.GetLastModifiedTime());
  }
  if (entries.GetError() != base::File::FILE_OK) complete = false;
  std::sort(times.begin(), times.end(), std::greater<>());
  return times;
}
#else
std::optional<std::vector<base::Time>> CrashFileTimes(const base::FilePath& folder, bool& complete) {
  complete = true;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder root = fs::Folder::Open(folder.value(), &opened);
  if (!root.ok()) return std::nullopt;
  std::vector<base::Time> times;
  size_t left = kMostCrashEntries;
  for (const char* name : {"new", "pending", "completed"}) {  // where Crashpad keeps its files on macOS and Linux
    const fs::Folder part = root.OpenChild(name, &opened);
    if (opened == fs::OpenResult::kMissing) continue;
    if (opened == fs::OpenResult::kLink) return std::nullopt;
    if (!part.ok()) {
      complete = false;
      continue;
    }
    bool more = false;
    int error = 0;
    const std::vector<std::string> entries = part.NamesUpTo(left - 1, &more, &error);  // it reads one more than it gives, to say that there is more
    left -= entries.size();  // at least one is left
    if (more || error != 0) complete = false;
    for (const std::string& entry : entries) {
      if (!IsCrashFileName(base::FilePath(entry))) continue;
      fs::EntryStat what;
      const fs::PathKind kind = part.StatOfEntry(entry, &what);
      if (kind == fs::PathKind::kFile) times.push_back(base::Time::FromTimeT(static_cast<time_t>(what.modified_ns / 1'000'000'000)));
      else if (kind == fs::PathKind::kInaccessible) complete = false;  // kAbsent: it went away while the folder was listed
    }
    if (more) break;
  }
  std::sort(times.begin(), times.end(), std::greater<>());
  return times;
}
#endif

}  // namespace crescent
