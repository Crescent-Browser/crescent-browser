// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_sync_files.h"

#include <algorithm>
#include <array>
#include <compare>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"
#include "crescent/theme_files.h"
#include <native/core/config/theme_palette.h>

#if BUILDFLAG(IS_POSIX)
#include <fcntl.h>
#include <sys/stat.h>

#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#endif

namespace crescent {

namespace {

constexpr size_t kMaxMarkerBytes = 128;
// A file being made beside the one it is to replace; one that is there says a take was interrupted.
constexpr char kNewFileSuffix[] = ".sync-new";
// The same, while an old file is put back.
constexpr char kBackFileSuffix[] = ".sync-back";
// A folder a download is made in, before it gets the theme's name: this and kStagingChars letters or digits.
constexpr char kStagingPrefix[] = ".sync-";
constexpr size_t kStagingChars = 6;

constexpr std::array<const char*, 3> kThemeFileNames = {config::kThemePaletteFileName, config::kThemeFileName, config::kLightModeFileName};

base::FilePath Suffixed(const base::FilePath& folder, const char* name, const char* suffix) { return folder.AppendASCII(std::string(name) + suffix); }

bool Anything(const base::FilePath& path) { return base::PathExists(path) || base::IsLink(path); }

bool HasStaged(const base::FilePath& folder) {
  return std::any_of(kThemeFileNames.begin(), kThemeFileNames.end(), [&folder](const char* name) { return Anything(Suffixed(folder, name, kNewFileSuffix)); });
}

void DeleteStaged(const base::FilePath& folder) {
  for (const char* name : kThemeFileNames) {
    base::DeleteFile(Suffixed(folder, name, kNewFileSuffix));
    base::DeleteFile(Suffixed(folder, name, kBackFileSuffix));
  }
}

// A file and a folder as the person's own tools would make them: 0644 and 0755, less the umask. (Chromium's helpers make them for the owner alone.) Neither may
// be there already.
bool CreateThemeFile(const base::FilePath& path, std::string_view text) {
#if BUILDFLAG(IS_POSIX)
  base::ScopedFD made(HANDLE_EINTR(open(path.value().c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644)));
  if (!made.is_valid()) return false;
  base::File file(std::move(made));
  return file.WriteAndCheck(0, base::as_byte_span(text)) && file.Flush();
#else
  return !base::PathExists(path) && base::WriteFile(path, text);
#endif
}

bool CreateThemeDirectory(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  return mkdir(path.value().c_str(), 0755) == 0;
#else
  return !base::PathExists(path) && base::CreateDirectory(path);
#endif
}

base::FilePath ThemesFolderOf(const base::FilePath& config_folder) { return config_folder.AppendASCII(config::kThemesFolderName); }

bool UsableConfigFolder(const base::FilePath& config_folder) { return !config_folder.empty() && !base::IsLink(config_folder); }

// One of a theme's files: whether it is there, and whether sync may touch the theme with it as it is (not a link, a regular file with one name).
struct FileFacts {
  bool there = false;
  bool plain = true;
};
FileFacts FactsOf(const base::FilePath& path) {
  FileFacts facts;
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t info;
  if (base::File::Lstat(path, &info) != 0) return facts;  // a file that cannot be looked at fails to be read below
  facts.there = true;
  facts.plain = S_ISREG(info.st_mode) && info.st_nlink == 1;
#else
  facts.there = base::PathExists(path);
  facts.plain = !base::DirectoryExists(path);
#endif
  return facts;
}

struct ReadFolder {
  sync::ThemeFolder folder;
  config::ThemeSource source;  // for the loader's own judgement of these bytes
  bool unfinished = false;     // a take of it was interrupted
};
ReadFolder ReadThemeFolder(const base::FilePath& path, const std::string& id) {
  ReadFolder read;
  read.source.id = id;
  if (base::IsLink(path)) read.folder.held = true;
  auto text = [&read, &path](const char* name, std::optional<std::string>* out) {
    const base::FilePath file = path.AppendASCII(name);
    const FileFacts facts = FactsOf(file);
    if (!facts.plain) read.folder.held = true;
    std::string content;
    const ReadOutcome outcome = ReadRegularFile(file, config::kMaxThemeFileBytes, &content);
    if (outcome == ReadOutcome::kOk) {
      *out = std::move(content);
    } else if (outcome != ReadOutcome::kAbsent || facts.there) {
      read.folder.held = true;
    }
  };
  text(config::kThemePaletteFileName, &read.folder.content.colors);
  text(config::kThemeFileName, &read.folder.content.toml);
  const FileFacts light = FactsOf(path.AppendASCII(config::kLightModeFileName));
  read.folder.content.light = light.there;
  if (!light.plain) read.folder.held = true;
  read.unfinished = HasStaged(path);

  if (read.folder.content.toml) read.source.text = *read.folder.content.toml;
  if (read.folder.content.colors) {
    read.source.palette = read.folder.content.colors;
    read.source.light_mode_file = light.there;
  }
  if (!read.folder.content.toml && !read.folder.content.colors) read.source.error = "it has no theme file";
  return read;
}

// The version of the folder as it is now, or empty when sync may not touch it.
std::string VersionNow(const base::FilePath& folder, const sync::Crypto& crypto, const std::string& id) {
  if (!base::DirectoryExists(folder)) return {};
  const ReadFolder read = ReadThemeFolder(folder, id);
  return read.folder.held || read.unfinished ? std::string() : sync::ThemeHash(crypto, read.folder.content);
}

// Writes the theme's files into `folder`, which is new.
bool WriteInto(const base::FilePath& folder, const sync::ThemeContent& content) {
  if (content.colors && !base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kThemePaletteFileName), *content.colors)) return false;
  if (content.toml && !base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kThemeFileName), *content.toml)) return false;
  return !content.light || base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kLightModeFileName), std::string_view());
}

