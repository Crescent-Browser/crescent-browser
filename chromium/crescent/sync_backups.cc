// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_backups.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <native/core/config/mod_stage.h>  // RemoveTreeOf
#include <native/core/fs/fs.h>
#endif

namespace crescent::sync_files {

namespace {
constexpr size_t kStampChars = 19;

int Digits(const std::string& text, size_t from, size_t count) {
  int value = 0;
  for (size_t i = from; i < from + count; ++i) value = value * 10 + (text[i] - '0');
  return value;
}

// The date and time in "YYYYMMDD-HHMMSS-mmm" are ones that exist (a person's folder such as "20000231-256199-000" is not a copy of ours: Stamp never writes it). The year is one a
// base::Time can hold.
bool IsRealStamp(const std::string& text) {
  const int year = Digits(text, 0, 4), month = Digits(text, 4, 2), day = Digits(text, 6, 2);
  if (year < 1601 || month < 1 || month > 12 || day < 1) return false;
  static constexpr std::array<int, 12> kDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  if (day > kDays[static_cast<size_t>(month - 1)] + (month == 2 && leap ? 1 : 0)) return false;
  return Digits(text, 9, 2) < 24 && Digits(text, 11, 2) < 60 && Digits(text, 13, 2) < 60;  // the milliseconds, 000 to 999, are any three digits
}
}  // namespace

Looked Look(const base::FilePath& path) {
  Looked looked;
#if BUILDFLAG(IS_POSIX)
  int error = 0;
  switch (fs::KindOf(path.value(), &error, &looked.names)) {
    case fs::PathKind::kAbsent:
      looked.is = Is::kAbsent;
      break;
    case fs::PathKind::kFile:
      looked.is = Is::kFile;
      break;
    case fs::PathKind::kFolder:
      looked.is = Is::kFolder;
      break;
    case fs::PathKind::kLink:
      looked.is = Is::kLink;
      break;
    case fs::PathKind::kOther:
      looked.is = Is::kOther;
      break;
    case fs::PathKind::kInaccessible:
      looked.is = Is::kUnknown;
      break;
  }
#else
  (void)path;
#endif
  return looked;
}

bool Present(const base::FilePath& path) { return Look(path).is != Is::kAbsent; }

bool LinkOrUnknown(const base::FilePath& path) {
  const Is is = Look(path).is;
  return is == Is::kLink || is == Is::kUnknown;
}

bool UsableConfigFolder(const base::FilePath& config_folder) { return !config_folder.empty() && !LinkOrUnknown(config_folder); }

std::string Stamp(base::Time now) {
  base::Time::Exploded at;
  now.UTCExplode(&at);
  return base::StringPrintf("%04d%02d%02d-%02d%02d%02d-%03d", at.year, at.month, at.day_of_month, at.hour, at.minute, at.second, at.millisecond);
}

std::optional<BackupName> ParseBackupName(const std::string& name) {
  if (name.size() < kStampChars) return std::nullopt;
  for (size_t i = 0; i < kStampChars; ++i) {
    if (i == 8 || i == 15 ? name[i] != '-' : !base::IsAsciiDigit(name[i])) return std::nullopt;
  }
  if (!IsRealStamp(name)) return std::nullopt;
  BackupName parsed{name.substr(0, kStampChars)};
  if (name.size() == kStampChars) return parsed;
  if (name[kStampChars] != '-' || !base::StringToInt(std::string_view(name).substr(kStampChars + 1), &parsed.n) || parsed.n < 2 || parsed.text() != name) {
    return std::nullopt;
  }
  return parsed;
}

std::optional<std::vector<BackupName>> ListBackups(const base::FilePath& backups) {
  std::vector<BackupName> names;
#if BUILDFLAG(IS_POSIX)
  const fs::Listing listing = fs::ListEntries(backups.value());
  if (listing.error != 0) return std::nullopt;
  for (const std::string& entry : listing.names) {
    std::optional<BackupName> name = ParseBackupName(entry);
    if (!name) continue;  // not named as this code names them: a person's own folder, left alone
    switch (Look(backups.AppendASCII(entry)).is) {
      case Is::kFolder:
        names.push_back(std::move(*name));
        break;
      case Is::kUnknown:
        return std::nullopt;
      case Is::kAbsent:  // gone since the listing
      case Is::kFile:
      case Is::kLink:  // a link is never a backup
      case Is::kOther:
        break;
    }
  }
  std::sort(names.begin(), names.end());
  return names;
#else
  return std::nullopt;
#endif
}

base::FilePath NewBackupPath(const base::FilePath& backups, base::Time now) {
  const std::optional<std::vector<BackupName>> there = ListBackups(backups);
  if (!there) return {};
  BackupName next{Stamp(now)};
  if (!there->empty() && there->back().time >= next.time) {
    if (there->back().n == std::numeric_limits<int>::max()) return {};  // no name above it
    next = BackupName{there->back().time, there->back().n + 1};
  }
  for (int tries = 0; tries < 100; ++tries) {
    const base::FilePath path = backups.AppendASCII(next.text());
    if (!Present(path)) return path;
    if (next.n == std::numeric_limits<int>::max()) return {};
    ++next.n;
  }
  return {};
}

void DropOldBackups(const base::FilePath& backups, const base::FilePath& made, size_t kept, Is kind, const std::vector<std::string>& holds, std::optional<base::Time> before,
                    const fs::Folder* of) {
#if BUILDFLAG(IS_POSIX)
  const std::optional<std::vector<BackupName>> listed = ListBackups(backups);
  if (!listed) return;
  std::vector<BackupName> names;
  for (const BackupName& name : *listed) {
    bool copy = false;
    for (const std::string& item : holds) {
      const Is is = Look(backups.AppendASCII(name.text()).AppendASCII(item)).is;
      if (is == Is::kUnknown) return;
      copy = copy || is == kind;
    }
    if (copy) names.push_back(name);
  }
  if (names.size() <= kept) return;
  size_t over = names.size() - kept;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder at_path = fs::Folder::Open(backups.value(), &opened);
  if (!at_path.ok() || (of && (!of->Id() || of->Id() != at_path.Id()))) return;
  const fs::Folder& all = of ? *of : at_path;
  for (const BackupName& name : names) {
    if (!over || (before && name.time >= Stamp(*before))) break;  // the oldest is first
    const base::FilePath path = backups.AppendASCII(name.text());
    if (path == made) continue;
    --over;
    const fs::Folder copy = all.OpenChild(name.text(), &opened);
    if (!copy.ok()) continue;
    for (const std::string& item : holds) {
      const fs::PathKind now = copy.Kind(item);
      if (kind == Is::kFolder && now == fs::PathKind::kFolder) config::RemoveTreeOf(copy, item);  // the copy of a folder is one thing
      if (kind == Is::kFile && now == fs::PathKind::kFile) copy.Unlink(item);
    }
    all.RemoveFolder(name.text());  // stays while something is in it
  }
#else
  (void)backups;
  (void)made;
  (void)kept;
  (void)kind;
  (void)holds;
  (void)before;
  (void)of;
#endif
}

}  // namespace crescent::sync_files
