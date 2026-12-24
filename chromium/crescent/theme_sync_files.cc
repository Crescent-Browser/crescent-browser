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
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"
#include "crescent/sync_backups.h"
#include "crescent/theme_files.h"
#include <native/core/config/theme_palette.h>

#if BUILDFLAG(IS_POSIX)
#include <fcntl.h>
#include <sys/stat.h>

#include <native/core/fs/fs.h>

#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#endif

namespace crescent {

namespace {

constexpr size_t kMaxMarkerBytes = 128;
// The largest file SameTree reads to compare; a larger one is "not the same", and the copy it would have let go stays.
constexpr size_t kMaxComparedFileBytes = 256 * 1024 * 1024;
// A file being made beside the one it is to replace; one that is there says a take was interrupted.
constexpr char kNewFileSuffix[] = ".sync-new";
// The same, while an old file is put back.
constexpr char kBackFileSuffix[] = ".sync-back";
// A folder a download is made in, before it gets the theme's name: this and kStagingChars letters or digits.
constexpr char kStagingPrefix[] = ".sync-";
constexpr size_t kStagingChars = 6;

constexpr std::array<const char*, 3> kThemeFileNames = {config::kThemePaletteFileName, config::kThemeFileName, config::kLightModeFileName};

base::FilePath Suffixed(const base::FilePath& folder, const char* name, const char* suffix) { return folder.AppendASCII(std::string(name) + suffix); }

// ---- Every question this file asks of the file system ----
// Each has three answers (docs/plans/v0.2/sync-phase-1.md, rule 1 of section 8): it is there, it is not there (the file system said ENOENT or ENOTDIR and nothing else), or
// it could not be told (kUnknown: any other error, such as a parent folder that cannot be searched). They go through native/core/fs, which tests make fail on purpose
// (fs::ScopedFaults), and are in sync_backups.h since PR 5 of the same plan (config sync asks them too). An error is never read as "not there" and never as "there": each
// caller below says which way it leans when it cannot tell, and leans toward doing nothing. The question is asked without following a link at the end, so a link is a link.
using sync_files::Is;
using sync_files::Look;
using sync_files::Looked;
using sync_files::LinkOrUnknown;
using sync_files::Present;
using sync_files::UsableConfigFolder;

// A theme's file, read through the file layer where there is one (so that tests make the read fail): the same three answers as everywhere else.
ReadOutcome ReadThemeFile(const base::FilePath& path, size_t max_bytes, std::string* out) {
#if BUILDFLAG(IS_POSIX)
  switch (fs::ReadRegularFile(path.value(), max_bytes, out)) {
    case fs::ReadOutcome::kOk:
      return ReadOutcome::kOk;
    case fs::ReadOutcome::kAbsent:
      return ReadOutcome::kAbsent;
    case fs::ReadOutcome::kNotRegular:
      return ReadOutcome::kNotRegular;
    case fs::ReadOutcome::kTooLarge:
      return ReadOutcome::kTooLarge;
    case fs::ReadOutcome::kFailed:
      return ReadOutcome::kFailed;
  }
  return ReadOutcome::kFailed;
#else
  return ReadRegularFile(path, max_bytes, out);
#endif
}

// Whether a take left a new file waiting in the folder. kUnknown: one of the questions could not be answered, and "no" must not be guessed: a take that is taken for
// interrupted is rolled back (the old copy put over what is there), and one that is taken for finished is forgotten.
enum class Staged { kNone, kSome, kUnknown };
Staged StagedIn(const base::FilePath& folder) {
  Staged staged = Staged::kNone;
  for (const char* name : kThemeFileNames) {
    switch (Look(Suffixed(folder, name, kNewFileSuffix)).is) {
      case Is::kAbsent:
        break;
      case Is::kUnknown:
        if (staged == Staged::kNone) staged = Staged::kUnknown;
        break;
      case Is::kFile:
      case Is::kFolder:
      case Is::kLink:
      case Is::kOther:
        return Staged::kSome;
    }
  }
  return staged;
}

// A move of a file or folder is the file system's rename and nothing else. (base::Move falls back to copying the folder and deleting the original when rename fails, as
// across file systems, and its enumerator ignores a listing or stat that fails, so a file can be lost on the way.) A rename that fails is a write that failed: nothing was
// changed.
bool RenamePlain(const base::FilePath& from, const base::FilePath& to) {
#if BUILDFLAG(IS_POSIX)
  return fs::Rename(from.value(), to.value()) == 0;
#else
  return false;
#endif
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
  // Not POSIX: no caller gets here (every question above is unknown without the file layer, so sync does nothing); until the Windows half this refuses to write over what it
  // cannot tell is not there, which PathExists alone does not.
  return false;
#endif
}

bool CreateThemeDirectory(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  return mkdir(path.value().c_str(), 0755) == 0;
#else
  // Not POSIX: as CreateThemeFile.
  return false;
#endif
}

base::FilePath ThemesFolderOf(const base::FilePath& config_folder) { return config_folder.AppendASCII(config::kThemesFolderName); }

// One of a theme's files: whether it is there, and whether sync may touch the theme with it as it is (not a link, a regular file with one name). A file that could not
// be looked at is there and not plain, so the theme is held.
struct FileFacts {
  bool there = false;
  bool plain = true;
  bool unknown = false;  // it could not be looked at
};
FileFacts FactsOf(const base::FilePath& path) {
  FileFacts facts;
  const Looked looked = Look(path);
  facts.there = looked.is != Is::kAbsent;
  facts.plain = looked.is == Is::kAbsent || (looked.is == Is::kFile && looked.names == 1);
  facts.unknown = looked.is == Is::kUnknown;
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
  // Held when the folder or one of its files is a link, has more names, cannot be read or looked at. `unlooked` is the part of that where no answer came (the file system
  // said something other than "not there"): the plan must not take such a theme for removed, nor its neighbours' removal for the only one. Both come from one look at
  // each thing (a second look could answer otherwise), and `unlooked` always comes with `held`.
  switch (Look(path).is) {
    case Is::kUnknown:
      read.folder.unlooked = true;
      read.folder.held = true;
      break;
    case Is::kLink:
      read.folder.held = true;
      break;
    case Is::kAbsent:
    case Is::kFile:
    case Is::kFolder:
    case Is::kOther:
      break;
  }
  auto text = [&read, &path](const char* name, std::optional<std::string>* out) {
    const base::FilePath file = path.AppendASCII(name);
    const FileFacts facts = FactsOf(file);
    if (!facts.plain) read.folder.held = true;
    if (facts.unknown) read.folder.unlooked = true;
    std::string content;
    const ReadOutcome outcome = ReadThemeFile(file, config::kMaxThemeFileBytes, &content);
    if (outcome == ReadOutcome::kOk) {
      *out = std::move(content);
    } else if (outcome != ReadOutcome::kAbsent || facts.there) {
      read.folder.held = true;
      if (outcome == ReadOutcome::kFailed) read.folder.unlooked = true;
    }
  };
  text(config::kThemePaletteFileName, &read.folder.content.colors);
  text(config::kThemeFileName, &read.folder.content.toml);
  const FileFacts light = FactsOf(path.AppendASCII(config::kLightModeFileName));
  read.folder.content.light = light.there;
  if (!light.plain) read.folder.held = true;
  if (light.unknown) read.folder.unlooked = true;
  // A new file that cannot be told from "not there" holds the theme and counts as nothing waiting: it is neither sent nor rolled back on a guess.
  switch (StagedIn(path)) {
    case Staged::kNone:
      break;
    case Staged::kSome:
      read.unfinished = true;
      break;
    case Staged::kUnknown:
      read.folder.held = true;
      read.folder.unlooked = true;
      break;
  }

  if (read.folder.content.toml) read.source.text = *read.folder.content.toml;
  if (read.folder.content.colors) {
    read.source.palette = read.folder.content.colors;
    read.source.light_mode_file = light.there;
  }
  if (!read.folder.content.toml && !read.folder.content.colors) read.source.error = "it has no theme file";
  if (read.folder.unlooked) read.folder.held = true;  // whatever set one sets the other
  return read;
}

// The version of the folder as it is now, or empty when sync may not touch it.
std::string VersionNow(const base::FilePath& folder, const sync::Crypto& crypto, const std::string& id) {
  if (Look(folder).is != Is::kFolder) return {};  // not there, a link, not a folder or not looked at: sync may not touch it
  const ReadFolder read = ReadThemeFolder(folder, id);
  return read.folder.held || read.unfinished ? std::string() : sync::ThemeHash(crypto, read.folder.content);
}

// Writes the theme's files into `folder`, which is new.
bool WriteInto(const base::FilePath& folder, const sync::ThemeContent& content) {
  if (content.colors && !base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kThemePaletteFileName), *content.colors)) return false;
  if (content.toml && !base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kThemeFileName), *content.toml)) return false;
  return !content.light || base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII(config::kLightModeFileName), std::string_view());
}