// A name of a backup: the time in UTC, "20261208-153012-123", with "-2" and so on for more of one time. The newest is the greatest (time, n), whatever the
// clock did: a copy made now is never named below one that is there.
struct BackupName {
  std::string time;
  int n = 1;
  auto operator<=>(const BackupName&) const = default;
  std::string text() const { return n == 1 ? time : time + "-" + base::NumberToString(n); }
};
constexpr size_t kStampChars = 19;
std::string Stamp(base::Time now) {
  base::Time::Exploded at;
  now.UTCExplode(&at);
  return base::StringPrintf("%04d%02d%02d-%02d%02d%02d-%03d", at.year, at.month, at.day_of_month, at.hour, at.minute, at.second, at.millisecond);
}
// Only a name written exactly as this code writes them: a person's own folder beside them is never taken for one.
std::optional<BackupName> ParseBackupName(const std::string& name) {
  if (name.size() < kStampChars) return std::nullopt;
  for (size_t i = 0; i < kStampChars; ++i) {
    if (i == 8 || i == 15 ? name[i] != '-' : !base::IsAsciiDigit(name[i])) return std::nullopt;
  }
  BackupName parsed{name.substr(0, kStampChars)};
  if (name.size() == kStampChars) return parsed;
  if (name[kStampChars] != '-' || !base::StringToInt(std::string_view(name).substr(kStampChars + 1), &parsed.n) || parsed.n < 2 || parsed.text() != name) {
    return std::nullopt;
  }
  return parsed;
}

