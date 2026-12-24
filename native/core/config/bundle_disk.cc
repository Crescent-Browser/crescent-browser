// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/bundle_disk.h"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <random>
#include <string_view>
#include <utility>

#include "native/core/config/canonical_json.h"
#include "native/core/config/code_quarantine.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/settings_map.h"
#include "native/core/config/theme_files.h"
#include "native/core/fs/fs.h"
#include "native/core/fs/publish.h"

namespace crescent::config {

namespace {

using State = BundleHereText::State;

constexpr size_t kMostNames = 20000;        // in themes/, superboosts/ or mods/
constexpr size_t kMostEntries = 2000;       // files and folders of one item
constexpr size_t kMostItemsBytes = 64u * 1024 * 1024;  // of all the items that are read in one look
constexpr size_t kMostRecordBytes = 64u * 1024;
constexpr size_t kMostReplacedBytes = 64u * 1024 * 1024;  // of a file that a saved one takes the place of
constexpr char kHiddenPrefix[] = ".crescent-adding-";
constexpr char kRecordSuffix[] = ".json";
constexpr size_t kHiddenDigits = 16;

std::string Because(const std::string& what, int error) { return error ? what + ": " + fs::ErrnoText(error) : what; }

// ---- What is here ----

// Why a folder is not open, in words that follow its name.
std::string FolderProblem(fs::OpenResult opened, int error) {
  if (opened == fs::OpenResult::kLink) return "is a link";
  if (opened == fs::OpenResult::kNotFolder) return "is no folder";
  return Because("could not be read", error);
}

// A folder of the config folder: open, not there, or neither.
struct Place {
  fs::Folder folder;
  bool absent = false;
  std::string problem;
};
Place OpenPlace(const Place& parent, const std::string& name) {
  Place place;
  if (!parent.folder.ok()) {
    place.absent = parent.absent;
    place.problem = parent.problem;
    return place;
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  place.folder = parent.folder.OpenChild(name, &opened, &error);
  if (place.folder.ok()) return place;
  place.absent = opened == fs::OpenResult::kMissing;
  if (!place.absent) place.problem = FolderProblem(opened, error);
  return place;
}

BundleHereText ReadText(const Place& place, const std::string& name) {
  BundleHereText text;
  if (!place.folder.ok()) {
    text.state = place.absent ? State::kAbsent : State::kProblem;
    if (!place.absent) text.problem = "is in a folder that " + place.problem;
    return text;
  }
  int error = 0;
  unsigned long names = 0;
  unsigned long long size = 0;
  switch (place.folder.ReadEntry(name, kMaxUserFileBytes, &text.text, &error, &names, &size)) {
    case fs::ReadOutcome::kOk:
      text.state = State::kRead;
      return text;
    case fs::ReadOutcome::kAbsent:
      text.state = State::kAbsent;
      break;
    case fs::ReadOutcome::kNotRegular:
      text.problem = names > 1 ? "has a second name" : "is no ordinary file";
      break;
    case fs::ReadOutcome::kTooLarge:
      text.problem = "is larger than 1 MB";
      break;
    case fs::ReadOutcome::kFailed:
      text.problem = place.folder.Kind(name) == fs::PathKind::kLink ? "is a link" : Because("could not be read", error);
      break;
  }
  text.text.clear();
  if (text.state != State::kAbsent) text.state = State::kProblem;
  return text;
}

BundleHereNames NamesIn(const Place& place) {
  BundleHereNames names;
  if (!place.folder.ok()) {
    names.whole = place.absent;
    return names;
  }
  bool more = false;
  int error = 0;
  names.names = place.folder.NamesUpTo(kMostNames, &more, &error);
  names.whole = error == 0 && !more;
  return names;
}

// Reads one item whole. `problem` is why it is not, in words that follow the id.
class ItemReader {
 public:
  explicit ItemReader(size_t* room) : room_(room) {}

  BundleHereFolder Read(const Place& place, BundleKind kind, const std::string& id) {
    BundleHereFolder item;
    item.kind = kind;
    item.id = id;
    fs::OpenResult opened = fs::OpenResult::kFailed;
    int error = 0;
    const fs::Folder folder = place.folder.OpenChild(id, &opened, &error);
    if (!folder.ok()) item.problem = FolderProblem(opened, error);
    else item.problem = ReadIn(folder, std::string(), 0, &item.files);
    if (!item.problem.empty()) item.files.clear();
    std::sort(item.files.begin(), item.files.end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
    return item;
  }

 private:
  std::string ReadIn(const fs::Folder& folder, const std::string& above, size_t depth, std::vector<BundleFile>* files) {
    bool more = false;
    int error = 0;
    const std::vector<std::string> names = folder.NamesUpTo(kMostEntries, &more, &error);
    if (error) return Because("could not be listed", error);
    if (more || names.size() > entries_) return "has more than " + std::to_string(kMostEntries) + " files";
    entries_ -= names.size();
    for (const std::string& name : names) {
      const std::string path = above + name;
      switch (folder.Kind(name, &error)) {
        case fs::PathKind::kFile: {
          BundleFile file;
          file.path = path;
          unsigned long links = 0;
          unsigned long long size = 0;
          const fs::ReadOutcome read = folder.ReadEntry(name, std::min(kMaxBundleBytes, *room_), &file.bytes, &error, &links, &size);
          if (read == fs::ReadOutcome::kTooLarge) return *room_ < kMaxBundleBytes ? "was not read, as there is too much in this folder" : "is larger than 16 MB";
          if (read == fs::ReadOutcome::kNotRegular) return "has a file with a second name";
          if (read != fs::ReadOutcome::kOk) return Because("has a file that could not be read", error);
          *room_ -= file.bytes.size();
          files->push_back(std::move(file));
          break;
        }
        case fs::PathKind::kFolder: {
          if (name.starts_with('.')) break;
          if (depth > kMaxBundleFolders) return "has folders that are too deep";
          fs::OpenResult opened = fs::OpenResult::kFailed;
          const fs::Folder child = folder.OpenChild(name, &opened, &error);
          if (!child.ok()) return Because("has a folder that could not be opened", error);
          if (std::string problem = ReadIn(child, path + "/", depth + 1, files); !problem.empty()) return problem;
          break;
        }
        case fs::PathKind::kLink:
          if (!name.starts_with('.')) return "has a link in it";
          break;
        case fs::PathKind::kOther:
          return "has something in it that is no file";
        case fs::PathKind::kAbsent:
        case fs::PathKind::kInaccessible:
          return Because("has a file that could not be read", error);
      }
    }
    return std::string();
  }

  size_t* room_;
  size_t entries_ = kMostEntries;
};

// ---- The facts that are in files and that the browser reads through links ----

// A file as the browser reads it, a link followed. None: it could not be read.
std::optional<std::optional<std::string>> Followed(const std::string& path, size_t most) {
  std::string text;
  switch (fs::ReadRegularFile(path, most, &text)) {
    case fs::ReadOutcome::kOk: return std::optional<std::string>(std::move(text));
    case fs::ReadOutcome::kAbsent:
      if (fs::KindOf(path) == fs::PathKind::kAbsent) return std::optional<std::string>();
      return std::nullopt;  // a link that leads nowhere now
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
    case fs::ReadOutcome::kFailed: break;
  }
  return std::nullopt;
}

// The names of the folders in `path` that the browser would look in. None: they are not all known. `is_name`: which names it goes by, or null for all; any other is passed over,
// whatever it is.
std::optional<std::vector<std::string>> FoldersOf(const std::string& path, size_t most, bool (*is_name)(std::string_view)) {
  const fs::Listing listing = fs::ListEntries(path, most);
  if (listing.error || listing.cut_short) return std::nullopt;
  std::vector<std::string> folders;
  for (const std::string& name : listing.names) {
    if (name.starts_with('.') || (is_name && !is_name(name))) continue;
    switch (fs::FollowedKindOf(fs::Join(path, name))) {
      case fs::PathKind::kFolder: folders.push_back(name); break;
      case fs::PathKind::kAbsent:  // a link that leads nowhere now, and may again
      case fs::PathKind::kInaccessible: return std::nullopt;
      case fs::PathKind::kFile:
      case fs::PathKind::kLink:
      case fs::PathKind::kOther: break;
    }
  }
  return folders;
}

// Every text that stands under a key called theme, light_theme or the like, however deep. No key of settings.toml asks for a theme yet; one that comes is seen here.
void ThemesNamedIn(const Value& value, bool named, std::vector<std::string>* themes) {
  if (value.IsString()) {
    if (named) themes->push_back(value.string_value());
    return;
  }
  if (!value.IsTable() && !value.IsArray()) return;
  for (size_t i = 0; i < value.size(); ++i) {
    const bool is_theme = value.IsTable() && (value.key(i) == "theme" || value.key(i).ends_with("_theme"));
    ThemesNamedIn(value.item(i), named || is_theme, themes);
  }
}

// Adds what the files ask for. False: one of them could not be read, so nobody knows.
bool AddThemesOfFiles(const std::string& config_folder, std::vector<std::string>* themes) {
  std::vector<std::string> files = {kSettingsFileName, LocalFileName(kSettingsFileName)};
  const fs::Listing modes = fs::ListEntries(fs::Join(config_folder, kModesFolderName), kMostNames);
  if (modes.error || modes.cut_short) return false;
  for (const std::string& id : SelectModeFiles(modes.names).ids) files.push_back(ModeFileName(id));
  for (const std::string& file : files) {
    const std::optional<std::optional<std::string>> text = Followed(fs::Join(config_folder, file), kMaxUserFileBytes);
    if (!text) return false;
    if (!*text) continue;
    const ParseResult read = Parse(**text);
    if (!read.ok) return false;
    ThemesNamedIn(read.value, false, themes);
  }
  const std::string folder = fs::Join(config_folder, kThemesFolderName);
  const std::optional<std::vector<std::string>> folders = FoldersOf(folder, kMaxThemeFolderEntries, nullptr);
  if (!folders) return false;
  for (const std::string& id : *folders) {
    const std::optional<std::optional<std::string>> text = Followed(fs::Join(fs::Join(folder, id), kThemeFileName), kMaxThemeFileBytes);
    if (!text) return false;
    if (!*text) continue;
    const ThemeFile theme = ReadThemeFile(**text);
    if (!theme.ok) return false;
    if (!theme.base.empty()) themes->push_back(theme.base);
  }
  return true;
}

// The sites and the keys of every SuperBoost that the browser reads, on or off: it takes the first ones by name (SelectBoostFolders). False: one of them could not be read. The
// browser goes on with the last version of it that did, which is not known here.
bool ReadBoostFacts(const std::string& config_folder, const BundleFacts& facts, std::vector<BoostSite>* sites, std::vector<KeyChord>* keys) {
  const std::string folder = fs::Join(config_folder, kSuperBoostsFolderName);
  std::optional<std::vector<std::string>> folders = FoldersOf(folder, kMaxSuperBoostFolderEntries, &IsBoostId);
  if (!folders) return false;
  for (const std::string& id : SelectBoostFolders(*std::move(folders)).read) {
    const std::optional<std::optional<std::string>> text = Followed(fs::Join(fs::Join(folder, id), kBoostFileName), kMaxBoostFileBytes);
    if (!text) return false;
    const BoostFile boost = ReadBoostFile(id, *text ? std::optional<std::string_view>(**text) : std::nullopt, facts.os, facts.is_public_suffix);
    if (!boost.ok) return false;
    // It does not load as it is on the disk either when a stylesheet of it is refused.
    for (const char* const name : {kBoostStyleFileName, kBoostZapFileName}) {
      const std::optional<std::optional<std::string>> css = Followed(fs::Join(fs::Join(folder, id), name), kMaxBoostCssBytes);
      if (!css || (*css && !CheckBoostCss(**css).problem.empty())) return false;
    }
    sites->insert(sites->end(), boost.sites.begin(), boost.sites.end());
    for (const BoostCommand& command : boost.commands) {
      if (command.key) keys->push_back(*command.key);
    }
  }
  return true;
}

// A file that ships with Crescent. An install that is damaged says so in the person's own file of that name: nothing can be compared then.
void ReadShipped(const std::string& defaults_folder, const std::string& name, bool json, Value* value, BundleHereText* mine) {
  std::string text;
  if (fs::ReadRegularFile(fs::Join(defaults_folder, name), kMaxUserFileBytes, &text) == fs::ReadOutcome::kOk) {
    ParseResult read = json ? ParseJsonc(text) : Parse(text);
    if (read.ok) {
      *value = std::move(read.value);
      return;
    }
  }
  *mine = BundleHereText();
  mine->state = State::kProblem;
  mine->problem = "cannot be compared with the one that comes with Crescent, which could not be read";
}

// ---- Writing ----

// Where a path leads: the last folder on it that is there, and the names after it, for which there is nothing yet. None: it could not be looked at.
struct Spot {
  fs::Identity last;
  std::string missing;  // in small letters: a disk may take both for one
  bool operator==(const Spot&) const = default;
};
std::optional<Spot> SpotOf(std::string path) {
  Spot spot;
  for (;;) {
    int error = 0;
    if (fs::IdentityOf(path, &spot.last, &error)) return spot;
    if (error != ENOENT && error != ENOTDIR) return std::nullopt;
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || path == "/") return std::nullopt;
    std::string name = path.substr(slash);
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    spot.missing.insert(0, name);
    path.resize(slash == 0 ? 1 : slash);
  }
}

// In a run with a data folder of its own: why `folder`, the config folder as it was opened, is not used, as a sentence, or empty. A link can lead to the person's own config folder
// since the start of the run, so only the folder that is open now can say which one it is. One that nobody can tell from it is not used either.
std::string PersonsOwn(const BundlePlaces& places, const std::optional<fs::Identity>& folder) {
  if (places.persons_folder.empty()) return std::string();
  fs::Identity persons;
  int error = 0;
  const bool there = fs::IdentityOf(places.persons_folder, &persons, &error);
  if (!there && (error == ENOENT || error == ENOTDIR)) return std::string();
  if (!there || !folder) return Because("Crescent could not tell whether this is your own config folder, so this run does not use it", error) + ".";
  return *folder == persons ? "This run has a data folder of its own and does not use your config folder." : std::string();
}

// The config folder itself, for writing. No link is followed in it or, below the home folder, above it: whoever has one there manages the files elsewhere.
fs::Folder OpenToWrite(const BundlePlaces& places, bool create, std::string* problem) {
  const std::string home = places.home_folder.ends_with('/') ? places.home_folder.substr(0, places.home_folder.size() - 1) : places.home_folder;
  std::string path = places.config_folder;
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  std::string base;
  if (!home.empty() && path.size() > home.size() + 1 && path.starts_with(home + "/")) {
    base = home;
  } else if (const size_t slash = path.rfind('/'); slash != std::string::npos && slash + 1 < path.size()) {
    base = slash == 0 ? "/" : path.substr(0, slash);
  }
  if (base.empty()) {
    *problem = "There is no config folder.";
    return fs::Folder();
  }
  std::vector<std::string> parts;
  for (size_t at = base == "/" ? 1 : base.size() + 1; at < path.size();) {
    const size_t end = std::min(path.find('/', at), path.size());
    if (end > at) parts.push_back(path.substr(at, end - at));
    at = end + 1;
  }
  if (create && !places.persons_folder.empty()) {
    // Neither may be there yet: the person's own is not made by this run.
    const std::optional<Spot> spot = SpotOf(path), persons = SpotOf(places.persons_folder);
    if (!spot || !persons || *spot == *persons) {
      *problem = "This run has a data folder of its own and does not use your config folder.";
      return fs::Folder();
    }
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  fs::Folder folder = fs::Folder::OpenBelow(base, parts, create, &opened, nullptr, 0755, &error);
  if (!folder.ok()) {
    if (opened == fs::OpenResult::kLink) *problem = "Your config folder is a link (managed elsewhere), so Crescent doesn't write to it.";
    else if (opened != fs::OpenResult::kMissing) *problem = Because("Your config folder could not be opened", error) + ".";
    return folder;
  }
  fs::Ownership own;
  if (!folder.Own(&own, &error)) *problem = Because("Your config folder could not be looked at", error) + ".";
  else if (own.owner != geteuid()) *problem = "Your config folder belongs to another user, so Crescent does not change it.";
  else *problem = PersonsOwn(places, folder.Id());
  return folder;
}

std::string HiddenName() {
  std::random_device device;
  std::string name = kHiddenPrefix;
  for (size_t i = 0; i < kHiddenDigits / 8; ++i) {
    char digits[9];
    std::snprintf(digits, sizeof(digits), "%08x", static_cast<unsigned>(device()));
    name += digits;
  }
  return name;
}
bool IsHiddenName(std::string_view name) {
  constexpr std::string_view kPrefix = kHiddenPrefix;
  return name.size() == kPrefix.size() + kHiddenDigits && name.starts_with(kPrefix) && name.find_first_not_of("0123456789abcdef", kPrefix.size()) == std::string_view::npos;
}

// Which folder it is, as a record has it.
struct Which {
  std::string device, inode;  // empty: nobody could say
  bool operator==(const Which&) const = default;
  bool known() const { return !device.empty() && !inode.empty(); }
};
Which WhichOf(const std::optional<fs::Identity>& id) {
  return id ? Which{std::to_string(id->device), std::to_string(id->inode)} : Which();
}

// What a record says.
struct Record {
  std::string config_folder;
  Which config;
  std::string parent;  // "themes" or "superboosts"
  std::string name;    // hidden
  Which hidden;        // not known: the folder was not made yet, or nobody could say which it is
  std::map<std::string, std::string> files;  // what Crescent writes in it: the name, and the SHA-256 of the bytes
};
std::optional<std::string> RecordText(const Record& record) {
  Value value = Value::MakeTable();
  value.Set("v", Value::MakeInteger(1));
  value.Set("config", Value::MakeString(record.config_folder));
  value.Set("config_device", Value::MakeString(record.config.device));
  value.Set("config_inode", Value::MakeString(record.config.inode));
  value.Set("parent", Value::MakeString(record.parent));
  value.Set("name", Value::MakeString(record.name));
  value.Set("device", Value::MakeString(record.hidden.device));
  value.Set("inode", Value::MakeString(record.hidden.inode));
  Value files = Value::MakeTable();
  for (const auto& [file, hash] : record.files) files.Set(file, Value::MakeString(hash));
  value.Set("files", std::move(files));
  return CanonicalJson(value);
}
std::optional<Record> ReadRecord(const std::string& text) {
  ParseOptions options;
  options.json_strict = true;
  const ParseResult read = ParseJsonc(text, options);
  if (!read.ok || read.value.GetInteger({"v"}) != 1) return std::nullopt;
  const std::optional<std::string> config = read.value.GetString({"config"}), config_device = read.value.GetString({"config_device"}), config_inode = read.value.GetString({"config_inode"}),
                                   parent = read.value.GetString({"parent"}), name = read.value.GetString({"name"}), device = read.value.GetString({"device"}),
                                   inode = read.value.GetString({"inode"});
  const Value* const files = read.value.Find("files");
  if (!config || !config_device || !config_inode || !parent || !name || !device || !inode || !files || !files->IsTable()) return std::nullopt;
  if (!config->starts_with('/') || (*parent != kThemesFolderName && *parent != kSuperBoostsFolderName)) return std::nullopt;
  Record record{*config, {*config_device, *config_inode}, *parent, *name, {*device, *inode}, {}};
  for (size_t i = 0; i < files->size(); ++i) {
    const std::string file(files->key(i));
    if (file.empty() || file.find('/') != std::string::npos || !files->item(i).IsString()) return std::nullopt;
    record.files[file] = files->item(i).string_value();
  }
  return record;
}

enum class Removed {
  kDone,    // nothing of the record is left to do
  kNotNow,  // it could not be looked at or removed: another time
  kKept,    // nobody can tell that all of it is Crescent's, so all of it is as it was
};
std::string KeptText(const Record& record) {
  return record.parent + "/" + record.name + " is left in your config folder from adding a shared file. Crescent cannot tell that all of it is its own, so it stays. Look at it, and remove it yourself.";
}

// What a folder that Crescent made holds. `names`: everything in it.
enum class Holds {
  kOnlyOurs,  // nothing but files of `files`, each as Crescent wrote it. Some may be missing
  kOthers,
  kUnknown,
};
Holds WhatItHolds(const fs::Folder& folder, const std::map<std::string, std::string>& files, std::vector<std::string>* names) {
  bool more = false;
  int error = 0;
  *names = folder.NamesUpTo(kMostEntries, &more, &error);
  if (error) return Holds::kUnknown;
  if (more) return Holds::kOthers;
  for (const std::string& name : *names) {
    const auto ours = files.find(name);
    if (ours == files.end()) return Holds::kOthers;
    const fs::PathKind kind = folder.Kind(name, &error);
    if (kind == fs::PathKind::kInaccessible || kind == fs::PathKind::kAbsent) return Holds::kUnknown;
    if (kind != fs::PathKind::kFile) return Holds::kOthers;
    std::string bytes;
    unsigned long links = 0;
    unsigned long long size = 0;
    const fs::ReadOutcome read = folder.ReadEntry(name, kMaxBundleBytes, &bytes, &error, &links, &size);
    if (read == fs::ReadOutcome::kFailed) return Holds::kUnknown;
    if (read != fs::ReadOutcome::kOk || Sha256Hex(bytes) != ours->second) return Holds::kOthers;
  }
  return Holds::kOnlyOurs;
}

// Nothing of the record is left to do, when the disk has that too: else the folder could come back after a crash with no record of it.
Removed GoneFrom(const fs::Folder& parent) {
  const int error = parent.Flush();
  return error == 0 || error == ENOTSUP ? Removed::kDone : Removed::kNotNow;
}

// Removes the hidden folder of the record from `parent`: when it is the folder that Crescent made, and holds nothing but files that Crescent wrote, as Crescent wrote them.
Removed RemoveHidden(const fs::Folder& parent, const Record& record) {
  int error = 0;
  const fs::PathKind kind = parent.Kind(record.name, &error);
  if (kind == fs::PathKind::kInaccessible) return Removed::kNotNow;
  if (kind == fs::PathKind::kAbsent) return GoneFrom(parent);  // it has its name, was never made, or somebody removed it
  if (kind != fs::PathKind::kFolder) return Removed::kKept;
  if (record.hidden.known()) {
    fs::OpenResult opened = fs::OpenResult::kFailed;
    const fs::Folder folder = parent.OpenChild(record.name, &opened, &error);
    if (!folder.ok()) return Removed::kNotNow;
    const Which which = WhichOf(folder.Id());
    if (!which.known()) return Removed::kNotNow;
    if (which != record.hidden) return Removed::kKept;
    // All of it is looked at before anything goes: with a file of somebody else in it the whole folder is theirs to judge.
    std::vector<std::string> names;
    const Holds holds = WhatItHolds(folder, record.files, &names);
    if (holds != Holds::kOnlyOurs) return holds == Holds::kUnknown ? Removed::kNotNow : Removed::kKept;
    for (const std::string& name : names) {
      if (folder.Unlink(name) != 0) return Removed::kNotNow;
    }
  }
  const int removed = parent.RemoveFolder(record.name);
  if (removed == 0 || removed == ENOENT) return GoneFrom(parent);
  return removed == ENOTEMPTY || removed == EEXIST || removed == ENOTDIR ? Removed::kKept : Removed::kNotNow;
}

fs::Folder OpenRecords(const std::string& data_folder, bool create) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  return fs::Folder::OpenBelow(data_folder, {kBundleRecordsFolder}, create, &opened, nullptr, 0700);
}

// One write of BundleWrites, with what it says of itself.
class Writer {
 public:
  Writer(const BundlePlaces& places, const BundleHands& hands) : places_(places), hands_(hands) {}

  // Each gives why it was not written, in words that follow "was not written: ", or empty.
  std::string Folder(const BundleFolderWrite& write);
  std::string Text(const BundleTextWrite& write);
  std::string Review(const BundleReview& review);

  const std::string& note() const { return note_; }
  bool stopped() const { return stopped_; }

 private:
  bool GoOn(BundleStep step) {
    if (hands_.go_on && !hands_.go_on(step)) stopped_ = true;
    return !stopped_;
  }
  void Note(const std::string& path, const std::string& bytes) {
    if (hands_.note) hands_.note(path, bytes);
  }
  std::string Fill(const fs::Folder& hidden, const BundleFolderWrite& write);

  const BundlePlaces& places_;
  const BundleHands& hands_;
  std::string note_;
  bool stopped_ = false;
};

std::string Writer::Fill(const fs::Folder& hidden, const BundleFolderWrite& write) {
  for (const BundleFile& file : write.files) {
    bool made = false;
    if (const int error = hidden.WriteNewFile(file.path, 0644, file.bytes, &made)) {
      if (made) hidden.Unlink(file.path);  // a part of it: no record knows that
      return Because("a file of it could not be written", error);
    }
    if (!GoOn(BundleStep::kFileWritten)) return std::string();
  }
  if (const int error = hidden.Flush(); error && error != ENOTSUP) return Because("a file of it could not be written", error);
  GoOn(BundleStep::kFilesFlushed);
  return std::string();
}

std::string Writer::Folder(const BundleFolderWrite& write) {
  const size_t slash = write.folder.find('/');
  if (slash == std::string::npos) return "it has no folder";
  Record record;
  record.config_folder = places_.config_folder;
  record.parent = write.folder.substr(0, slash);
  record.name = HiddenName();
  const std::string id = write.folder.substr(slash + 1);
  for (const BundleFile& file : write.files) {
    // A theme and a SuperBoost have no folders in them (bundle.h, THE KINDS).
    if (file.path.empty() || file.path.find('/') != std::string::npos) return "it has a file that belongs to no theme and no SuperBoost";
    record.files[file.path] = Sha256Hex(file.bytes);
  }
  std::string problem;
  const fs::Folder config = OpenToWrite(places_, /*create=*/true, &problem);
  if (!config.ok() || !problem.empty()) return problem.empty() ? "the config folder could not be made" : problem;
  record.config = WhichOf(config.Id());
  if (!record.config.known()) return "the config folder could not be looked at";
  if (const int error = config.MakeFolder(record.parent, 0755); error && error != EEXIST) return Because("the folder " + record.parent + " could not be made", error);
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder parent = config.OpenChild(record.parent, &opened, &error);
  if (!parent.ok()) return "the folder " + record.parent + " " + FolderProblem(opened, error);

  const fs::Folder records = OpenRecords(places_.data_folder, /*create=*/true);
  const std::string record_name = record.name.substr(1) + kRecordSuffix;
  const std::optional<std::string> first = RecordText(record);
  if (!records.ok() || !first) return "Crescent could not note what it is about to write";
  const auto drop_record = [&] { records.Unlink(record_name); };
  bool made = false;
  error = records.WriteNewFile(record_name, 0600, *first, &made);
  if (!error) error = records.Flush();
  if (error && error != ENOTSUP) {
    if (made) drop_record();  // else it is another one's
    return Because("Crescent could not note what it is about to write", error);
  }
  if (!GoOn(BundleStep::kRecorded)) return std::string();
  // From here on every way out but a stop goes through this. The record stays while the folder does.
  const auto give_up = [&](std::string why) {
    const Removed removed = RemoveHidden(parent, record);
    if (removed == Removed::kDone) drop_record();
    if (removed == Removed::kKept) note_ = KeptText(record);
    return why;
  };
  error = parent.MakeFolder(record.name, 0755);
  if (error) {
    drop_record();
    return Because("a folder for it could not be made", error);
  }
  if (!GoOn(BundleStep::kFolderMade)) return std::string();
  const fs::Folder hidden = parent.OpenChild(record.name, &opened, &error);
  record.hidden = hidden.ok() ? WhichOf(hidden.Id()) : Which();
  if (!record.hidden.known()) return give_up(Because("a folder for it could not be opened", error));
  fs::PublishRequest request;
  request.name = record_name;
  request.text = RecordText(record).value_or(std::string());
  request.new_mode = 0600;
  request.exchange = false;
  request.expects = [&](const std::string& bytes) { return bytes == *first; };
  if (fs::PublishFile(records, request).verdict != fs::PublishVerdict::kWritten) return give_up("Crescent could not note what it is about to write");
  if (!GoOn(BundleStep::kFolderKnown)) return std::string();
  if (std::string why = Fill(hidden, write); !why.empty()) return give_up(std::move(why));
  if (stopped_) return std::string();
  // The name must still lead to the folder that was written, not to one that somebody put there.
  fs::EntryStat now;
  if (parent.StatOfEntry(record.name, &now, &error) != fs::PathKind::kFolder || WhichOf(fs::Identity{now.device, now.inode}) != record.hidden) {
    return give_up(Because("the folder it was written in is another one by now", error));
  }
  // And that folder must hold all of it and nothing else: a SuperBoost whose boost.toml is gone would be one that is on.
  std::vector<std::string> names;
  const Holds holds = WhatItHolds(hidden, record.files, &names);
  if (holds == Holds::kUnknown) return give_up("the folder it was written in could not be read again");
  if (holds == Holds::kOthers || names.size() != record.files.size()) return give_up("the folder it was written in does not hold what Crescent wrote any more");
  error = parent.RenameEntryExclusive(record.name, id);
  if (error == EEXIST || error == ENOTEMPTY) return give_up("something with its name came meanwhile");
  if (error == ENOTSUP) return give_up("this disk has no way to add a folder without the risk of replacing another");
  if (error) return give_up(Because("it could not be put in place", error));
  for (const BundleFile& file : write.files) Note(write.folder + "/" + file.path, file.bytes);
  if (!GoOn(BundleStep::kInPlace)) return std::string();
  // The record stays when the disk does not confirm the name: after a crash the folder may be back under its hidden one, and RemoveBundleLeftovers has to know it then. With the name
  // in place there is nothing under the hidden one, and only the record goes.
  if (error = parent.Flush(); error && error != ENOTSUP) {
    note_ = write.folder + " is in place, but the disk did not confirm that it is saved: " + fs::ErrnoText(error) + ". Look whether it is still there when your computer has started again.";
    return std::string();
  }
  drop_record();
  return std::string();
}

std::string Writer::Text(const BundleTextWrite& write) {
  std::string problem;
  const fs::Folder config = OpenToWrite(places_, /*create=*/true, &problem);
  if (!config.ok() || !problem.empty()) return problem.empty() ? "the config folder could not be made" : problem;
  if (write.expects) {
    if (!hands_.keep_copy || !hands_.keep_copy(write.file)) return "no copy of " + write.file + " could be kept in config-backups";
    // The copy is made by the path of the config folder, so that has to lead to the folder that is open here, still.
    std::string gone;
    const fs::Folder again = OpenToWrite(places_, /*create=*/false, &gone);
    if (!again.ok() || !gone.empty() || !config.Id() || again.Id() != config.Id()) return "the config folder is another one by now";
    if (!GoOn(BundleStep::kCopyKept)) return std::string();
  }
  fs::PublishRequest request;
  request.name = write.file;
  request.text = write.text;
  request.new_mode = 0644;
  request.refuse_read_only = true;
  request.expect_absent = !write.expects;
  request.expects = [&](const std::string& bytes) { return write.expects && bytes == *write.expects; };
  request.max_old_bytes = kMaxUserFileBytes;
  const fs::PublishResult result = fs::PublishFile(config, request);
  if (result.done_anyway) {
    // A save came at the last moment, and could not be put back.
    note_ = write.file + " is the new one now. It was saved once more at the last moment: that save is kept as " + fs::ShownName(result.leftover) + " in your config folder.";
    Note(write.file, write.text);
    GoOn(BundleStep::kInPlace);
    return std::string();
  }
  if (!result.leftover.empty()) note_ = "A file called " + fs::ShownName(result.leftover) + " was left in your config folder. It may hold a later save of " + write.file + ".";
  switch (result.verdict) {
    case fs::PublishVerdict::kWritten:
      Note(write.file, write.text);
      GoOn(BundleStep::kInPlace);
      return std::string();
    case fs::PublishVerdict::kChanged: return write.file + " has changed since";
    case fs::PublishVerdict::kRefused:
      switch (result.why) {
        case fs::PublishWhy::kNotRegular: return write.file + " is a link or no ordinary file";
        case fs::PublishWhy::kOtherOwner: return write.file + " belongs to another user";
        case fs::PublishWhy::kReadOnly: return write.file + " may not be written to";
        case fs::PublishWhy::kSpecialBits:
        case fs::PublishWhy::kUnknownType:
        case fs::PublishWhy::kNone: return write.file + " could not be looked at, or is no ordinary file";
      }
      break;
    case fs::PublishVerdict::kNoExchange: return "this disk has no way to replace " + write.file + " without the risk of losing a save";
    case fs::PublishVerdict::kBackupExists:
    case fs::PublishVerdict::kFailed: break;
  }
  return Because(write.file + " could not be written", result.error);
}

// Writes one file into the private folder, with the folders of its path.
int WriteBelow(const fs::Folder& root, const BundleFile& file) {
  const fs::Folder* at = &root;
  fs::Folder inside;
  size_t begin = 0;
  for (size_t slash = file.path.find('/'); slash != std::string::npos; slash = file.path.find('/', begin)) {
    const std::string name = file.path.substr(begin, slash - begin);
    if (name.empty() || name == "." || name == "..") return EINVAL;
    if (const int error = at->MakeFolder(name, 0700); error && error != EEXIST) return error;
    fs::OpenResult opened = fs::OpenResult::kFailed;
    int error = 0;
    fs::Folder next = at->OpenChild(name, &opened, &error);
    if (!next.ok()) return error ? error : EIO;
    inside = std::move(next);
    at = &inside;
    begin = slash + 1;
  }
  const std::string name = file.path.substr(begin);
  if (name.empty() || name == "." || name == "..") return EINVAL;
  return at->WriteNewFile(name, 0600, file.bytes);
}

std::string Writer::Review(const BundleReview& review) {
  if (!hands_.put) return "there is nowhere to keep it for your review";
  FetchFolder scratch;  // removed when this returns
  std::string why;
  if (!scratch.Make(places_.data_folder, HiddenName().substr(1), &why)) return why;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder root = fs::Folder::Open(scratch.path(), &opened, &error);
  if (!root.ok()) return Because("a private folder for it could not be opened", error);
  for (const BundleFile& file : review.files) {
    if (const int failed = WriteBelow(root, file)) return Because("a file of it could not be written", failed);
    if (!GoOn(BundleStep::kFileWritten)) return std::string();
  }
  if (!GoOn(BundleStep::kFilesFlushed)) return std::string();
  std::string problem = hands_.put(review, scratch.path());
  if (problem.empty()) GoOn(BundleStep::kInPlace);
  return problem;
}

}  // namespace

BundleHands::BundleHands() = default;
BundleHands::BundleHands(const BundleHands&) = default;
BundleHands& BundleHands::operator=(const BundleHands&) = default;
BundleHands::~BundleHands() = default;

BundleRead ReadBundleFile(const std::string& path) {
  BundleRead read;
  std::string text;
  int error = 0;
  switch (fs::ReadRegularFile(path, kMaxBundleBytes, &text, &error)) {
    case fs::ReadOutcome::kOk: return ReadBundle(text);
    case fs::ReadOutcome::kAbsent: read.problem = "It is not there any more"; break;
    case fs::ReadOutcome::kNotRegular: read.problem = "It is no file"; break;
    case fs::ReadOutcome::kTooLarge: read.problem = "It is larger than 16 MB"; break;
    case fs::ReadOutcome::kFailed: read.problem = Because("It could not be read", error); break;
  }
  return read;
}

BundleHere LookForBundle(const BundlePlaces& places, const BundleFacts& facts, const std::optional<std::vector<BundleName>>& look_for) {
  BundleHere here;
  here.os = facts.os;
  Place config;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  // The folder itself may be a link that the person made. Nothing is written then (BundleCannotWrite), but what is in it is theirs to share.
  config.folder = fs::Folder::Open(places.config_folder, &opened, &error, /*follow_link=*/true);
  if (!config.folder.ok()) {
    config.absent = opened == fs::OpenResult::kMissing && fs::KindOf(places.config_folder) == fs::PathKind::kAbsent;
    if (!config.absent) config.problem = Because("could not be read", error);
  } else if (here.problem = PersonsOwn(places, config.folder.Id()); !here.problem.empty()) {
    config.folder = fs::Folder();
    config.problem = "is not read by this run";
  }
  const Place local = OpenPlace(config, "local");
  here.commands = ReadText(config, kCommandsFileName);
  here.local_commands = ReadText(local, kCommandsFileName);
  here.keybindings = ReadText(config, kKeybindingsFileName);
  here.menus = ReadText(config, kMenusFileName);
  here.local_menus = ReadText(local, kMenusFileName);
  here.layout = ReadText(config, kLayoutFileName);
  here.local_layout = ReadText(local, kLayoutFileName);
  ReadShipped(places.defaults_folder, kCommandsFileName, /*json=*/true, &here.shipped_commands, &here.commands);
  ReadShipped(places.defaults_folder, kMenusFileName, /*json=*/false, &here.shipped_menus, &here.menus);
  ReadShipped(places.defaults_folder, kLayoutFileName, /*json=*/false, &here.shipped_layout, &here.layout);
  here.shipped_themes = facts.shipped_themes;

  size_t room = kMostItemsBytes;
  struct Kind {
    BundleKind kind;
    const char* folder;
    BundleHereNames* names;
  };
  for (const Kind& one : {Kind{BundleKind::kTheme, kThemesFolderName, &here.theme_names}, Kind{BundleKind::kBoost, kSuperBoostsFolderName, &here.boost_names},
                          Kind{BundleKind::kMod, kModsFolderName, &here.mod_names}}) {
    const Place place = OpenPlace(config, one.folder);
    *one.names = NamesIn(place);
    if (!place.folder.ok()) continue;
    for (const std::string& name : one.names->names) {
      if (name.starts_with('.')) continue;
      if (look_for && std::find(look_for->begin(), look_for->end(), BundleName{one.kind, name}) == look_for->end()) continue;
      const fs::PathKind kind = place.folder.Kind(name);
      if (kind == fs::PathKind::kFile || kind == fs::PathKind::kOther) continue;  // no item. Its name counts all the same
      here.folders.push_back(ItemReader(&room).Read(place, one.kind, name));
    }
  }

  here.command_context = facts.command_context;
  here.search_keywords = facts.search_keywords;
  here.saved_keys = facts.saved_keys;
  here.site_normalizer = facts.site_normalizer;
  const bool readable = config.folder.ok() || config.absent;
  if (facts.themes_in_use && readable) {
    std::vector<std::string> themes = *facts.themes_in_use;
    if (config.absent || AddThemesOfFiles(places.config_folder, &themes)) here.themes_in_use = std::move(themes);
  }
  std::vector<BoostSite> sites;
  std::vector<KeyChord> keys;
  if (config.absent || (readable && ReadBoostFacts(places.config_folder, facts, &sites, &keys))) {
    here.boost_sites = std::move(sites);
    if (facts.keys_in_use) {
      keys.insert(keys.end(), facts.keys_in_use->begin(), facts.keys_in_use->end());
      here.keys_in_use = std::move(keys);
    }
  }
  // Each home folder that the caller names is looked for as it is written, and by its real path. One that is not there has no real path; one whose real path cannot be had, or no real
  // path at all, leaves it unknown, and then nothing may leave.
  bool homes_known = false, homes_unsure = false;
  const auto add_home = [&](const std::string& path) {
    if (std::find(here.homes.begin(), here.homes.end(), path) == here.homes.end()) here.homes.push_back(path);
  };
  for (const std::string& home : facts.homes ? *facts.homes : std::vector<std::string>()) {
    const std::string real = fs::Canonical(home, &error);
    if (home.empty() || (real.empty() && error != ENOENT && error != ENOTDIR)) homes_unsure = true;
    if (!home.empty()) add_home(home);
    if (real.empty()) continue;
    add_home(real);
    homes_known = true;
  }
  if (homes_unsure || !homes_known || !here.problem.empty()) here.homes.clear();
  return here;
}

std::string BundleCannotWrite(const BundlePlaces& places) {
  if (!places.may_write) return "This run does not change your config folder.";
  std::string problem;
  OpenToWrite(places, /*create=*/false, &problem);
  return problem;
}

size_t BundleWriteCount(const BundleWrites& writes) { return writes.folders.size() + (writes.commands ? 1 : 0) + (writes.keybindings ? 1 : 0) + writes.review.size(); }

bool BundleWriteIsReview(const BundleWrites& writes, size_t number) { return number < BundleWriteCount(writes) && number >= BundleWriteCount(writes) - writes.review.size(); }

BundleWritten WriteOfBundle(const BundlePlaces& places, const BundleFacts& facts, const std::vector<BundleName>& look_for, const BundleWrites& writes, size_t number,
                            const BundleHands& hands) {
  BundleWritten written;
  if (number >= BundleWriteCount(writes)) return written;
  const BundleFolderWrite* folder = nullptr;
  const BundleTextWrite* text = nullptr;
  const BundleReview* review = nullptr;
  size_t at = number;
  if (at < writes.folders.size()) {
    folder = &writes.folders[at];
  } else {
    at -= writes.folders.size();
    if (writes.commands && at-- == 0) text = &*writes.commands;
    else if (writes.keybindings && at-- == 0) text = &*writes.keybindings;
    else review = &writes.review[at];
  }
  written.items = folder ? std::vector<size_t>{folder->item} : text ? text->items : std::vector<size_t>{review->item};
  std::string why = BundleCannotWrite(places);
  // The look comes last: between it and the write there is nothing but the write.
  if (why.empty()) why = BundleChangedSince(folder ? folder->rests_on : text ? text->rests_on : review->rests_on, LookForBundle(places, facts, look_for));
  Writer writer(places, hands);
  if (why.empty()) why = folder ? writer.Folder(*folder) : text ? writer.Text(*text) : writer.Review(*review);
  written.note = writer.note();
  written.stopped = writer.stopped();
  while (!why.empty() && why.back() == '.') why.pop_back();
  constexpr std::string_view kWords = "was not written: ";  // BundleChangedSince says them itself
  if (!why.empty()) written.problem = why.starts_with(kWords) ? why : std::string(kWords) + why;
  return written;
}

std::vector<std::string> RemoveBundleLeftovers(const BundlePlaces& places) {
  std::vector<std::string> said;
  if (!places.may_write) return said;
  const fs::Folder records = OpenRecords(places.data_folder, /*create=*/false);
  if (!records.ok()) return said;
  std::string problem;
  const fs::Folder config = OpenToWrite(places, /*create=*/false, &problem);
  const Which here = config.ok() && problem.empty() ? WhichOf(config.Id()) : Which();
  int error = 0;
  for (const std::string& name : records.Names(&error)) {
    if (fs::IsPublishTempName(name)) {
      records.Unlink(name);  // of a record that was being replaced: the old one is there
      continue;
    }
    constexpr std::string_view kSuffix = kRecordSuffix;
    if (!name.ends_with(kSuffix) || !IsHiddenName("." + name.substr(0, name.size() - kSuffix.size()))) continue;
    std::string text;
    unsigned long names = 0;
    unsigned long long size = 0;
    const fs::ReadOutcome read = records.ReadEntry(name, kMostRecordBytes, &text, &error, &names, &size);
    if (read == fs::ReadOutcome::kFailed) continue;
    // One that does not read was cut short while it was made, before there was a folder.
    // The folder's name is the record's own, which is one that HiddenName makes. Whatever else a file in this place says, no other folder is touched.
    const std::optional<Record> record = read == fs::ReadOutcome::kOk ? ReadRecord(text) : std::nullopt;
    Removed removed = Removed::kDone;
    if (record && record->name == "." + name.substr(0, name.size() - kSuffix.size())) {
      removed = Removed::kNotNow;  // a disk that is not there now may come back
      // Only below the config folder of this run, and only when it is the one that the record is about, wherever it is by now.
      const bool same = here.known() && here == record->config;
      if (same || (here.known() && record->config_folder == places.config_folder)) {
        fs::OpenResult opened = fs::OpenResult::kFailed;
        const fs::Folder parent = config.OpenChild(record->parent, &opened);
        if (same) removed = parent.ok() ? RemoveHidden(parent, *record) : opened == fs::OpenResult::kMissing ? Removed::kDone : Removed::kNotNow;
        else if (parent.ok() && parent.Kind(record->name) == fs::PathKind::kFolder) removed = Removed::kKept;
      }
      if (removed == Removed::kKept) said.push_back(KeptText(*record));
    }
    if (removed == Removed::kDone) records.Unlink(name);
  }
  return said;
}

BundleSaved SaveBundleFile(const std::string& path, const std::string& text, const std::function<void()>& before_last_step) {
  BundleSaved saved;
  const size_t slash = path.rfind('/');
  const std::string name = slash == std::string::npos ? std::string() : path.substr(slash + 1);
  if (name.empty()) {
    saved.problem = "It could not be saved: this is no name of a file.";
    return saved;
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder folder = fs::Folder::Open(slash == 0 ? "/" : path.substr(0, slash), &opened, &error, /*follow_link=*/true);
  if (!folder.ok()) {
    saved.problem = Because("It could not be saved: the folder could not be opened", error) + ".";
    return saved;
  }
  // What has the name now is what the person agreed to replace, or nothing has it.
  const fs::Existing seen = fs::LookAtEntry(folder, name, kMostReplacedBytes);
  fs::PublishRequest request;
  request.name = name;
  request.text = text;
  request.new_mode = 0600;
  request.keep_mode = false;
  request.refuse_read_only = true;
  request.expect_absent = !seen.present;
  request.expects = [&](const std::string& bytes) { return seen.present && bytes == seen.bytes; };
  request.max_old_bytes = kMostReplacedBytes;
  request.may_link = false;
  request.before_publish = [&](const std::string&) {
    if (before_last_step) before_last_step();
    return true;
  };
  if (seen.present && seen.why == fs::PublishWhy::kNone && !seen.readable) {
    saved.problem = "It was not saved: the file with this name could not be read or is very large, so it cannot be replaced safely. Choose another name.";
    return saved;
  }
  fs::PublishResult result = fs::PublishFile(folder, request);
  if (!seen.present && (result.verdict == fs::PublishVerdict::kNoExchange || result.verdict == fs::PublishVerdict::kFailed) && result.leftover.empty()) {
    // A disk without the one step (a USB stick, a server): made under its own name then, which never goes over anything either.
    bool made = false;
    error = folder.WriteNewFile(name, 0600, text, &made);
    if (error && made) folder.Unlink(name);
    result = fs::PublishResult();
    result.error = error;
    result.verdict = error == 0 ? fs::PublishVerdict::kWritten : error == EEXIST ? fs::PublishVerdict::kChanged : fs::PublishVerdict::kFailed;
  }
  if (result.done_anyway) {
    saved.saved = true;
    saved.note = "The shared file has the name that you chose. The file that was there changed at the last moment, so it is kept: it is called " + fs::ShownName(result.leftover) +
                 " and is in the same folder.";
    return saved;
  }
  const std::string left = result.leftover.empty() ? std::string() : " A file called " + fs::ShownName(result.leftover) + " was left in the same folder.";
  saved.saved = result.verdict == fs::PublishVerdict::kWritten;
  switch (result.verdict) {
    case fs::PublishVerdict::kWritten: break;
    case fs::PublishVerdict::kChanged:
      saved.problem = seen.present ? "It was not saved: the file with this name has changed since you chose it. Save again to replace it."
                                   : "It was not saved: a file with this name came meanwhile, and it was not replaced.";
      break;
    case fs::PublishVerdict::kRefused: saved.problem = "It was not saved: what has this name is a link, or no file of yours that may be written to. Choose another name."; break;
    case fs::PublishVerdict::kNoExchange: saved.problem = "It was not saved: this disk has no safe way to replace a file. Choose a name that nothing has."; break;
    case fs::PublishVerdict::kBackupExists:
    case fs::PublishVerdict::kFailed: saved.problem = Because("It could not be saved", result.error) + "."; break;
  }
  if (saved.saved) saved.note = left.empty() ? left : left.substr(1);
  else saved.problem += left;
  return saved;
}

}  // namespace crescent::config