// The names and folders of copies are sync_backups.h's (shared with config sync since PR 5): the same code that was here, moved.
using sync_files::BackupName;
using sync_files::ListBackups;
using sync_files::NewBackupPath;
using sync_files::ParseBackupName;
// Keeps the newest kThemeBackupsKept, and always `made`.
void DropOldBackups(const base::FilePath& backups, const base::FilePath& made) { sync_files::DropOldBackups(backups, made, kThemeBackupsKept, sync_files::Is::kFile, {kThemeFileNames.begin(), kThemeFileNames.end()}); }

// <config folder>/theme-backups/<id>, made if need be; empty when it cannot be used.
base::FilePath BackupsOf(const base::FilePath& config_folder, const std::string& id) {
  const base::FilePath all = config_folder.AppendASCII(kThemeBackupsFolderName);
  const base::FilePath own = all.AppendASCII(id);
  if (LinkOrUnknown(all) || LinkOrUnknown(own) || !base::CreateDirectory(own)) return {};
  return own;
}

// A copy of a theme's files in the backups. `made`: false when the newest one there holds these already, and that is `path`.
struct Backup {
  base::FilePath path;  // empty: no copy could be made
  bool made = false;
  // False when the newest copy could not be compared with the theme (it could not be read): the copy made may repeat it, so the copies there are not "ten distinct ones and one
  // more", and none may be dropped for it.
  bool sure = true;
};
Backup KeepCopy(const base::FilePath& backups, const std::string& id, const sync::ThemeContent& content, base::Time now) {
  const std::optional<std::vector<BackupName>> there = ListBackups(backups);
  if (!there) return {};  // what is kept could not be told: no copy is made over it
  bool sure = true;
  if (!there->empty()) {
    const base::FilePath newest = backups.AppendASCII(there->back().text());
    const ReadFolder read = ReadThemeFolder(newest, id);
    if (!read.folder.held && read.folder.content == content) return {newest, false};
    sure = !read.folder.unlooked;  // a comparison that could not be finished says nothing: the copy is made (it loses nothing) and no older one is dropped for it
  }
  const base::FilePath path = NewBackupPath(backups, now);
  if (path.empty() || !base::CreateDirectory(path)) return {};
  if (!WriteInto(path, content)) {
    base::DeletePathRecursively(path);
    return {};
  }
  return {path, true, sure};
}