// <config folder>/theme-backups/<id>, made if need be; empty when it cannot be used.
base::FilePath BackupsOf(const base::FilePath& config_folder, const std::string& id) {
  const base::FilePath all = config_folder.AppendASCII(kThemeBackupsFolderName);
  const base::FilePath own = all.AppendASCII(id);
  if (base::IsLink(all) || base::IsLink(own) || !base::CreateDirectory(own)) return {};
  return own;
}
// The backups there are, the oldest first.
std::vector<BackupName> ListBackups(const base::FilePath& backups) {
  std::vector<BackupName> names;
  base::FileEnumerator entries(backups, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (base::IsLink(path)) continue;
    if (std::optional<BackupName> name = ParseBackupName(path.BaseName().AsUTF8Unsafe())) names.push_back(std::move(*name));
  }
  std::sort(names.begin(), names.end());
  return names;
}
base::FilePath NewBackupPath(const base::FilePath& backups, base::Time now) {
  const std::vector<BackupName> there = ListBackups(backups);
  BackupName next{Stamp(now)};
  if (!there.empty() && there.back().time >= next.time) next = BackupName{there.back().time, there.back().n + 1};
  for (int tries = 0; tries < 100; ++tries, ++next.n) {
    const base::FilePath path = backups.AppendASCII(next.text());
    if (!Anything(path)) return path;
  }
  return {};
}
// Keeps the newest kThemeBackupsKept, and always `made`. Only folders named as backups are looked at; anything else a person put there stays.
void DropOldBackups(const base::FilePath& backups, const base::FilePath& made) {
  const std::vector<BackupName> names = ListBackups(backups);
  size_t over = names.size() > kThemeBackupsKept ? names.size() - kThemeBackupsKept : 0;
  for (const BackupName& name : names) {
    if (!over) break;
    const base::FilePath path = backups.AppendASCII(name.text());
    if (path == made) continue;
    base::DeletePathRecursively(path);
    --over;
  }
}

// A copy of a theme's files in the backups. `made`: false when the newest one there holds these already, and that is `path`.
struct Backup {
  base::FilePath path;  // empty: no copy could be made
  bool made = false;
};
Backup KeepCopy(const base::FilePath& backups, const std::string& id, const sync::ThemeContent& content, base::Time now) {
  if (const std::vector<BackupName> there = ListBackups(backups); !there.empty()) {
    const base::FilePath newest = backups.AppendASCII(there.back().text());
    const ReadFolder read = ReadThemeFolder(newest, id);
    if (!read.folder.held && read.folder.content == content) return {newest, false};
  }
  const base::FilePath path = NewBackupPath(backups, now);
  if (path.empty() || !base::CreateDirectory(path)) return {};
  if (!WriteInto(path, content)) {
    base::DeletePathRecursively(path);
    return {};
  }
  return {path, true};
}

// Whether two folders hold the same files with the same bytes, and nothing but files and folders.
bool SameTree(const base::FilePath& a, const base::FilePath& b) {
  auto list = [](const base::FilePath& root, std::vector<std::pair<base::FilePath, bool>>* out) {
    base::FileEnumerator entries(root, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
    for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
      base::FilePath relative;
      const bool folder = entries.GetInfo().IsDirectory();
      if (base::IsLink(path) || !root.AppendRelativePath(path, &relative) || (!folder && !FactsOf(path).plain)) return false;
      out->emplace_back(relative, folder);
    }
    std::sort(out->begin(), out->end());
    return true;
  };
  std::vector<std::pair<base::FilePath, bool>> in_a, in_b;
  if (!list(a, &in_a) || !list(b, &in_b) || in_a != in_b) return false;
  return std::all_of(in_a.begin(), in_a.end(), [&](const auto& entry) { return entry.second || base::ContentsEqual(a.Append(entry.first), b.Append(entry.first)); });
}

