// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/keychain_files.h"

#include <errno.h>
#include <sys/stat.h>

#include <optional>
#include <string>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/values.h"

namespace crescent::keychain {
namespace {

constexpr int64_t kMaxRecordBytes = 4096;

// Not there (confirmed by the lookup itself), or unknown; nothing for a
// regular file, which the caller reads.
std::optional<Record> Missing(const base::FilePath& path) {
  struct stat info;
  if (lstat(path.value().c_str(), &info) == 0) {
    if (!S_ISREG(info.st_mode)) return UnknownRecord();
    return std::nullopt;
  }
  return errno == ENOENT ? AbsentRecord() : UnknownRecord();
}

// Every name in `dir`, or nothing when the directory can't be read in full.
// FileEnumerator's default policy ignores a failed open or read, and it drops
// an entry it can't stat, so it reads names only and stops on any error; the
// callers stat each name themselves.
std::optional<std::vector<base::FilePath>> ReadNames(const base::FilePath& dir) {
  base::FileEnumerator names(dir, /*recursive=*/false, base::FileEnumerator::NAMES_ONLY,
                             base::FilePath::StringType(), base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY,
                             base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  std::vector<base::FilePath> out;
  for (base::FilePath name = names.Next(); !name.empty(); name = names.Next()) out.push_back(name);
  if (names.GetError() != base::File::FILE_OK) return std::nullopt;
  return out;
}

// Whether `path` is a directory, following links, or nothing when that can't
// be told. A dangling link is not one: it holds nothing.
std::optional<bool> IsDirectoryFollowingLinks(const base::FilePath& path) {
  struct stat info;
  if (stat(path.value().c_str(), &info) == 0) return S_ISDIR(info.st_mode);
  const int error = errno;
  struct stat link;
  if (error == ENOENT && lstat(path.value().c_str(), &link) == 0 && S_ISLNK(link.st_mode)) return false;
  return std::nullopt;
}

void ListInto(const base::FilePath& path, std::vector<Entry>& out, bool top, bool& ok) {
  const auto names = ReadNames(path);
  if (!names) {
    ok = false;
    return;
  }
  for (const base::FilePath& child : *names) {
    struct stat info;
    if (lstat(child.value().c_str(), &info) != 0) {
      ok = false;
      continue;
    }
    Entry entry{child.BaseName().value(), S_ISDIR(info.st_mode), {}};
    if (top && entry.directory && (entry.name == "BrowserMetrics" || entry.name == "Crashpad"))
      ListInto(child, entry.children, /*top=*/false, ok);
    out.push_back(std::move(entry));
  }
}

}  // namespace

Record ReadRecordFile(const base::FilePath& path) {
  if (const auto missing = Missing(path)) return *missing;
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents, kMaxRecordBytes)) return UnknownRecord();
  return ParseRecord(contents);
}

void ReadProfileRecords(const base::FilePath& dir, std::vector<Record>& out) {
  const auto names = ReadNames(dir);
  if (!names) {
    out.push_back(UnknownRecord());
    return;
  }
  for (const base::FilePath& path : *names) {
    const auto directory = IsDirectoryFollowingLinks(path);
    if (!directory) {
      out.push_back(UnknownRecord());
      continue;
    }
    if (!*directory) continue;
    const base::FilePath prefs = path.Append("Preferences");
    if (const auto missing = Missing(prefs)) {
      if (missing->read == Read::kUnknown) out.push_back(*missing);
      continue;
    }
    std::string contents;
    if (!base::ReadFileToString(prefs, &contents)) {
      out.push_back(UnknownRecord());
      continue;
    }
    const auto value = base::JSONReader::Read(contents, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
    if (!value || !value->is_dict()) {
      out.push_back(UnknownRecord());
      continue;
    }
    const base::Value* record = value->GetDict().FindByDottedPath(kRecordPref);
    if (!record) continue;
    if (!record->is_string()) {
      out.push_back(UnknownRecord());
      continue;
    }
    if (!record->GetString().empty()) out.push_back(ParseRecord(record->GetString()));
  }
}

Listing ListDirectory(const base::FilePath& dir) {
  Listing listing;
  listing.ok = true;
  ListInto(dir, listing.entries, /*top=*/true, listing.ok);
  return listing;
}

}  // namespace crescent::keychain