// Every file and folder below `folder`, as paths relative to the start (second: it is a folder). False when anything could not be told: a link, a file with more than one
// name, something that is not a file or a folder, an entry that cannot be looked at, a folder that cannot be listed whole.
bool ListTree(const base::FilePath& folder, const base::FilePath& relative, std::vector<std::pair<base::FilePath, bool>>* out) {
#if BUILDFLAG(IS_POSIX)
  const fs::Listing listing = fs::ListEntries(folder.value());
  if (listing.error != 0) return false;
  for (const std::string& name : listing.names) {
    const base::FilePath path = folder.Append(name);
    const base::FilePath below = relative.Append(name);
    const Looked looked = Look(path);
    if (looked.is == Is::kFolder) {
      out->emplace_back(below, true);
      if (!ListTree(path, below, out)) return false;
    } else if (looked.is == Is::kFile && looked.names == 1) {
      out->emplace_back(below, false);
    } else {
      return false;
    }
  }
  return true;
#else
  return false;
#endif
}

// Whether two folders hold the same files with the same bytes, and nothing but files and folders. Three answers: the same, not the same (the names or a byte differ), and
// not known (anything that could not be told: a link, a file with two names, an entry or a file that cannot be looked at or read, one over the limit). The caller keeps what
// it would have removed for either of the last two, and drops no older copy for the last.
enum class Same { kSame, kDifferent, kUnknown };
Same SameTree(const base::FilePath& a, const base::FilePath& b) {
  std::vector<std::pair<base::FilePath, bool>> in_a, in_b;
  if (!ListTree(a, base::FilePath(), &in_a) || !ListTree(b, base::FilePath(), &in_b)) return Same::kUnknown;
  std::sort(in_a.begin(), in_a.end());
  std::sort(in_b.begin(), in_b.end());
  if (in_a != in_b) return Same::kDifferent;
#if BUILDFLAG(IS_POSIX)
  // Each file is read through the file layer, to its end and with every read checked: a read that fails is not the end of the file (base::ContentsEqual, on libc++, takes it
  // for that), and two folders that differ would compare equal. A difference found does not hide a file that could not be read: that is not known.
  bool different = false;
  for (const auto& entry : in_a) {
    if (entry.second) continue;
    switch (fs::CompareRegularFiles(a.Append(entry.first).value(), b.Append(entry.first).value(), kMaxComparedFileBytes)) {
      case fs::Comparison::kSame:
        break;
      case fs::Comparison::kDifferent:
        different = true;
        break;
      case fs::Comparison::kError:
        return Same::kUnknown;
    }
  }
  return different ? Same::kDifferent : Same::kSame;
#else
  return Same::kUnknown;
#endif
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
    if (ReadThemeFile(file, config::kMaxThemeFileBytes, &there) == ReadOutcome::kOk && there == *text) continue;
    const base::FilePath back = Suffixed(folder, name, kBackFileSuffix);
    base::DeleteFile(back);
    ok = CreateThemeFile(back, *text) && RenamePlain(back, file) && ok;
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
  // A folder only: a link, or a path that cannot be looked at, is no leftover of ours. (GetFileInfo failing says "not old": the folder stays.)
  if (Look(path).is != Is::kFolder || !base::GetFileInfo(path, &info) || info.last_modified >= older_than) return false;
#if BUILDFLAG(IS_POSIX)
  const fs::Listing listing = fs::ListEntries(path.value());
  if (listing.error != 0) return false;  // what is in it could not be told: it stays
  for (const std::string& file : listing.names) {
    if (std::none_of(kThemeFileNames.begin(), kThemeFileNames.end(), [&file](const char* known) { return file == known; }) ||
        Look(path.Append(file)).is != Is::kFile) {
      return false;
    }
  }
  return true;
#else
  return false;
#endif
}

}  // namespace