// Gives the folder the theme files of `content` again, one at a time. True when it holds exactly those afterwards.
bool PutBack(const base::FilePath& folder, const sync::ThemeContent& content) {
  const std::optional<std::string> light = content.light ? std::optional<std::string>(std::string()) : std::nullopt;
  const std::array<const std::optional<std::string>*, 3> texts = {&content.colors, &content.toml, &light};
  bool ok = true;
  for (size_t i = 0; i < kThemeFileNames.size(); ++i) {
    const char* name = kThemeFileNames[i];
    const base::FilePath file = folder.AppendASCII(name);
    const std::optional<std::string>& text = *texts[i];
    if (!text) {
      ok = base::DeleteFile(file) && ok;
      continue;
    }
    std::string there;
    if (ReadRegularFile(file, config::kMaxThemeFileBytes, &there) == ReadOutcome::kOk && there == *text) continue;
    const base::FilePath back = Suffixed(folder, name, kBackFileSuffix);
    base::DeleteFile(back);
    ok = CreateThemeFile(back, *text) && base::ReplaceFile(back, file, nullptr) && ok;
    base::DeleteFile(back);
  }
  return ok;
}

// Whether a folder in themes/ is one a download was being made in: its name, and nothing in it but a theme's files.
bool IsOldStaging(const base::FilePath& path, const std::string& name, base::Time older_than) {
  const std::string_view prefix(kStagingPrefix);
  if (name.size() != prefix.size() + kStagingChars || !name.starts_with(prefix)) return false;
  if (!std::all_of(name.begin() + prefix.size(), name.end(), [](char c) { return base::IsAsciiAlphaNumeric(c); })) return false;
  base::File::Info info;
  if (base::IsLink(path) || !base::GetFileInfo(path, &info) || info.last_modified >= older_than) return false;
  base::FileEnumerator entries(path, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath entry = entries.Next(); !entry.empty(); entry = entries.Next()) {
    const std::string file = entry.BaseName().AsUTF8Unsafe();
    if (entries.GetInfo().IsDirectory() ||
        std::none_of(kThemeFileNames.begin(), kThemeFileNames.end(), [&file](const char* known) { return file == known; })) {
      return false;
    }
  }
  return true;
}

}  // namespace

ThemeSnapshot ReadThemeSnapshot(const base::FilePath& config_folder, const ShippedThemeFiles& shipped, const std::set<std::string>& known) {
  ThemeSnapshot snapshot;
  if (!UsableConfigFolder(config_folder)) return snapshot;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (base::IsLink(themes)) return snapshot;
  if (!base::PathExists(themes)) {
    snapshot.themes = sync::ThemesDir::kMissing;
    return snapshot;
  }
  if (!base::DirectoryExists(themes)) return snapshot;
  bool cut_short = false, unreadable = false;
  std::vector<std::string> names = ListThemeFolders(themes, &cut_short, &unreadable);
  // A folder that was not listed whole would read as themes removed.
  if (cut_short || unreadable) return snapshot;
  snapshot.themes = sync::ThemesDir::kReady;

  const config::ThemeFolders chosen = config::SelectThemeFolders(std::move(names), cut_short);
  std::vector<config::ThemeSource> sources;
  for (const std::string& id : chosen.read) {
    ReadFolder read = ReadThemeFolder(themes.AppendASCII(id), id);
    if (read.unfinished) read.folder.held = true;  // half of one version and half of another is never sent
    if (sync::SyncableThemeId(id)) snapshot.folders[id] = std::move(read.folder);
    sources.push_back(std::move(read.source));
  }
  for (const config::UserThemeResult& resolved : config::ResolveUserThemes(sources, shipped, chosen.over)) {
    if (const auto folder = snapshot.folders.find(resolved.status.id); folder != snapshot.folders.end()) folder->second.loads = resolved.status.error.empty();
  }
  sync::ThemeFolder held;
  held.held = true;
  for (const std::string& id : chosen.over) {
    if (sync::SyncableThemeId(id)) snapshot.folders[id] = held;
  }
  for (const std::string& id : known) {
    if (!sync::SyncableThemeId(id) || snapshot.folders.count(id)) continue;
    const base::FilePath path = themes.AppendASCII(id);
    if (base::IsLink(path) || base::PathExists(path)) snapshot.folders[id] = held;
  }

  snapshot.marker = ReadThemeMarker(config_folder);
  return snapshot;
}