ThemeSnapshot ReadThemeSnapshot(const base::FilePath& config_folder, const ShippedThemeFiles& shipped, const std::set<std::string>& known) {
  ThemeSnapshot snapshot;
  if (!UsableConfigFolder(config_folder)) return snapshot;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  // Not there (and nothing else) is "not there": it can be made, and nothing is taken to have been deleted. A link, a file, or a path that cannot be looked at is unusable.
  switch (Look(themes).is) {
    case Is::kAbsent:
      snapshot.themes = sync::ThemesDir::kMissing;
      return snapshot;
    case Is::kFolder:
      break;
    case Is::kFile:
    case Is::kLink:
    case Is::kOther:
    case Is::kUnknown:
      return snapshot;
  }
  bool cut_short = false;
  std::vector<std::string> names;
#if BUILDFLAG(IS_POSIX)
  // Listed through the file layer, not ListThemeFolders (which is the loader's and reads a failed listing, or an entry it cannot look at, as one folder fewer): a folder
  // that was not listed whole would read as themes removed.
  fs::Listing listing = fs::ListFolders(themes.value(), config::kMaxThemeFolderEntries);
  // A listing that was cut short (more than kMaxThemeFolderEntries entries) is no list of the themes: the entries beyond it may be themes, and the ones before it may be
  // anything. Nothing is planned from it, as ListThemeFolders's `cut_short` meant before.
  if (listing.error != 0 || listing.absent || listing.cut_short) return snapshot;
  names = std::move(listing.names);
#else
  return snapshot;
#endif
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
  sync::ThemeFolder unlooked = held;
  unlooked.unlooked = true;
  for (const std::string& id : chosen.over) {
    if (sync::SyncableThemeId(id)) snapshot.folders[id] = held;
  }
  for (const std::string& id : known) {
    if (!sync::SyncableThemeId(id) || snapshot.folders.count(id)) continue;
    // Something is at its name that is not in the list (a link to nowhere, a file, a folder that could not be looked at): held, never taken to have been removed.
    // One that could not be looked at is told apart: the plan sends no removal while any remembered theme is in that state.
    switch (Look(themes.AppendASCII(id)).is) {
      case Is::kAbsent:
        break;
      case Is::kUnknown:
        snapshot.folders[id] = unlooked;
        break;
      case Is::kFile:
      case Is::kFolder:
      case Is::kLink:
      case Is::kOther:
        snapshot.folders[id] = held;
        break;
    }
  }

  const ThemeMarkerRead marker = ReadThemeMarker(config_folder);
  if (marker.kind == ThemeMarkerRead::Kind::kError) {  // unknown: nothing is planned, nothing is forgotten, and the host saves nothing
    ThemeSnapshot unknown;
    unknown.marker_unknown = true;
    return unknown;
  }
  snapshot.marker = marker.Found();
  return snapshot;
}

ThemeMarkerRead ReadThemeMarker(const base::FilePath& config_folder) {
  ThemeMarkerRead read;
  read.kind = ThemeMarkerRead::Kind::kError;
#if BUILDFLAG(IS_POSIX)
  std::string text;
  // The file itself: a link, or a file with another name, is not read for the marker of this folder (it answers for another one).
  switch (fs::ReadOwnRegularFile(ThemesFolderOf(config_folder).AppendASCII(sync::kThemeMarkerName).value(), kMaxMarkerBytes, &text, &read.error)) {
    case fs::ReadOutcome::kOk:
      if (std::optional<sync::ThemeMarker> parsed = sync::ParseThemeMarker(text)) {
        read.kind = ThemeMarkerRead::Kind::kPresent;
        read.marker = std::move(*parsed);
      } else {
        read.kind = ThemeMarkerRead::Kind::kNotAMarker;
      }
      break;
    case fs::ReadOutcome::kAbsent:
      read.kind = ThemeMarkerRead::Kind::kAbsent;
      break;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
    case fs::ReadOutcome::kFailed:
      break;
  }
#endif
  return read;
}

ThemeWrite DownloadTheme(const base::FilePath& config_folder, const std::string& id, const sync::ThemeContent& content, base::FunctionRef<bool()> before_change) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id)) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  switch (Look(themes).is) {
    case Is::kFolder:
      break;
    case Is::kAbsent:
      if (!base::CreateDirectory(config_folder) || !CreateThemeDirectory(themes)) return ThemeWrite::kFailed;
      break;
    case Is::kFile:
    case Is::kLink:
    case Is::kOther:
    case Is::kUnknown:
      return ThemeWrite::kFailed;
  }
  const base::FilePath target = themes.AppendASCII(id);
  // Something there (or not told that there is not) is a change since the plan; one that cannot be looked at is a failure, tried again later.
  if (const Is is = Look(target).is; is == Is::kUnknown) {
    return ThemeWrite::kFailed;
  } else if (is != Is::kAbsent) {
    return ThemeWrite::kChanged;
  }
  // Made under a name the loader passes over, then given its own: the theme is never seen half written.
  const base::FilePath staging = themes.AppendASCII(kStagingPrefix + base::HexEncode(base::RandBytesAsVector(kStagingChars / 2)));
  if (!CreateThemeDirectory(staging)) return ThemeWrite::kFailed;
  const bool written = (!content.colors || CreateThemeFile(staging.AppendASCII(config::kThemePaletteFileName), *content.colors)) &&
                       (!content.toml || CreateThemeFile(staging.AppendASCII(config::kThemeFileName), *content.toml)) &&
                       (!content.light || CreateThemeFile(staging.AppendASCII(config::kLightModeFileName), std::string_view()));
  if (written && !Present(target) && before_change() && RenamePlain(staging, target)) return ThemeWrite::kDone;
  base::DeletePathRecursively(staging);
  const Is now = Look(target).is;
  return now == Is::kAbsent || now == Is::kUnknown ? ThemeWrite::kFailed : ThemeWrite::kChanged;
}