std::optional<sync::ThemeMarker> ReadThemeMarker(const base::FilePath& config_folder) {
  std::string marker;
  if (ReadRegularFile(ThemesFolderOf(config_folder).AppendASCII(sync::kThemeMarkerName), kMaxMarkerBytes, &marker) != ReadOutcome::kOk) return std::nullopt;
  return sync::ParseThemeMarker(marker);
}

ThemeWrite DownloadTheme(const base::FilePath& config_folder, const std::string& id, const sync::ThemeContent& content) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id)) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (base::IsLink(themes)) return ThemeWrite::kFailed;
  if (!base::DirectoryExists(themes) && (!base::CreateDirectory(config_folder) || !CreateThemeDirectory(themes))) return ThemeWrite::kFailed;
  const base::FilePath target = themes.AppendASCII(id);
  if (Anything(target)) return ThemeWrite::kChanged;
  // Made under a name the loader passes over, then given its own: the theme is never seen half written.
  const base::FilePath staging = themes.AppendASCII(kStagingPrefix + base::HexEncode(base::RandBytesAsVector(kStagingChars / 2)));
  if (!CreateThemeDirectory(staging)) return ThemeWrite::kFailed;
  const bool written = (!content.colors || CreateThemeFile(staging.AppendASCII(config::kThemePaletteFileName), *content.colors)) &&
                       (!content.toml || CreateThemeFile(staging.AppendASCII(config::kThemeFileName), *content.toml)) &&
                       (!content.light || CreateThemeFile(staging.AppendASCII(config::kLightModeFileName), std::string_view()));
  if (written && !Anything(target) && base::ReplaceFile(staging, target, nullptr)) return ThemeWrite::kDone;
  base::DeletePathRecursively(staging);
  return Anything(target) ? ThemeWrite::kChanged : ThemeWrite::kFailed;
}

ThemeWrite TakeTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected,
                     const sync::ThemeContent& content, base::Time now, base::FunctionRef<bool(const std::string&)> record) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id) || expected.empty()) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  if (base::IsLink(themes) || VersionNow(folder, crypto, id) != expected) return ThemeWrite::kChanged;
  const ReadFolder before = ReadThemeFolder(folder, id);

  const base::FilePath backups = BackupsOf(config_folder, id);
  if (backups.empty()) return ThemeWrite::kFailed;
  const Backup backup = KeepCopy(backups, id, before.folder.content, now);
  if (backup.path.empty()) return ThemeWrite::kFailed;
  // The theme is as it was: the copy made just now says nothing, and no older one is dropped for it.
  auto give_up = [&] {
    DeleteStaged(folder);
    if (backup.made) base::DeletePathRecursively(backup.path);
    return ThemeWrite::kFailed;
  };

  // Every new file is written before any is replaced, so a full disk changes nothing.
  const std::optional<std::string> light = content.light ? std::optional<std::string>(std::string()) : std::nullopt;
  const std::array<const std::optional<std::string>*, 3> texts = {&content.colors, &content.toml, &light};
  for (size_t i = 0; i < kThemeFileNames.size(); ++i) {
    if (*texts[i] && !CreateThemeFile(Suffixed(folder, kThemeFileNames[i], kNewFileSuffix), **texts[i])) return give_up();
  }
  if (!record(backup.path.BaseName().AsUTF8Unsafe())) return give_up();

  // The removals first: an interrupted take then always leaves a new file waiting, which is how it is told.
  bool ok = true;
  for (size_t i = 0; i < kThemeFileNames.size(); ++i) {
    if (!*texts[i]) ok = ok && base::DeleteFile(folder.AppendASCII(kThemeFileNames[i]));
  }
  for (size_t i = 0; i < kThemeFileNames.size(); ++i) {
    if (*texts[i]) ok = ok && base::ReplaceFile(Suffixed(folder, kThemeFileNames[i], kNewFileSuffix), folder.AppendASCII(kThemeFileNames[i]), nullptr);
  }
  if (!ok) return PutBack(folder, before.folder.content) ? give_up() : ThemeWrite::kUnfinished;
  DropOldBackups(backups, backup.path);
  return ThemeWrite::kDone;
}