ThemeWrite TakeTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected,
                     const sync::ThemeContent& content, base::Time now, base::FunctionRef<bool(const std::string&)> record) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id) || expected.empty()) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  if (LinkOrUnknown(themes) || Look(folder).is != Is::kFolder) return ThemeWrite::kChanged;
  // The folder is read once, and that one read is both the version compared with the plan's and what the backup and a put-back are made from: a second read could fail where
  // the first did not, and a copy of what it did not see would replace the original with less. A theme that is held, unfinished or cannot be read whole is no theme to take.
  const ReadFolder before = ReadThemeFolder(folder, id);
  if (before.folder.held || before.unfinished || sync::ThemeHash(crypto, before.folder.content) != expected) return ThemeWrite::kChanged;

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
    if (*texts[i]) ok = ok && RenamePlain(Suffixed(folder, kThemeFileNames[i], kNewFileSuffix), folder.AppendASCII(kThemeFileNames[i]));
  }
  if (!ok) return PutBack(folder, before.folder.content) ? give_up() : ThemeWrite::kUnfinished;
  if (backup.sure) DropOldBackups(backups, backup.path);
  return ThemeWrite::kDone;
}

bool FinishInterruptedTake(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const sync::ThemeTaking& taking,
                           base::Time now, std::string* version_now) {
  if (version_now) version_now->clear();
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id)) return false;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  // What cannot be looked at is neither finished nor gone: the take stays recorded and is tried again.
  const Is themes_is = Look(themes).is;
  const Is folder_is = Look(folder).is;
  // A themes folder that is a link says nothing of what is in it (the folder it leads to may be another's, and the take may be in the one it was made in): the same as one that
  // cannot be looked at. The record stays, nothing is erased, and the base does not move.
  if (themes_is == Is::kUnknown || themes_is == Is::kLink || folder_is == Is::kUnknown) return false;
  // Nothing here is a half-replaced folder any more: the person removed it, or put something else in its place.
  if (folder_is != Is::kFolder) return true;
  const ReadFolder read = ReadThemeFolder(folder, id);
  if (read.folder.held) return false;
  const std::string hash = sync::ThemeHash(crypto, read.folder.content);
  // A download's record has no copy: nothing was replaced, so there is nothing to put back, and the folder holds the version it holds.
  if (taking.backup.empty()) {
    if (version_now) *version_now = hash;
    return true;
  }
  // With no new file waiting, every one was renamed: what differs now was changed by the person.
  if (hash != taking.from && hash != taking.to && read.unfinished) {
    const base::FilePath backups = BackupsOf(config_folder, id);
    if (backups.empty() || !ParseBackupName(taking.backup)) return false;
    const ReadFolder old = ReadThemeFolder(backups.AppendASCII(taking.backup), id);
    if (old.folder.held || sync::ThemeHash(crypto, old.folder.content) != taking.from) return false;
    // What is there may have been edited since: it is kept too.
    if (KeepCopy(backups, id, read.folder.content, now).path.empty() || !PutBack(folder, old.folder.content)) return false;
    // What was put back is the version the take replaced (it was read and compared with `from` just above).
    if (version_now) *version_now = taking.from;
  } else if (version_now) {
    *version_now = hash;
  }
  DeleteStaged(folder);
  return StagedIn(folder) == Staged::kNone;  // one that cannot be told is not gone: the take stays recorded
}