bool FinishInterruptedTake(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const sync::ThemeTaking& taking,
                           base::Time now) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id)) return false;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  // Nothing here is a half-replaced folder any more: the person removed it, or put something else in its place.
  if (base::IsLink(themes) || base::IsLink(folder) || !base::DirectoryExists(folder)) return true;
  const ReadFolder read = ReadThemeFolder(folder, id);
  if (read.folder.held) return false;
  const std::string hash = sync::ThemeHash(crypto, read.folder.content);
  // With no new file waiting, every one was renamed: what differs now was changed by the person.
  if (hash != taking.from && hash != taking.to && read.unfinished) {
    const base::FilePath backups = BackupsOf(config_folder, id);
    if (backups.empty() || !ParseBackupName(taking.backup)) return false;
    const ReadFolder old = ReadThemeFolder(backups.AppendASCII(taking.backup), id);
    if (old.folder.held || sync::ThemeHash(crypto, old.folder.content) != taking.from) return false;
    // What is there may have been edited since: it is kept too.
    if (KeepCopy(backups, id, read.folder.content, now).path.empty() || !PutBack(folder, old.folder.content)) return false;
  }
  DeleteStaged(folder);
  return !HasStaged(folder);
}

void SweepThemeLeftovers(const base::FilePath& config_folder, const std::set<std::string>& unfinished, base::Time older_than) {
  if (!UsableConfigFolder(config_folder)) return;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (base::IsLink(themes)) return;
  std::vector<base::FilePath> staging;
  base::FileEnumerator entries(themes, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    const std::string name = path.BaseName().AsUTF8Unsafe();
    if (IsOldStaging(path, name, older_than)) {
      staging.push_back(path);
    } else if (sync::SyncableThemeId(name) && !unfinished.count(name) && !base::IsLink(path)) {
      // A take that was never recorded replaced nothing.
      DeleteStaged(path);
    }
  }
  for (const base::FilePath& path : staging) base::DeletePathRecursively(path);
}

ThemeWrite RemoveTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected, base::Time now) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id) || expected.empty()) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  if (base::IsLink(themes) || VersionNow(folder, crypto, id) != expected) return ThemeWrite::kChanged;
  const base::FilePath backups = BackupsOf(config_folder, id);
  if (backups.empty()) return ThemeWrite::kFailed;
  const std::vector<BackupName> there = ListBackups(backups);
  const base::FilePath backup = NewBackupPath(backups, now);
  if (backup.empty()) return ThemeWrite::kFailed;
  if (!base::Move(folder, backup)) {
    // Moved by copying and stopped part way: the folder is whole, the copy is not.
    base::DeletePathRecursively(backup);
    return ThemeWrite::kFailed;
  }
  // Copied whole but not removed. A copy of a folder that lost nothing says nothing; otherwise it may be the only whole one now, and stays.
  if (Anything(folder)) {
    if (SameTree(folder, backup)) base::DeletePathRecursively(backup);
    return ThemeWrite::kFailed;
  }
  if (!there.empty()) {
    const base::FilePath newest = backups.AppendASCII(there.back().text());
    if (SameTree(newest, backup)) base::DeletePathRecursively(newest);
  }
  DropOldBackups(backups, backup);
  return ThemeWrite::kDone;
}

bool WriteThemeMarker(const base::FilePath& config_folder, const sync::ThemeMarker& marker) {
  if (!UsableConfigFolder(config_folder) || marker.empty()) return false;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (base::IsLink(themes) || !base::DirectoryExists(themes)) return false;
  return base::ImportantFileWriter::WriteFileAtomically(themes.AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(marker));
}

}  // namespace crescent