void SweepThemeLeftovers(const base::FilePath& config_folder, const std::set<std::string>& unfinished, base::Time older_than) {
  if (!UsableConfigFolder(config_folder)) return;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (Look(themes).is != Is::kFolder) return;
#if BUILDFLAG(IS_POSIX)
  // A listing that stops half-way sweeps nothing (a shorter list would only sweep less, but a leftover is never taken for one on a list that is not whole).
  const fs::Listing listing = fs::ListEntries(themes.value());
  if (listing.error != 0) return;
  std::vector<base::FilePath> staging;
  for (const std::string& name : listing.names) {
    const base::FilePath path = themes.Append(name);
    if (IsOldStaging(path, name, older_than)) {
      staging.push_back(path);
    } else if (sync::SyncableThemeId(name) && !unfinished.count(name) && Look(path).is == Is::kFolder) {
      // A take that was never recorded replaced nothing.
      DeleteStaged(path);
    }
  }
  for (const base::FilePath& path : staging) base::DeletePathRecursively(path);
#endif
}

ThemeWrite RemoveTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected, base::Time now,
                       const std::atomic<bool>* cancel, base::FunctionRef<bool()> before_change) {
  if (!UsableConfigFolder(config_folder) || !sync::SyncableThemeId(id) || expected.empty()) return ThemeWrite::kFailed;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  const base::FilePath folder = themes.AppendASCII(id);
  if (LinkOrUnknown(themes) || VersionNow(folder, crypto, id) != expected) return ThemeWrite::kChanged;
  const base::FilePath backups = BackupsOf(config_folder, id);
  if (backups.empty()) return ThemeWrite::kFailed;
  const std::optional<std::vector<BackupName>> there = ListBackups(backups);
  if (!there) return ThemeWrite::kFailed;  // what is kept could not be told: nothing is moved
  const base::FilePath backup = NewBackupPath(backups, now);
  if (backup.empty()) return ThemeWrite::kFailed;
  if (cancel && cancel->load()) return ThemeWrite::kFailed;  // the pass was cancelled while the folder was read
  if (!before_change()) return ThemeWrite::kFailed;
  // And again right before the move: before_change reads the marker and writes two files, and a cancel that came meanwhile still stops the folder from moving.
  if (cancel && cancel->load()) return ThemeWrite::kFailed;
  // A rename and nothing else (RenamePlain): on another file system it fails, with the folder where it was and nothing made, and it is a failed write.
  if (!RenamePlain(folder, backup)) return ThemeWrite::kFailed;
  bool sure = true;
  if (!there->empty()) {
    const base::FilePath newest = backups.AppendASCII(there->back().text());
    switch (SameTree(newest, backup)) {
      case Same::kSame:
        // The folder is kept once, as the newest copy. If the older one that repeats it cannot be deleted, both are still there: ten distinct copies and one repeated, and the
        // oldest of them is not dropped to make room for the repeat.
        if (!base::DeletePathRecursively(newest)) sure = false;
        break;
      case Same::kDifferent:
        break;
      case Same::kUnknown:
        sure = false;  // the copy just made may repeat the newest one: no older one is dropped for it
        break;
    }
  }
  if (sure) DropOldBackups(backups, backup);
  return ThemeWrite::kDone;
}

bool WriteThemeMarker(const base::FilePath& config_folder, const sync::ThemeMarker& marker) {
  if (!UsableConfigFolder(config_folder) || marker.empty()) return false;
  const base::FilePath themes = ThemesFolderOf(config_folder);
  if (Look(themes).is != Is::kFolder) return false;  // not there, a link, not a folder, or not looked at
  return base::ImportantFileWriter::WriteFileAtomically(themes.AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(marker));
}

}  // namespace crescent
