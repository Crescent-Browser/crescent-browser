// Copyright 2026 Crescent Authors. MIT License.
// The history of the config folder. See config_history.h.
#include "native/core/config/config_history.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <limits>
#include <set>
#include <tuple>
#include <unistd.h>
#include <utility>

#include "native/core/config/boost_files.h"
#include "native/core/config/canonical_json.h"
#include "native/core/config/downloads_map.h"
#include "native/core/config/hooks.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mod_stage.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/mods_stamp.h"
#include "native/core/config/pages_map.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/theme_template.h"
#include "native/core/fs/publish.h"

namespace crescent::config {

HistoryLook::HistoryLook() = default;
HistoryLook::HistoryLook(const HistoryLook&) = default;
HistoryLook::HistoryLook(HistoryLook&&) noexcept = default;
HistoryLook& HistoryLook::operator=(const HistoryLook&) = default;
HistoryLook& HistoryLook::operator=(HistoryLook&&) noexcept = default;
HistoryLook::~HistoryLook() = default;

HistoryLine::HistoryLine() = default;
HistoryLine::HistoryLine(const HistoryLine&) = default;
HistoryLine::HistoryLine(HistoryLine&&) noexcept = default;
HistoryLine& HistoryLine::operator=(const HistoryLine&) = default;
HistoryLine& HistoryLine::operator=(HistoryLine&&) noexcept = default;
HistoryLine::~HistoryLine() = default;

HistoryIndex::HistoryIndex() = default;
HistoryIndex::HistoryIndex(std::vector<HistoryLine> lines) : lines_(std::move(lines)) {}
HistoryIndex::HistoryIndex(const HistoryIndex&) = default;
HistoryIndex::HistoryIndex(HistoryIndex&&) noexcept = default;
HistoryIndex& HistoryIndex::operator=(const HistoryIndex&) = default;
HistoryIndex& HistoryIndex::operator=(HistoryIndex&&) noexcept = default;
HistoryIndex::~HistoryIndex() = default;

HistoryParse::HistoryParse() = default;
HistoryParse::HistoryParse(HistoryParse&&) noexcept = default;
HistoryParse& HistoryParse::operator=(HistoryParse&&) noexcept = default;
HistoryParse::~HistoryParse() = default;

HistoryRead::HistoryRead() = default;
HistoryRead::HistoryRead(HistoryRead&&) noexcept = default;
HistoryRead& HistoryRead::operator=(HistoryRead&&) noexcept = default;
HistoryRead::~HistoryRead() = default;

HistoryRecorded::HistoryRecorded() = default;
HistoryRecorded::HistoryRecorded(HistoryRecorded&&) noexcept = default;
HistoryRecorded& HistoryRecorded::operator=(HistoryRecorded&&) noexcept = default;
HistoryRecorded::~HistoryRecorded() = default;

namespace {

constexpr unsigned kFolderMode = 0700;
constexpr unsigned kFileMode = 0600;
constexpr int64_t kDaySeconds = 24 * 60 * 60;
constexpr int64_t kMaxSeconds = 9007199254740991;  // what canonical JSON holds
constexpr uint64_t kNumbersOfOneLook = 8;           // one for each source
constexpr int kMaxLookDepth = 16;
constexpr size_t kMaxNamedUnknown = 20;
constexpr char kLocalName[] = "local";
constexpr char kSourceBase[] = "base";
constexpr char kThemedOutName[] = "out";
constexpr char kForgottenName[] = "config-history.forgotten";  // and "-1" and so on: a store that is to be removed, whatever stopped it

// Folders whose files are kept, the ones that can run something first: they are the last to fall to a bound.
constexpr std::array<const char*, 7> kHistoryFolders = {kHooksFolderName, "scripts",        kSuperBoostsFolderName, kModesFolderName,
                                                        kPagesFolderName, kThemeTemplatesFolderName, kThemesFolderName};

std::string Why(const std::string& what, int error) { return what + (error != 0 ? ": " + fs::ErrnoText(error) : std::string()); }

bool SameStat(const fs::EntryStat& a, const fs::EntryStat& b) {
  return a.device == b.device && a.inode == b.inode && a.size == b.size && a.modified_ns == b.modified_ns && a.changed_ns == b.changed_ns;
}

// Folder::ReadEntry for a file that somebody may write at the same moment: each try reads it again. A file that is replaced or removed between the open and the fstat has no name
// left, which ReadEntry calls "not regular", as it does what is no file at all. So kNotRegular is believed when the entry itself is no file, or has a second name. One that does not
// come to rest is kFailed with kChangedWhileRead.
fs::ReadOutcome ReadSettled(const fs::Folder& folder, const std::string& name, size_t most, std::string* text, int* error) {
  for (int attempt = 0;; ++attempt) {
    unsigned long links = 0;
    unsigned long long size = 0;
    fs::ReadOutcome read = folder.ReadEntry(name, most, text, error, &links, &size);
    if (read == fs::ReadOutcome::kNotRegular && links == 0) {
      fs::EntryStat stat;
      const fs::PathKind kind = folder.StatOfEntry(name, &stat);
      if (kind == fs::PathKind::kFile || kind == fs::PathKind::kAbsent) {
        read = fs::ReadOutcome::kFailed;
        *error = fs::kChangedWhileRead;
      }
    }
    if (read != fs::ReadOutcome::kFailed || *error != fs::kChangedWhileRead || attempt >= 50) return read;
  }
}

// ---- Paths ----

std::vector<std::string_view> Parts(std::string_view path) {
  std::vector<std::string_view> parts;
  for (size_t begin = 0;;) {
    const size_t slash = path.find('/', begin);
    parts.push_back(path.substr(begin, slash == std::string_view::npos ? slash : slash - begin));
    if (slash == std::string_view::npos) return parts;
    begin = slash + 1;
  }
}

// One name that a line can hold and a person can read: no control character, valid UTF-8.
bool PlainName(std::string_view name) {
  return !name.empty() && name != "." && name != ".." && std::ranges::none_of(name, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }) &&
         fs::ValidUtf8(std::string(name));
}

// Whether a line may name `path`: below the folder, whatever is there. Not whether the history keeps it (IsHistoryPath).
bool SafePath(std::string_view path) {
  return path.size() <= kMaxHistoryPathBytes && std::ranges::all_of(Parts(path), PlainName);
}

// Whether a name or a path holds something that looks like a secret. The scanner takes a word whole ("theme-ghp_..." is one), so it is asked again after each mark in it.
bool NameHoldsSecret(std::string_view path) {
  if (!LooksLikeSecret(path).empty()) return true;
  for (size_t i = 1; i < path.size(); ++i) {
    const char before = path[i - 1];
    const bool mark = !((before >= '0' && before <= '9') || (before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z'));
    if (mark && !LooksLikeSecret(path.substr(i)).empty()) return true;
  }
  return false;
}

// Hidden names and the copies that Crescent and editors leave: <file>.bak and <file>.bak.<time>.
bool SkippedName(std::string_view name) { return name.starts_with('.') || name.ends_with(".bak") || name.find(".bak.") != std::string_view::npos; }

bool IsRootFile(std::string_view name) { return name.find('/') == std::string_view::npos && IsKnownFile(name); }

// The names that are looked at in local/.
std::vector<std::string> LocalNames() {
  std::vector<std::string> names;
  for (const std::string_view known : kKnownFiles) {
    names.emplace_back(known.starts_with(kLocalFolderPrefix) ? known.substr(kLocalFolderPrefix.size()) : known);
  }
  return names;
}

// ---- Versions ----

bool IsHash(std::string_view text) { return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos; }
bool IsStamp(std::string_view text) {
  return !text.empty() && text.size() <= 64 && text.front() >= '0' && text.front() <= '9' && text.find_first_not_of("0123456789:~") == std::string_view::npos;
}

constexpr std::array<std::pair<HistoryHeld, const char*>, 4> kHeldNames = {{
    {HistoryHeld::kSecret, "secret"},
    {HistoryHeld::kBinary, "binary"},
    {HistoryHeld::kSize, "size"},
    {HistoryHeld::kLink, "link"},
}};

constexpr std::array<HistorySource, 8> kSources = {HistorySource::kFileEdit, HistorySource::kWhileClosed, HistorySource::kSettings, HistorySource::kSync,
                                                   HistorySource::kApproval, HistorySource::kUpdate,      HistorySource::kUndo,     HistorySource::kSharedFile};

Value VersionValue(const HistoryVersion& version) {
  switch (version.kind) {
    case HistoryVersion::Kind::kAbsent:
      break;
    case HistoryVersion::Kind::kKept:
      return Value::MakeString(version.id);
    case HistoryVersion::Kind::kHeld: {
      Value held = Value::MakeTable();
      for (const auto& [why, name] : kHeldNames) {
        if (why == version.held) held.Set("held", Value::MakeString(name));
      }
      return held;
    }
    case HistoryVersion::Kind::kMod: {
      Value mod = Value::MakeTable();
      mod.Set("mod", Value::MakeString(version.id));
      return mod;
    }
  }
  return Value::MakeNull();
}

std::optional<HistoryVersion> ReadVersionValue(const Value* value) {
  if (value == nullptr) return std::nullopt;
  if (value->IsNull()) return HistoryVersion();
  if (value->IsString()) {
    if (!IsHash(value->string_value())) return std::nullopt;
    return HistoryVersion::Kept(value->string_value());
  }
  if (!value->IsTable()) return std::nullopt;
  if (const Value* held = value->Find("held"); held != nullptr && held->IsString()) {
    for (const auto& [why, name] : kHeldNames) {
      if (held->string_value() == name) return HistoryVersion::Held(why);
    }
    return std::nullopt;
  }
  if (const Value* mod = value->Find("mod"); mod != nullptr && mod->IsString() && IsStamp(mod->string_value())) return HistoryVersion::Mod(mod->string_value());
  return std::nullopt;
}

// Whether "$NAME" is a variable in this file: a script of a shell, or of something that reads it as one does. A hook has no ending as a rule.
bool HasDollarNames(std::string_view path) {
  const std::string_view name = path.substr(path.rfind('/') + 1);
  return name.find('.') == std::string_view::npos || std::ranges::any_of(std::array<std::string_view, 6>{".sh", ".bash", ".zsh", ".fish", ".pl", ".php"}, [name](std::string_view end) { return name.ends_with(end); });
}

// What the file `path` with these bytes is. Judged before it is hashed, and before anybody else sees it. Text in UTF-16 can be valid UTF-8 with NULs, where the scanner would find nothing.
HistoryVersion VersionOf(std::string_view path, const std::string& bytes) {
  if (bytes.size() > kMaxHistoryFileBytes) return HistoryVersion::Held(HistoryHeld::kSize);
  if (bytes.find('\0') != std::string::npos || !fs::ValidUtf8(bytes)) return HistoryVersion::Held(HistoryHeld::kBinary);
  if (!LooksLikeSecret(bytes).empty() || GivesSecretLiteral(bytes, HasDollarNames(path))) return HistoryVersion::Held(HistoryHeld::kSecret);
  return HistoryVersion::Kept(Sha256Hex(bytes));
}

// The mod `name` of the open folder mods/, stamped through its own handle: what is put in the place of a folder above it meanwhile is not looked at. Absent when it went; none, with
// the reason, when it or something in it could not be looked at: the stamp would say then that it changed.
std::optional<HistoryVersion> VersionOfMod(const fs::Folder& mods, const std::string& name, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder mod = mods.OpenChild(name, &result, &error);
  if (result == fs::OpenResult::kMissing || result == fs::OpenResult::kLink || result == fs::OpenResult::kNotFolder) return HistoryVersion();
  if (mod.ok()) error = mod.Access();
  if (!mod.ok() || error != 0) {
    *why = fs::ErrnoText(error);
    return std::nullopt;
  }
  ModsStampTrouble trouble;
  std::string stamp = ModsStampOf(mod, &trouble);
  if (trouble.error != 0) {
    // The name of a file of the mod is a name like any other.
    *why = (trouble.path.empty() || NameHoldsSecret(trouble.path) ? "something in it" : fs::ShownName(trouble.path)) + " could not be looked at: " + fs::ErrnoText(trouble.error);
    return std::nullopt;
  }
  return HistoryVersion::Mod(std::move(stamp));
}

HistoryVersion VersionIn(const HistoryState& state, std::string_view path) {
  const auto found = state.find(path);
  return found == state.end() ? HistoryVersion() : found->second;
}

// ---- Lines ----

struct LineRead {
  bool newer = false;
  std::optional<uint64_t> n;  // also of a line that is wrong in another way
  std::optional<HistoryLine> line;
};

LineRead ReadLine(std::string_view text) {
  LineRead read;
  ParseOptions options;
  options.max_bytes = kMaxHistoryLineBytes;
  options.json_strict = true;
  const ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok || !parsed.value.IsTable()) return read;
  const Value& root = parsed.value;
  const Value* v = root.Find("v");
  const Value* n = root.Find("n");
  if (n != nullptr && n->IsInteger() && n->integer_value() > 0 && static_cast<uint64_t>(n->integer_value()) <= kMaxHistoryNumber) read.n = static_cast<uint64_t>(n->integer_value());
  if (v == nullptr || !v->IsInteger()) return read;
  read.newer = v->integer_value() > 1;
  const Value* at = root.Find("at");
  const Value* source = root.Find("source");
  const Value* files = root.Find("files");
  if (v->integer_value() != 1 || !read.n || at == nullptr || !at->IsInteger() || at->integer_value() < 0 || source == nullptr || !source->IsString() || files == nullptr || !files->IsArray()) {
    return read;
  }
  HistoryLine line;
  line.n = *read.n;
  line.at = at->integer_value();
  line.base = source->string_value() == kSourceBase;
  if (line.base) {
    const Value* folder = root.Find("folder");
    if (folder == nullptr || !folder->IsString() || folder->string_value().empty()) return read;
    line.folder = folder->string_value();
  } else {
    const auto named = std::ranges::find_if(kSources, [&](HistorySource one) { return source->string_value() == HistorySourceName(one); });
    if (named == kSources.end()) return read;
    line.source = *named;
  }
  for (size_t i = 0; i < files->size(); ++i) {
    const Value& entry = files->item(i);
    if (!entry.IsTable()) return read;
    const Value* path = entry.Find("path");
    if (path == nullptr || !path->IsString() || !SafePath(path->string_value())) return read;
    std::optional<HistoryVersion> after = ReadVersionValue(entry.Find("after"));
    std::optional<HistoryVersion> before = line.base ? HistoryVersion() : ReadVersionValue(entry.Find("before"));
    if (!after || !before) return read;
    line.files.push_back({path->string_value(), std::move(*before), std::move(*after)});
  }
  read.line = std::move(line);
  return read;
}

void Apply(const HistoryLine& line, HistoryState* state) {
  if (line.base) state->clear();
  for (const HistoryFile& file : line.files) {
    if (file.after.kind == HistoryVersion::Kind::kAbsent) {
      state->erase(file.path);
    } else {
      state->insert_or_assign(file.path, file.after);
    }
  }
}

// Whether `line` follows from the ones before it, the last of which left `state` and had the number `last_n` (0: there is none).
bool Follows(const HistoryLine& line, uint64_t last_n, const HistoryState& state) {
  if (last_n == 0 ? !line.base : line.n != last_n + 1) return false;
  if (!line.base && line.files.empty()) return false;
  for (size_t i = 0; i < line.files.size(); ++i) {
    const HistoryFile& file = line.files[i];
    if (i > 0 && !(line.files[i - 1].path < file.path)) return false;
    if (line.base) {
      if (file.after.kind == HistoryVersion::Kind::kAbsent) return false;
      continue;
    }
    if (!(file.before == VersionIn(state, file.path))) return false;
    if (file.before == file.after && file.after.kind != HistoryVersion::Kind::kHeld) return false;
  }
  return true;
}

HistoryState StateAfterLine(const std::vector<HistoryLine>& lines, size_t count) {
  HistoryState state;
  for (size_t i = 0; i < count && i < lines.size(); ++i) Apply(lines[i], &state);
  return state;
}

void AddHashes(const HistoryVersion& version, std::set<std::string>* hashes) {
  if (version.kind == HistoryVersion::Kind::kKept) hashes->insert(version.id);
}

std::set<std::string> HashesOf(const std::vector<HistoryLine>& lines) {
  std::set<std::string> hashes;
  for (const HistoryLine& line : lines) {
    for (const HistoryFile& file : line.files) {
      AddHashes(file.before, &hashes);
      AddHashes(file.after, &hashes);
    }
  }
  return hashes;
}

// ---- Reading the store ----


// The size of a version as it is stored, for every bound. No version is larger than kMaxHistoryFileBytes: what is, is damaged and no version any more, and counts for nothing.
uint64_t StoredSize(const fs::Folder& objects, const std::string& hash) {
  fs::EntryStat stat;
  return objects.StatOfEntry(hash, &stat) == fs::PathKind::kFile && stat.size <= kMaxHistoryFileBytes ? stat.size : 0;
}

enum class ObjectIs {
  kGood,
  kAbsent,
  kBad,      // it was read, and is not the bytes of its name; or it is no file
  kUnclear,  // it could not be read. Nothing is known of it, least of all that it is bad
};
ObjectIs ReadObject(const fs::Folder& objects, const std::string& hash, std::string* text, int* error) {
  switch (ReadSettled(objects, hash, kMaxHistoryFileBytes, text, error)) {
    case fs::ReadOutcome::kOk:
      if (Sha256Hex(*text) == hash) return ObjectIs::kGood;
      text->clear();
      return ObjectIs::kBad;
    case fs::ReadOutcome::kAbsent:
      return ObjectIs::kAbsent;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
      return ObjectIs::kBad;
    case fs::ReadOutcome::kFailed:
      break;
  }
  return ObjectIs::kUnclear;
}

// ---- Folders that are to go ----

// Whose a folder is that has the name of a store to be removed. The name is no sign: anybody may give it.
enum class Whose {
  kOurs,     // the mark is in it, which was written before it got that name
  kEmpty,    // nothing is in it, as when the removal was stopped after the mark went
  kNotOurs,  // or it is no folder
  kGone,
  kUnclear,  // it could not be read
};
enum class MarkIs { kThere, kNot, kUnclear };

MarkIs ReadMark(const fs::Folder& folder, const char* mark, int* error) {
  std::string text;
  switch (ReadSettled(folder, mark, sizeof(kHistoryMarkText), &text, error)) {
    case fs::ReadOutcome::kOk: return text == kHistoryMarkText ? MarkIs::kThere : MarkIs::kNot;
    case fs::ReadOutcome::kFailed: return MarkIs::kUnclear;
    case fs::ReadOutcome::kAbsent:
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge: break;
  }
  return MarkIs::kNot;
}

// Puts the mark in the folder, whole or not at all, and on the disk. 0 or the errno.
int WriteMark(const fs::Folder& folder, const char* mark) {
  const std::string temp = fs::PublishTempName();
  bool begun = false;
  int rv = folder.WriteNewFileWithMode(temp, kFileMode, kHistoryMarkText, &begun);
  if (rv == 0) rv = folder.RenameEntry(temp, mark);
  if (rv != 0) {
    if (begun) folder.Unlink(temp);
    return rv;
  }
  rv = folder.Flush();
  return rv == ENOTSUP ? 0 : rv;
}

Whose WhoseIs(const fs::Folder& data, const std::string& name, const char* mark, int* error) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  const fs::Folder folder = data.OpenChild(name, &result, error);
  if (!folder.ok()) return result == fs::OpenResult::kMissing ? Whose::kGone : result == fs::OpenResult::kLink || result == fs::OpenResult::kNotFolder ? Whose::kNotOurs : Whose::kUnclear;
  switch (ReadMark(folder, mark, error)) {
    case MarkIs::kThere: return Whose::kOurs;
    case MarkIs::kUnclear: return Whose::kUnclear;
    case MarkIs::kNot: break;
  }
  const bool empty = folder.Names(error).empty();
  return *error != 0 ? Whose::kUnclear : empty ? Whose::kEmpty : Whose::kNotOurs;
}

// Removes a folder that is ours, or empty. The mark goes last, and only when the disk has it that the rest is gone: until then the next start knows it for ours. 0 or the errno.
int RemoveOurs(const fs::Folder& data, const std::string& name, const char* mark) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  {
    const fs::Folder folder = data.OpenChild(name, &result, &error);
    if (!folder.ok()) return error;
    const std::vector<std::string> names = folder.Names(&error);
    if (error != 0) return error;
    for (const std::string& entry : names) {
      if (entry == mark) continue;
      if (const int rv = RemoveTreeOf(folder, entry); rv != 0 && rv != ENOENT) return rv;
    }
    if (const int rv = folder.Flush(); rv != 0 && rv != ENOTSUP) return rv;
    if (const int rv = folder.Unlink(mark); rv != 0 && rv != ENOENT) return rv;
  }
  return data.RemoveFolder(name);  // not when something came into it meanwhile
}

// What RenameFreely puts after a name: nothing, or "-1" to "-99".
bool IsNumbering(std::string_view rest) {
  return rest.empty() || ((rest.size() == 2 || rest.size() == 3) && rest[0] == '-' && rest[1] != '0' && rest.find_first_not_of("0123456789", 1) == std::string_view::npos);
}

// The time in the name of a store that was put aside, or none when Crescent gives no such name.
std::optional<int64_t> DamagedTime(std::string_view name) {
  if (!name.starts_with(kHistoryDamagedPrefix)) return std::nullopt;
  name.remove_prefix(std::string_view(kHistoryDamagedPrefix).size());
  const std::string_view time = name.substr(0, name.find('-'));
  if (time.empty() || time.size() > 16 || time.find_first_not_of("0123456789") != std::string_view::npos || (time.size() > 1 && time[0] == '0') || !IsNumbering(name.substr(time.size()))) return std::nullopt;
  int64_t at = 0;
  for (const char digit : time) at = at * 10 + (digit - '0');
  return at <= kMaxSeconds ? std::optional<int64_t>(at) : std::nullopt;
}

// A folder of the store, made if it is missing. Crescent's own, and private.
bool OpenOwnFolder(const fs::Folder& parent, const char* name, fs::Folder* folder, bool* is_new, std::string* why) {
  const int made = parent.MakeFolder(name, kFolderMode);
  if (made != 0 && made != EEXIST) {
    *why = Why("the folder of the history could not be made", made);
    return false;
  }
  *is_new = made == 0;
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  *folder = parent.OpenChild(name, &result, &error);
  if (!folder->ok()) {
    *why = result == fs::OpenResult::kLink        ? "the folder of the history is a link, which is not followed"
           : result == fs::OpenResult::kNotFolder ? "a file is where the folder of the history should be"
                                                  : Why("the folder of the history could not be opened", error);
    return false;
  }
  fs::Ownership own;
  if (!folder->Own(&own, &error) || own.owner != static_cast<unsigned long>(geteuid())) {
    *why = Why("the folder of the history belongs to somebody else", error);
    return false;
  }
  if (own.mode != kFolderMode) {
    if (const int rv = folder->SetOwnMode(kFolderMode); rv != 0) {
      *why = Why("the folder of the history could not be made private", rv);
      return false;
    }
  }
  return true;
}

// The store, opened for reading: nothing is made. `missing`: there is none.
fs::Folder OpenForReading(const std::string& data_folder, bool* missing, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  *missing = false;
  const fs::Folder data = fs::Folder::Open(data_folder, &result, &error);
  fs::Folder store;
  if (data.ok()) store = data.OpenChild(kHistoryFolderName, &result, &error);
  if (store.ok()) return store;
  *missing = result == fs::OpenResult::kMissing;
  *why = *missing                              ? "nothing was recorded yet"
         : result == fs::OpenResult::kLink     ? "the folder of the history is a link, which is not followed"
         : result == fs::OpenResult::kNotFolder ? "a file is where the folder of the history should be"
                                                : Why("the history could not be opened", error);
  return store;
}

constexpr char kNewerText[] = "a later version of Crescent wrote this history, so this one leaves it alone";

// ---- Looking ----

class Looker {
 public:
  // The version of a file that need not be read again, if there is one.
  using Known = std::function<std::optional<HistoryVersion>(const std::string& path, const fs::EntryStat& stat)>;
  // Every file that was looked at, with its bytes when it can be kept and was read now, and its size. False: stop looking.
  using Saw = std::function<bool(const std::string& path, const fs::EntryStat& stat, const HistoryVersion& version, uint64_t size, const std::string* bytes)>;

  Looker(const HistoryLimits& limits, Known known, Saw saw) : limits_(limits), known_(std::move(known)), saw_(std::move(saw)) {}

  HistoryLook Run(const std::string& config_folder) {
    fs::OpenResult result = fs::OpenResult::kFailed;
    int error = 0;
    const fs::Folder root = fs::Folder::Open(config_folder, &result, &error, /*follow_link=*/true);
    if (!root.ok()) {
      look_.folder = result == fs::OpenResult::kMissing ? HistoryLook::Folder::kMissing : HistoryLook::Folder::kFailed;
      look_.why = Why("the config folder could not be opened", error);
      return std::move(look_);
    }
    if (const int denied = root.Access(); denied != 0) {
      look_.why = Why("the config folder could not be looked into", denied);
      return std::move(look_);
    }
    look_.identity = root.Id();
    if (!look_.identity) {
      look_.why = "the config folder could not be told from another";
      return std::move(look_);
    }
    look_.folder = HistoryLook::Folder::kThere;
    for (const std::string_view known : kKnownFiles) {
      if (IsRootFile(known)) LookFile(root, std::string(known), std::string(known));
    }
    if (const fs::Folder local = OpenFolder(root, kLocalName, kLocalName); local.ok()) {
      for (const std::string& name : LocalNames()) LookFile(local, name, fs::Join(kLocalName, name));
    }
    for (const char* name : kHistoryFolders) {
      if (const fs::Folder folder = OpenFolder(root, name, name); folder.ok()) Walk(folder, name, 1);
    }
    LookMods(root);
    return std::move(look_);
  }

  HistoryLook RunOne(const fs::Folder& root, const std::string& path) {
    look_.folder = HistoryLook::Folder::kThere;
    const size_t slash = path.find('/');
    if (slash == std::string::npos) {
      LookFile(root, path, path);
    } else if (const fs::Folder folder = OpenFolder(root, path.substr(0, slash), path.substr(0, slash)); folder.ok()) {
      LookFile(folder, path.substr(slash + 1), path);
    }
    return std::move(look_);
  }

 private:
  void Unknown(const std::string& path, std::string why) { look_.unknown.emplace(path, std::move(why)); }

  bool Add(const std::string& path, const fs::EntryStat& stat, HistoryVersion version, uint64_t size = 0, const std::string* bytes = nullptr) {
    if (!saw_(path, stat, version, size, bytes)) stopped_ = true;
    look_.files.emplace(path, std::move(version));
    return !stopped_;
  }

  fs::Folder OpenFolder(const fs::Folder& parent, const std::string& name, const std::string& path) {
    if (stopped_) return fs::Folder();
    fs::OpenResult result = fs::OpenResult::kFailed;
    int error = 0;
    fs::Folder folder = parent.OpenChild(name, &result, &error);
    if (folder.ok() || result == fs::OpenResult::kMissing) return folder;
    if (result == fs::OpenResult::kLink || result == fs::OpenResult::kNotFolder) {
      if (Room(path)) Add(path, fs::EntryStat(), HistoryVersion::Held(HistoryHeld::kLink));
    } else {
      Unknown(path, fs::ErrnoText(error));
    }
    return folder;
  }

  // Whether one more file may be looked at.
  bool Room(const std::string& path) {
    if (files_ < limits_.files) {
      ++files_;
      return true;
    }
    Unknown(path, "there are more than " + std::to_string(limits_.files) + " files");
    return false;
  }

  void LookFile(const fs::Folder& folder, const std::string& name, const std::string& path) {
    if (stopped_) return;
    fs::EntryStat stat;
    int error = 0;
    // Before the read: a change after this moment is seen by the next look.
    const fs::PathKind kind = folder.StatOfEntry(name, &stat, &error);
    if (kind == fs::PathKind::kAbsent) return;
    if (kind == fs::PathKind::kInaccessible) return Unknown(path, fs::ErrnoText(error));
    if (!Room(path)) return;
    if (kind != fs::PathKind::kFile) {
      Add(path, stat, HistoryVersion::Held(HistoryHeld::kLink));
      return;
    }
    std::optional<HistoryVersion> version = known_(path, stat);
    std::string bytes;
    uint64_t file_size = stat.size;
    const bool read = !version;
    if (read) {
      switch (ReadSettled(folder, name, kMaxHistoryFileBytes, &bytes, &error)) {
        case fs::ReadOutcome::kOk:
          break;
        case fs::ReadOutcome::kAbsent:
          return;
        case fs::ReadOutcome::kNotRegular:
          Add(path, stat, HistoryVersion::Held(HistoryHeld::kLink));
          return;
        case fs::ReadOutcome::kTooLarge:
          Add(path, stat, HistoryVersion::Held(HistoryHeld::kSize), file_size);
          return;
        case fs::ReadOutcome::kFailed:
          return Unknown(path, fs::ErrnoText(error));
      }
      version = VersionOf(path, bytes);
      file_size = bytes.size();
    }
    // The bytes of the look: a file that is known counts as one that was read, so that a look gives the same answer whatever was seen before it.
    if (version->kind == HistoryVersion::Kind::kKept) {
      if (file_size > limits_.look_bytes || bytes_ > limits_.look_bytes - file_size) {
        version = HistoryVersion::Held(HistoryHeld::kSize);
      } else {
        bytes_ += file_size;
      }
    }
    const bool kept = version->kind == HistoryVersion::Kind::kKept;
    Add(path, stat, std::move(*version), file_size, read && kept ? &bytes : nullptr);
  }

  // The names of `folder`, or none when it cannot be listed whole: a part of a list would make the rest look removed.
  std::vector<std::string> Names(const fs::Folder& folder, const std::string& path) {
    bool more = false;
    int error = 0;
    std::vector<std::string> names = folder.NamesUpTo(limits_.entries - std::min(limits_.entries, entries_), &more, &error);
    if (error != 0 || more) {
      Unknown(path, error != 0 ? fs::ErrnoText(error) : "there are too many files");
      return {};
    }
    entries_ += names.size();
    return names;
  }

  void Walk(const fs::Folder& folder, const std::string& path, int depth) {
    for (const std::string& name : Names(folder, path)) {
      if (stopped_) return;
      if (SkippedName(name) || (path == kThemeTemplatesFolderName && name == kThemedOutName)) continue;
      const std::string below = fs::Join(path, name);
      // Before the name goes anywhere, also into a sentence. All that is said of it is that there is one.
      if (NameHoldsSecret(below)) {
        ++look_.left_out;
        continue;
      }
      if (!SafePath(below)) {
        Unknown(fs::ShownName(below), "a path like this cannot be kept");
        continue;
      }
      int error = 0;
      if (folder.Kind(name, &error) != fs::PathKind::kFolder) {
        LookFile(folder, name, below);
      } else if (depth >= kMaxLookDepth) {
        Unknown(below, "it is too deep");
      } else if (const fs::Folder child = OpenFolder(folder, name, below); child.ok()) {
        Walk(child, below, depth + 1);
      }
    }
  }

  void LookMods(const fs::Folder& root) {
    const fs::Folder mods = OpenFolder(root, kModsFolderName, kModsFolderName);
    if (!mods.ok()) return;
    size_t count = 0;
    for (const std::string& name : Names(mods, kModsFolderName)) {
      if (stopped_) return;
      const std::string path = fs::Join(kModsFolderName, name);
      int error = 0;
      if (!SkippedName(name) && NameHoldsSecret(path)) {
        ++look_.left_out;
        continue;
      }
      if (SkippedName(name) || !SafePath(path)) continue;
      const fs::PathKind kind = mods.Kind(name, &error);
      if (kind == fs::PathKind::kInaccessible) Unknown(path, fs::ErrnoText(error));
      if (kind != fs::PathKind::kFolder) continue;
      if (++count > kMaxMods) {
        Unknown(path, "there are more than " + std::to_string(kMaxMods) + " mods");
        continue;
      }
      std::string why;
      if (std::optional<HistoryVersion> version = VersionOfMod(mods, name, &why); !version) {
        Unknown(path, std::move(why));
      } else if (version->kind != HistoryVersion::Kind::kAbsent) {
        Add(path, fs::EntryStat(), std::move(*version));
      }
    }
  }

  const HistoryLimits limits_;
  const Known known_;
  const Saw saw_;
  HistoryLook look_;
  size_t files_ = 0;
  size_t entries_ = 0;
  uint64_t bytes_ = 0;
  bool stopped_ = false;
};

}  // namespace

// ---- Small things ----

const char* HistoryHeldText(HistoryHeld held) {
  switch (held) {
    case HistoryHeld::kSecret: return "it looks like it holds a secret";
    case HistoryHeld::kBinary: return "it is not a text";
    case HistoryHeld::kSize: return "it is too large, alone or together with the other files";
    case HistoryHeld::kLink: return "it is a link, has a second name, or is no ordinary file";
  }
  return "";
}

bool HistoryVersion::operator==(const HistoryVersion& other) const { return kind == other.kind && id == other.id && (kind != Kind::kHeld || held == other.held); }

HistoryVersion HistoryVersion::Kept(std::string hash) {
  HistoryVersion version;
  version.kind = Kind::kKept;
  version.id = std::move(hash);
  return version;
}
HistoryVersion HistoryVersion::Held(HistoryHeld why) {
  HistoryVersion version;
  version.kind = Kind::kHeld;
  version.held = why;
  return version;
}
HistoryVersion HistoryVersion::Mod(std::string stamp) {
  HistoryVersion version;
  version.kind = Kind::kMod;
  version.id = std::move(stamp);
  return version;
}

const char* HistorySourceName(HistorySource source) {
  switch (source) {
    case HistorySource::kFileEdit: return "edit";
    case HistorySource::kWhileClosed: return "closed";
    case HistorySource::kSettings: return "settings";
    case HistorySource::kSync: return "sync";
    case HistorySource::kApproval: return "approval";
    case HistorySource::kUpdate: return "update";
    case HistorySource::kUndo: return "undo";
    case HistorySource::kSharedFile: return "shared-file";
  }
  return "";
}

const char* HistorySourceText(HistorySource source) {
  switch (source) {
    case HistorySource::kFileEdit: return "a file edit";
    case HistorySource::kWhileClosed: return "while Crescent was closed";
    case HistorySource::kSettings: return "Settings";
    case HistorySource::kSync: return "sync";
    case HistorySource::kApproval: return "approval";
    case HistorySource::kUpdate: return "update";
    case HistorySource::kUndo: return "undo";
    case HistorySource::kSharedFile: return "shared file";
  }
  return "";
}

bool IsHistoryPath(std::string_view path) {
  if (!SafePath(path)) return false;
  const std::vector<std::string_view> parts = Parts(path);
  if (std::ranges::any_of(parts, SkippedName) || NameHoldsSecret(path)) return false;
  if (parts.size() == 1) return IsRootFile(path);
  if (parts.front() == kLocalName) {
    return parts.size() == 2 && std::ranges::any_of(LocalNames(), [&parts](const std::string& name) { return name == parts.back(); });
  }
  if (std::ranges::find(kHistoryFolders, parts.front()) == kHistoryFolders.end()) return false;
  return parts.front() != kThemeTemplatesFolderName || parts[1] != kThemedOutName;
}

const std::string* HistoryLook::WhyUnknown(std::string_view path) const {
  for (std::string_view above = path;;) {
    if (const auto found = unknown.find(above); found != unknown.end()) return &found->second;
    const size_t slash = above.rfind('/');
    if (slash == std::string_view::npos) return nullptr;
    above = above.substr(0, slash);
  }
}

HistoryLook LookAtConfigFolder(const std::string& config_folder, const HistoryLimits& limits) {
  Looker looker(
      limits, [](const std::string&, const fs::EntryStat&) { return std::optional<HistoryVersion>(); },
      [](const std::string&, const fs::EntryStat&, const HistoryVersion&, uint64_t, const std::string*) { return true; });
  return looker.Run(config_folder);
}

HistoryLook LookAtConfigFile(const fs::Folder& root, const std::string& path) {
  Looker looker(HistoryLimits(), [](const std::string&, const fs::EntryStat&) { return std::optional<HistoryVersion>(); },
                [](const std::string&, const fs::EntryStat&, const HistoryVersion&, uint64_t, const std::string*) { return true; });
  return looker.RunOne(root, path);
}

// ---- The index ----

std::string HistoryIndex::folder() const {
  for (size_t i = lines_.size(); i > 0; --i) {
    if (lines_[i - 1].base) return lines_[i - 1].folder;
  }
  return std::string();
}

const HistoryLine* HistoryIndex::Change(uint64_t n) const {
  const auto found = std::ranges::find_if(lines_, [n](const HistoryLine& line) { return line.n == n; });
  return found == lines_.end() || found->base ? nullptr : &*found;
}

std::optional<HistoryState> HistoryIndex::StateAfter(uint64_t n) const {
  const auto found = std::ranges::find_if(lines_, [n](const HistoryLine& line) { return line.n == n; });
  if (found == lines_.end()) return std::nullopt;
  return StateAfterLine(lines_, static_cast<size_t>(found - lines_.begin()) + 1);
}

bool HistoryIndex::InNewestFolder(uint64_t n) const {
  // A line belongs to the last base before it. An older stretch of the same folder does not count: what happened in between is not known.
  return Change(n) != nullptr && std::ranges::none_of(lines_, [n](const HistoryLine& line) { return line.base && line.n > n; });
}

std::string FormatHistoryLine(const HistoryLine& line) {
  Value root = Value::MakeTable();
  root.Set("v", Value::MakeInteger(1));
  root.Set("n", Value::MakeInteger(static_cast<int64_t>(line.n)));
  root.Set("at", Value::MakeInteger(line.at));
  root.Set("source", Value::MakeString(line.base ? kSourceBase : HistorySourceName(line.source)));
  if (line.base) root.Set("folder", Value::MakeString(line.folder));
  Value files = Value::MakeArray();
  for (const HistoryFile& file : line.files) {
    Value entry = Value::MakeTable();
    entry.Set("path", Value::MakeString(file.path));
    if (!line.base) entry.Set("before", VersionValue(file.before));
    entry.Set("after", VersionValue(file.after));
    files.Append(std::move(entry));
  }
  root.Set("files", std::move(files));
  std::optional<std::string> text = CanonicalJson(root);
  if (!text) return std::string();
  text->push_back('\n');
  return std::move(*text);
}

HistoryParse ParseHistoryIndex(std::string_view text) {
  HistoryParse out;
  std::vector<HistoryLine> lines;
  HistoryState state;
  uint64_t last_n = 0;
  std::string bad;  // the first line that is wrong
  size_t number = 0;
  for (size_t at = 0; at < text.size();) {
    const size_t end = text.find('\n', at);
    const bool last = end == std::string_view::npos || end + 1 == text.size();
    const std::string_view piece = text.substr(at, end == std::string_view::npos ? end : end - at);
    ++number;
    LineRead read = ReadLine(piece);
    if (read.n) out.highest_n = std::max(out.highest_n, *read.n);
    if (read.newer) {
      out.status = HistoryParse::Status::kNewer;
      out.why = kNewerText;
      return out;
    }
    const bool good = end != std::string_view::npos && read.line && Follows(*read.line, last_n, state);
    if (good && bad.empty()) {
      Apply(*read.line, &state);
      last_n = read.line->n;
      lines.push_back(std::move(*read.line));
      out.good_bytes = end + 1;
    } else if (bad.empty() && !last) {
      bad = "line " + std::to_string(number) + " of the index is damaged";
    }
    if (end == std::string_view::npos) break;
    at = end + 1;
  }
  if (!bad.empty() || lines.empty()) {
    out.why = bad.empty() ? "the index holds nothing that can be read" : bad;
    out.good_bytes = 0;
    return out;
  }
  out.status = HistoryParse::Status::kOk;
  out.index = HistoryIndex(std::move(lines));
  return out;
}

HistoryRead ReadHistory(const std::string& data_folder) {
  HistoryRead out;
  bool missing = false;
  const fs::Folder store = OpenForReading(data_folder, &missing, &out.why);
  if (!store.ok()) {
    out.status = missing ? HistoryRead::Status::kNone : HistoryRead::Status::kFailed;
    return out;
  }
  std::string text;
  int error = 0;
  switch (ReadSettled(store, kHistoryIndexName, HistoryLimits().index_bytes + HistoryLimits().spare_index_bytes, &text, &error)) {
    case fs::ReadOutcome::kOk:
      break;
    case fs::ReadOutcome::kAbsent:
      out.status = HistoryRead::Status::kNone;
      out.why = "nothing was recorded yet";
      return out;
    case fs::ReadOutcome::kTooLarge:
      out.status = HistoryRead::Status::kDamaged;
      out.why = "the index is too large";
      return out;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kFailed:
      out.why = Why("the index of the history could not be read as an ordinary file", error);
      return out;
  }
  HistoryParse parsed = ParseHistoryIndex(text);
  out.why = std::move(parsed.why);
  switch (parsed.status) {
    case HistoryParse::Status::kOk: out.status = HistoryRead::Status::kOk; break;
    case HistoryParse::Status::kDamaged: out.status = HistoryRead::Status::kDamaged; break;
    case HistoryParse::Status::kNewer: out.status = HistoryRead::Status::kNewer; break;
  }
  out.index = std::move(parsed.index);
  return out;
}

HistoryText ReadHistoryVersion(const std::string& data_folder, const HistoryVersion& version) {
  HistoryText out;
  switch (version.kind) {
    case HistoryVersion::Kind::kAbsent:
      out.status = HistoryText::Status::kNoFile;
      out.why = "there was no such file";
      return out;
    case HistoryVersion::Kind::kHeld:
      out.status = HistoryText::Status::kNotKept;
      out.why = std::string("this version was not kept: ") + HistoryHeldText(version.held);
      return out;
    case HistoryVersion::Kind::kMod:
      out.status = HistoryText::Status::kNotKept;
      out.why = "the files of a mod are not kept here";
      return out;
    case HistoryVersion::Kind::kKept:
      break;
  }
  if (!IsHash(version.id)) {
    out.why = "that is not the name of a version";
    return out;
  }
  bool missing = false;
  const fs::Folder store = OpenForReading(data_folder, &missing, &out.why);
  if (!store.ok()) {
    if (missing) out.status = HistoryText::Status::kNotKept;
    return out;
  }
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder objects = store.OpenChild(kHistoryObjectsName, &result, &error);
  if (!objects.ok()) {
    if (result == fs::OpenResult::kMissing) out.status = HistoryText::Status::kNotKept;
    out.why = result == fs::OpenResult::kMissing ? "this version is not kept any more" : Why("the versions could not be opened", error);
    return out;
  }
  switch (ReadObject(objects, version.id, &out.text, &error)) {
    case ObjectIs::kGood:
      out.status = HistoryText::Status::kOk;
      break;
    case ObjectIs::kAbsent:
      out.status = HistoryText::Status::kNotKept;
      out.why = "this version is not kept any more";
      break;
    case ObjectIs::kBad:
      out.status = HistoryText::Status::kNotKept;
      out.why = "this version is damaged, and is not kept any more";
      break;
    case ObjectIs::kUnclear:
      out.why = Why("this version could not be read", error);
      break;
  }
  return out;
}

// ---- Recording ----

HistoryRecorder::HistoryRecorder(std::string data_folder, std::string config_folder, const HistoryLimits& limits, HistoryClock clock)
    : data_folder_(std::move(data_folder)), config_folder_(std::move(config_folder)), shown_folder_(fs::DisplayName(config_folder_)), limits_(limits), clock_(std::move(clock)) {
  if (!clock_) {
    clock_ = [] { return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
  }
}
HistoryRecorder::~HistoryRecorder() = default;

// ---- Notes ----

void HistoryRecorder::NoteWrite(std::string_view path, const std::optional<std::string>& bytes, HistorySource source) {
  notes_.push_back({std::string(path), bytes ? VersionOf(path, *bytes) : HistoryVersion(), bytes ? bytes->size() : 0, source, clock_()});
}

void HistoryRecorder::NoteMod(std::string_view id, HistorySource source) {
  if (!PlainName(id) || id.find('/') != std::string_view::npos) return;
  const std::string name(id);
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder root = fs::Folder::Open(config_folder_, &result, &error, /*follow_link=*/true);
  if (!root.ok()) return;
  const fs::Folder mods = root.OpenChild(kModsFolderName, &result, &error);
  std::string why;
  std::optional<HistoryVersion> version = mods.ok() ? VersionOfMod(mods, name, &why) : result == fs::OpenResult::kMissing ? std::optional<HistoryVersion>(HistoryVersion()) : std::nullopt;
  if (version) notes_.push_back({fs::Join(kModsFolderName, name), std::move(*version), 0, source, clock_()});
}

void HistoryRecorder::DropNote(std::string_view path) {
  for (size_t i = notes_.size(); i > 0; --i) {
    if (notes_[i - 1].path != path) continue;
    notes_.erase(notes_.begin() + static_cast<std::ptrdiff_t>(i - 1));
    return;
  }
}

// The last note of `path` that is of this very version, or none. Two held versions are the same when their reason and their size are: a hash of a secret is made nowhere.
std::optional<size_t> HistoryRecorder::NoteOf(const std::string& path, const HistoryVersion& version, uint64_t size) const {
  const int64_t now = clock_();
  for (size_t i = notes_.size(); i > 0; --i) {
    const Note& note = notes_[i - 1];
    if (note.path == path && note.version == version && (version.kind != HistoryVersion::Kind::kHeld || note.size == size) && now - note.at <= kHistoryNoteSeconds) return i - 1;
  }
  return std::nullopt;
}

// ---- The store ----

// Opens the store, and makes what is missing of it. Each time: a folder that somebody removed would still take writes through the old descriptor.
bool HistoryRecorder::OpenStore(std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  store_ = fs::Folder();
  objects_ = fs::Folder();
  data_ = fs::Folder::Open(data_folder_, &result, &error);
  if (!data_.ok()) {
    *why = result == fs::OpenResult::kLink ? "the data folder is a link, which is not followed" : Why("the data folder could not be opened", error);
    return false;
  }
  for (const auto& [parent, name, folder] : {std::tuple(&data_, kHistoryFolderName, &store_), std::tuple(&store_, kHistoryObjectsName, &objects_)}) {
    bool is_new = false;
    if (!OpenOwnFolder(*parent, name, folder, &is_new, why)) return false;
    if (is_new) names_flushed_ = false;
  }
  return true;
}

// The name of the index, and of the folders above it, is on the disk. Until it is, an older index can come back after a power failure, so nothing that it may name is removed. A
// volume that cannot say so (ENOTSUP) is taken at its word: else old versions would never go there, and what is lost then is "not kept any more".
bool HistoryRecorder::FlushNames(std::string* why) {
  if (names_flushed_) return true;
  for (const fs::Folder* folder : {&store_, &data_}) {
    if (const int rv = folder->Flush(); rv != 0 && rv != ENOTSUP) {
      *why = Why("the disk could not say that the index of the history is on it", rv);
      return false;
    }
  }
  names_flushed_ = true;
  return true;
}

void HistoryRecorder::Adopt(const HistoryIndex& index) {
  const std::vector<HistoryLine>& lines = index.lines();
  state_ = StateAfterLine(lines, lines.size());
  folder_ = index.folder();
  last_n_ = std::max(last_n_, index.last_n());
  changes_ = 0;
  oldest_at_ = kMaxSeconds;
  for (const HistoryLine& line : lines) {
    if (line.base) continue;
    ++changes_;
    oldest_at_ = std::min(oldest_at_, line.at);
  }
  object_bytes_ = 0;
  for (const std::string& hash : HashesOf(lines)) object_bytes_ += StoredSize(objects_, hash);
}

// Removes what a stop left: temporary files, and versions that no line names. `lines` are those of the index as it is on the disk, for certain (FlushNames).
void HistoryRecorder::Sweep(const std::vector<HistoryLine>& lines) {
  const std::set<std::string> named = HashesOf(lines);
  int error = 0;
  for (const std::string& name : objects_.Names(&error)) {
    if (fs::IsPublishTempName(name) || (IsHash(name) && !named.contains(name))) {
      const int rv = objects_.Unlink(name);
      if (rv != 0 && rv != ENOENT && error == 0) error = rv;
    }
  }
  not_swept_ = error != 0 ? Why("old versions could not be removed", error) : std::string();
  to_sweep_ = error != 0;
}

// Reads the index, unless it is the file that was read last. False: nothing can be recorded, with `result->why`. A store that is not there yet is no failure: `has_index_` is false.
bool HistoryRecorder::LoadIndex(int64_t now, HistoryRecorded* result) {
  if (!loaded_) {
    // First the temporary files: one that is a second name of the index would make it unreadable.
    int error = 0;
    for (const std::string& name : store_.Names(&error)) {
      if (fs::IsPublishTempName(name) || name == kHistoryAsideMark) store_.Unlink(name);  // it is still here, so it was not put aside
    }
  }
  std::string text;
  fs::EntryStat stat;
  for (int attempt = 0;; ++attempt) {
    int error = 0;
    const fs::PathKind kind = store_.StatOfEntry(kHistoryIndexName, &stat, &error);
    if (kind == fs::PathKind::kAbsent) {
      has_index_ = false;
      loaded_ = true;
      state_.clear();
      folder_.clear();
      changes_ = 0;
      oldest_at_ = kMaxSeconds;
      object_bytes_ = 0;
      good_bytes_ = 0;
      return true;
    }
    if (kind != fs::PathKind::kFile) {
      result->why = Why("the index of the history is not an ordinary file", error);
      return false;
    }
    if (loaded_ && !to_sweep_ && has_index_ && SameStat(stat, index_stat_)) return true;
    loaded_ = false;
    const fs::ReadOutcome read = ReadSettled(store_, kHistoryIndexName, limits_.index_bytes + limits_.spare_index_bytes, &text, &error);
    if (read == fs::ReadOutcome::kTooLarge) return PutAside(now, result);
    if (read == fs::ReadOutcome::kOk) {
      // What was read is the file of `stat`, whole: it is what the next line is written after.
      fs::EntryStat after;
      if (store_.StatOfEntry(kHistoryIndexName, &after) == fs::PathKind::kFile && SameStat(stat, after) && after.size == text.size()) break;
    } else if (read != fs::ReadOutcome::kAbsent) {
      result->why = Why("the index of the history could not be read as an ordinary file", error);
      return false;
    }
    if (attempt >= 50) {
      result->why = "the index of the history changes all the time";
      return false;
    }
  }
  HistoryParse parsed = ParseHistoryIndex(text);
  if (parsed.status == HistoryParse::Status::kNewer) {
    result->why = parsed.why;
    return false;
  }
  // A number that leaves no room after it is not one to go on from.
  if (parsed.highest_n <= kMaxHistoryNumber - kNumbersOfOneLook) last_n_ = std::max(last_n_, parsed.highest_n);
  if (parsed.status == HistoryParse::Status::kDamaged) return PutAside(now, result);
  has_index_ = true;
  loaded_ = true;
  index_stat_ = stat;
  good_bytes_ = parsed.good_bytes;
  last_n_ = parsed.index.last_n();
  Adopt(parsed.index);
  names_flushed_ = false;  // a run that ended may not have done it
  if (FlushNames(&not_swept_)) {
    Sweep(parsed.index.lines());
  } else {
    to_sweep_ = true;
  }
  return true;
}

// The store is damaged: it gets another name, and an empty one takes its place.
bool HistoryRecorder::PutAside(int64_t now, HistoryRecorded* result) {
  std::string name;
  int rv = WriteMark(store_, kHistoryAsideMark);
  if (rv == 0) rv = RenameFreely(kHistoryFolderName, kHistoryDamagedPrefix + std::to_string(now), &name);
  if (rv != 0) {
    result->why = Why("the history is damaged, and could not be put aside", rv);
    return false;
  }
  result->damaged = name;
  // One is kept. The one before goes when this one has its name for certain.
  if (const int flushed = data_.Flush(); flushed == 0 || flushed == ENOTSUP) RemoveDamaged(std::nullopt, now, name);
  loaded_ = false;
  has_index_ = false;
  cache_.clear();
  if (!OpenStore(&result->why)) return false;
  return LoadIndex(now, result);
}

// Renames an entry of the data folder to `name`, or to `name`-1 and so on when that is taken. *now_called is the name it got.
int HistoryRecorder::RenameFreely(const std::string& from, const std::string& name, std::string* now_called) {
  int rv = EEXIST;
  for (int attempt = 0; rv == EEXIST && attempt < 100; ++attempt) {
    *now_called = name + (attempt == 0 ? std::string() : "-" + std::to_string(attempt));
    rv = data_.RenameEntryExclusive(from, *now_called);
    if (rv == ENOTSUP) rv = data_.Kind(*now_called) == fs::PathKind::kAbsent ? data_.RenameEntry(from, *now_called) : EEXIST;
  }
  return rv;
}

// Removes the stores that were put aside before `older_than` (none: all of them), but for `except`. Empty, or why one is still there. A folder with such a name that has no mark is
// nobody's to remove here: it stays, and is named.
std::string HistoryRecorder::RemoveDamaged(std::optional<int64_t> older_than, int64_t now, const std::string& except) {
  int error = 0;
  std::string why;
  const std::vector<std::string> names = data_.Names(&error);
  if (error != 0) return Why("the data folder could not be listed", error);
  for (const std::string& name : names) {
    const std::optional<int64_t> at = DamagedTime(name);
    if (!at || name == except) continue;
    int unread = 0;
    switch (WhoseIs(data_, name, kHistoryAsideMark, &unread)) {
      case Whose::kOurs:
      case Whose::kEmpty:
        break;
      case Whose::kNotOurs:
        not_ours_.insert(name);
        continue;
      case Whose::kUnclear:
        if (why.empty()) why = Why(name + " could not be looked at", unread);
        continue;
      case Whose::kGone:
        continue;
    }
    if (older_than && *at > now) {
      // The clock was ahead then. By its own time it would stay for as long as that; so its days begin now.
      std::string renamed;
      RenameFreely(name, kHistoryDamagedPrefix + std::to_string(now), &renamed);
      continue;
    }
    if (older_than && *at >= *older_than) continue;
    if (const int rv = RemoveOurs(data_, name, kHistoryAsideMark); rv != 0 && why.empty()) why = Why(name + " could not be removed", rv);
  }
  return why;
}

// Ends a Forget that was begun, in this run or before: the store that it marked is still there, under its own name or the one that it got. That store goes last, for it is what says that
// the rest has to go. Empty, or why not. A folder with such a name and no mark stays, and is named.
std::string HistoryRecorder::FinishForget(int64_t now) {
  if (forgets_done_) return std::string();
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  data_ = fs::Folder::Open(data_folder_, &result, &error);
  if (!data_.ok()) return result == fs::OpenResult::kMissing ? std::string() : Why("the data folder could not be opened", error);
  store_is_going_ = false;
  {
    const fs::Folder store = data_.OpenChild(kHistoryFolderName, &result, &error);
    const bool none = result == fs::OpenResult::kMissing || result == fs::OpenResult::kLink || result == fs::OpenResult::kNotFolder;
    const MarkIs mark = store.ok() ? ReadMark(store, kHistoryForgetMark, &error) : none ? MarkIs::kNot : MarkIs::kUnclear;
    if (mark != MarkIs::kNot) {
      store_is_going_ = true;  // so nothing is written into it
      if (mark == MarkIs::kUnclear) return Why("the history could not be looked at", error);
      std::string name;
      if (const int rv = RenameFreely(kHistoryFolderName, kForgottenName, &name); rv != 0) return Why("the history could not be removed", rv);
      store_is_going_ = false;
    }
  }
  std::vector<std::string> left;
  constexpr std::string_view kFirst = kForgottenName;
  for (const std::string& name : data_.Names(&error)) {
    if (!name.starts_with(kFirst) || !IsNumbering(std::string_view(name).substr(kFirst.size()))) continue;
    int unread = 0;
    switch (WhoseIs(data_, name, kHistoryForgetMark, &unread)) {
      case Whose::kOurs:
      case Whose::kEmpty: left.push_back(name); break;
      case Whose::kNotOurs: not_ours_.insert(name); break;
      case Whose::kUnclear: return Why(name + " could not be looked at", unread);
      case Whose::kGone: break;
    }
  }
  if (error != 0) return Why("the data folder could not be listed", error);
  if (!left.empty()) {
    if (const int rv = data_.Flush(); rv != 0 && rv != ENOTSUP) return Why("the disk could not say that the history is gone", rv);
    if (std::string why = RemoveDamaged(std::nullopt, now, std::string()); !why.empty()) return why;
    for (const std::string& name : left) {
      if (const int rv = RemoveOurs(data_, name, kHistoryForgetMark); rv != 0 && rv != ENOENT) return Why("some versions could not be removed", rv);
    }
  }
  forgets_done_ = true;
  return std::string();
}

// Puts the bytes in the store under their hash. Empty, or why not. `made` gets the hash when the store did not have it.
std::string HistoryRecorder::PutObject(const std::string& hash, const std::string& bytes, std::vector<std::string>* made) {
  std::string there;
  int error = 0;
  const ObjectIs is = ReadObject(objects_, hash, &there, &error);
  if (is == ObjectIs::kGood) return std::string();
  if (is == ObjectIs::kUnclear) return Why("a version that is there could not be read", error);
  if (is == ObjectIs::kBad) {
    // Not the bytes of its name, and here are the ones that are: they take its place in one step, so that a line that names it is right at every moment.
    const std::string temp = fs::PublishTempName();
    bool begun = false;
    int rv = objects_.WriteNewFileWithMode(temp, kFileMode, bytes, &begun);
    if (rv == 0) rv = objects_.RenameEntry(temp, hash);
    if (rv != 0) {
      if (begun) objects_.Unlink(temp);
      to_sweep_ = true;
      return Why("a damaged version could not be replaced", rv);
    }
    replaced_ = true;
    return std::string();
  }
  fs::PublishRequest request;
  request.name = hash;
  request.text = bytes;
  request.new_mode = kFileMode;
  request.expect_absent = true;
  request.exchange = false;
  const fs::PublishResult put = fs::PublishFile(objects_, request);
  if (put.verdict != fs::PublishVerdict::kWritten || put.second_name) {
    to_sweep_ = true;
    return Why("a version could not be written", put.error);
  }
  made->push_back(hash);
  return std::string();
}

// Puts an index of these lines in the place of the one that is there, whose bytes are `old_text`, or makes the first one (none). Its name is on the disk after FlushNames only.
std::string HistoryRecorder::ReplaceIndex(const std::vector<HistoryLine>& lines, const std::optional<std::string>& old_text) {
  fs::PublishRequest request;
  request.name = kHistoryIndexName;
  for (const HistoryLine& line : lines) {
    const std::string text = FormatHistoryLine(line);
    if (text.empty()) return "the index could not be written: the name of the config folder or of a file is no text";
    request.text += text;
  }
  request.new_mode = kFileMode;
  request.keep_mode = false;
  request.exchange = false;  // a file of Crescent's own
  request.flush_to_drive = true;
  request.expect_absent = !old_text;
  if (old_text) request.expects = [&old_text](const std::string& bytes) { return bytes == *old_text; };
  request.max_old_bytes = limits_.index_bytes + limits_.spare_index_bytes;
  loaded_ = false;
  const fs::PublishResult put = fs::PublishFile(store_, request);
  if (put.verdict != fs::PublishVerdict::kWritten || put.second_name) return Why("the index could not be written", put.error);
  names_flushed_ = false;
  has_index_ = true;
  good_bytes_ = request.text.size();
  loaded_ = store_.StatOfEntry(kHistoryIndexName, &index_stat_) == fs::PathKind::kFile && index_stat_.size == good_bytes_;
  return std::string();
}

// Whether old changes have to go now.
bool HistoryRecorder::MustShorten(int64_t now) const {
  if (object_bytes_ > limits_.object_bytes || good_bytes_ > limits_.index_bytes) return true;
  return changes_ > limits_.kept_changes && oldest_at_ < now - limits_.days * kDaySeconds;
}

// Takes the oldest changes away: a new base and the lines after it, by one rename, and then the versions that no line names. Empty, or why not: everything is then still there.
std::string HistoryRecorder::Shorten(int64_t now) {
  std::string text;
  int error = 0;
  if (ReadSettled(store_, kHistoryIndexName, limits_.index_bytes + limits_.spare_index_bytes, &text, &error) != fs::ReadOutcome::kOk) return Why("the index could not be read", error);
  const HistoryParse parsed = ParseHistoryIndex(text);
  if (parsed.status != HistoryParse::Status::kOk) return parsed.why;
  const std::vector<HistoryLine>& lines = parsed.index.lines();

  std::map<std::string, uint64_t> sizes;
  for (const std::string& hash : HashesOf(lines)) sizes[hash] = StoredSize(objects_, hash);
  // When each line was, for its age. A line is at least as old as every one after it and as now, whatever the clock said: one that was ahead for a time must not keep its lines for ever.
  std::vector<int64_t> when(lines.size());
  for (size_t i = lines.size(); i > 0; --i) when[i - 1] = std::min(lines[i - 1].at, i == lines.size() ? now : when[i]);
  // The index without its first `gone` lines.
  const auto without = [&lines](size_t gone) {
    if (gone <= 1) return lines;  // the first is a base
    std::vector<HistoryLine> kept;
    if (gone >= lines.size() || !lines[gone].base) {
      HistoryLine base;
      base.base = true;
      base.n = lines[gone - 1].n;
      base.at = lines[gone - 1].at;
      base.folder = HistoryIndex(std::vector<HistoryLine>(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(gone))).folder();
      for (auto& [path, version] : StateAfterLine(lines, gone)) base.files.push_back({path, HistoryVersion(), version});
      kept.push_back(std::move(base));
    }
    kept.insert(kept.end(), lines.begin() + static_cast<std::ptrdiff_t>(gone), lines.end());
    return kept;
  };
  const auto fits = [&](size_t gone, uint64_t object_bytes, size_t index_bytes) {
    const std::vector<HistoryLine> kept = without(gone);
    uint64_t objects = 0;
    for (const std::string& hash : HashesOf(kept)) {
      if (const auto size = sizes.find(hash); size != sizes.end()) objects += size->second;
    }
    size_t index = 0;
    for (const HistoryLine& line : kept) index += FormatHistoryLine(line).size();
    return objects <= object_bytes && index <= index_bytes;
  };
  // The fewest lines from `from` on, and at most `to`, whose going makes it fit. `to` itself must.
  const auto fewest = [&](size_t from, size_t to, uint64_t object_bytes, size_t index_bytes) {
    while (from < to) {
      const size_t middle = from + (to - from) / 2;
      if (fits(middle, object_bytes, index_bytes)) {
        to = middle;
      } else {
        from = middle + 1;
      }
    }
    return to;
  };

  // How many may go before the newest changes are touched.
  size_t spare = lines.size();
  for (size_t kept = 0; spare > 0 && kept < limits_.kept_changes; --spare) kept += lines[spare - 1].base ? 0 : 1;
  size_t gone = 0;
  if (changes_ > limits_.kept_changes && oldest_at_ < now - limits_.days * kDaySeconds) {
    // One day more than must go, so that not every change of a busy day does this again.
    const int64_t oldest_kept = now - (limits_.days - 1) * kDaySeconds;
    while (gone < spare && (lines[gone].base || when[gone] < oldest_kept)) ++gone;
  }
  if (!fits(gone, limits_.object_bytes, limits_.index_bytes)) {
    // Likewise: an eighth more.
    const uint64_t less_objects = limits_.object_bytes - limits_.object_bytes / 8;
    const size_t less_index = limits_.index_bytes - limits_.index_bytes / 8;
    if (fits(spare, less_objects, less_index)) {
      gone = fewest(gone, spare, less_objects, less_index);
    } else if (fits(spare, limits_.object_bytes, limits_.index_bytes)) {
      gone = spare;
    } else if (fits(lines.size(), limits_.object_bytes, limits_.index_bytes)) {
      gone = fewest(spare, lines.size(), limits_.object_bytes, limits_.index_bytes);
    } else {
      return "the files as they are now are larger than the history may be, so nothing of it was removed";
    }
  }
  std::vector<HistoryLine> kept = without(gone);
  if (kept.size() == lines.size() && kept.front().n == lines.front().n) return std::string();
  if (std::string why = ReplaceIndex(kept, text); !why.empty()) return why;
  // The new index has to be on the disk before a version that the old one names goes.
  std::string why;
  if (FlushNames(&why)) {
    Sweep(kept);
  } else {
    to_sweep_ = true;
  }
  Adopt(HistoryIndex(std::move(kept)));
  return why;
}

HistoryRecorded HistoryRecorder::Record(HistoryMoment moment, int64_t now, const HistoryTexts& were) {
  HistoryRecorded result;
  for (int attempt = 0; attempt < 5; ++attempt) {
    const bool ended = RecordOnce(moment, std::clamp<int64_t>(now, 0, kMaxSeconds), were, &result);
    result.left_alone.assign(not_ours_.begin(), not_ours_.end());
    if (ended) return result;
    loaded_ = false;
  }
  result.recorded = false;
  result.why = "something else writes the index of the history";
  return result;
}

// False: the index is not the one that was read any more, and nothing was written. All of it again.
bool HistoryRecorder::RecordOnce(HistoryMoment moment, int64_t now, const HistoryTexts& were, HistoryRecorded* result) {
  std::string damaged = std::move(result->damaged);
  *result = HistoryRecorded();
  result->damaged = std::move(damaged);
  // First, and whatever is with the config folder: the person asked for it.
  result->not_forgotten = FinishForget(now);
  if (store_is_going_) {
    result->why = result->not_forgotten;
    return true;
  }
  if (fs::FollowedKindOf(config_folder_) == fs::PathKind::kAbsent) {
    // Its disk may be away. Nothing is known to be gone.
    result->recorded = true;
    return true;
  }
  if (NameHoldsSecret(shown_folder_)) {
    result->why = "the path of the config folder looks like it holds a secret, and a history would have to name it";
    return true;
  }
  if (!OpenStore(&result->why)) return true;
  if (!looked_for_damaged_) {
    RemoveDamaged(now - limits_.days * kDaySeconds, now, std::string());
    looked_for_damaged_ = true;
  }
  if (!LoadIndex(now, result)) return true;
  if (last_n_ > kMaxHistoryNumber - kNumbersOfOneLook) {
    result->why = "the numbers of the changes are used up; Forget history starts again";
    return true;
  }
  // What could not be made shorter the last time: before anything is added, so that the index never gets so full that it takes nothing more.
  if (has_index_ && MustShorten(now)) {
    result->not_pruned = Shorten(now);
    if (!loaded_ && !LoadIndex(now, result)) return true;
  }

  const bool whole = !has_index_ || folder_ != shown_folder_;  // a new base, with every file
  Cache seen;
  std::vector<std::string> made;
  replaced_ = false;
  std::map<std::string, uint64_t> kept_sizes;
  std::string failed;
  // A file is not read again when nothing about it is new, and the history has what was read then. Not within two seconds of its change: two changes can have one time. And one that was
  // held for the bytes of all files together is looked at again each time: there may be room now.
  const auto known = [&](const std::string& path, const fs::EntryStat& stat) -> std::optional<HistoryVersion> {
    const auto before = cache_.find(path);
    if (whole || before == cache_.end() || !SameStat(before->second.stat, stat) || !(before->second.version == VersionIn(state_, path))) return std::nullopt;
    if (std::max(stat.changed_ns, stat.modified_ns) / 1000000000 >= now - 2) return std::nullopt;
    const HistoryVersion& version = before->second.version;
    if (version.kind == HistoryVersion::Kind::kHeld && version.held == HistoryHeld::kSize && stat.size <= kMaxHistoryFileBytes) return std::nullopt;
    return version;
  };
  const auto saw = [&](const std::string& path, const fs::EntryStat& stat, const HistoryVersion& version, uint64_t size, const std::string* bytes) {
    if (were.contains(path)) return true;
    seen[path] = {stat, version, size};
    if (version.kind == HistoryVersion::Kind::kKept) kept_sizes[version.id] = size;
    if (bytes == nullptr || (!whole && version == VersionIn(state_, path))) return true;
    failed = PutObject(version.id, *bytes, &made);
    return failed.empty();
  };
  HistoryLook look = Looker(limits_, known, saw).Run(config_folder_);
  // A file that is another one by now: as it was, and with no times, so that the next look reads it.
  for (const auto& [path, bytes] : were) {
    if (look.folder != HistoryLook::Folder::kThere || !failed.empty() || !IsHistoryPath(path)) continue;
    const HistoryVersion version = VersionOf(path, bytes);
    look.files.insert_or_assign(path, version);
    seen[path] = {fs::EntryStat(), version, bytes.size()};
    if (version.kind != HistoryVersion::Kind::kKept) continue;
    kept_sizes[version.id] = bytes.size();
    if (whole || !(version == VersionIn(state_, path))) failed = PutObject(version.id, bytes, &made);
  }

  // Nothing names what was written now: it goes again, so that a full disk does not get fuller at each try.
  const auto give_up = [&](std::string why) {
    result->why = std::move(why);
    for (const std::string& hash : made) objects_.Unlink(hash);
    return true;
  };
  if (!failed.empty()) return give_up(std::move(failed));
  if (look.folder != HistoryLook::Folder::kThere) {
    if (look.folder == HistoryLook::Folder::kFailed) return give_up(std::move(look.why));
    result->recorded = true;
    return true;
  }
  result->names_left_out = look.left_out;
  result->not_looked_at = look.unknown.size();
  for (const auto& [path, why] : look.unknown) {
    if (result->not_looked_at_lines.size() >= kMaxNamedUnknown) break;
    result->not_looked_at_lines.push_back(path + ": " + why);
  }
  std::vector<HistoryLine> lines;
  if (whole) {
    HistoryLine base;
    base.base = true;
    base.folder = shown_folder_;
    for (const auto& [path, version] : look.files) base.files.push_back({path, HistoryVersion(), version});
    lines.push_back(std::move(base));
  } else {
    std::set<std::string> paths;
    for (const auto& [path, version] : state_) paths.insert(path);
    for (const auto& [path, version] : look.files) paths.insert(path);
    std::map<HistorySource, std::vector<HistoryFile>> by_source;
    for (const std::string& path : paths) {
      const HistoryVersion before = VersionIn(state_, path), after = VersionIn(look.files, path);
      if (after.kind == HistoryVersion::Kind::kAbsent && look.WhyUnknown(path) != nullptr) continue;
      const auto now_seen = seen.find(path);
      if (before == after) {
        // Two held versions say nothing of their texts. The file's times do, while this run lasts.
        if (after.kind != HistoryVersion::Kind::kHeld) continue;
        const auto last = cache_.find(path);
        if (last == cache_.end() || !(last->second.version == after) || SameStat(last->second.stat, now_seen->second.stat)) continue;
      }
      const HistorySource rest = moment == HistoryMoment::kStart             ? HistorySource::kWhileClosed
                                 : moment == HistoryMoment::kAfterMigrations ? HistorySource::kUpdate
                                                                             : HistorySource::kFileEdit;
      const std::optional<size_t> note = NoteOf(path, after, now_seen == seen.end() ? 0 : now_seen->second.size);
      by_source[note ? notes_[*note].source : rest].push_back({path, before, after});
    }
    for (auto& [source, files] : by_source) {
      HistoryLine line;
      line.source = source;
      line.files = std::move(files);
      lines.push_back(std::move(line));
    }
  }
  std::string text;
  for (size_t i = 0; i < lines.size(); ++i) {
    lines[i].n = last_n_ + 1 + i;
    lines[i].at = now;
    const std::string one = FormatHistoryLine(lines[i]);
    if (one.empty() || one.size() > kMaxHistoryLineBytes) return give_up("the change could not be written down");
    text += one;
  }
  // The state that these lines lead to has to fit by itself, with the last known versions of files that could not be looked at now: a history that is made shorter ends there.
  HistoryLine all;
  all.base = true;
  all.n = last_n_ + lines.size();
  all.at = now;
  all.folder = shown_folder_;
  {
    HistoryState then = state_;
    for (const HistoryLine& line : lines) Apply(line, &then);
    uint64_t kept_bytes = 0;
    std::set<std::string> counted;
    for (auto& [path, version] : then) {
      if (version.kind == HistoryVersion::Kind::kKept && counted.insert(version.id).second) {
        const auto size = kept_sizes.find(version.id);
        kept_bytes += size != kept_sizes.end() ? size->second : StoredSize(objects_, version.id);
      }
      all.files.push_back({path, HistoryVersion(), std::move(version)});
    }
    if (kept_bytes > limits_.object_bytes) return give_up("the files of the config folder are together larger than the history may be (" + std::to_string(limits_.object_bytes / (1024 * 1024)) + " MiB)");
  }
  if (!lines.empty() && FormatHistoryLine(all).size() > std::min(limits_.index_bytes, kMaxHistoryLineBytes)) return give_up("the config folder has more files than the history may name");

  if (!lines.empty()) {
    if (!made.empty() || replaced_) {
      if (const int rv = objects_.Flush(); rv != 0 && rv != ENOTSUP) return give_up(Why("the versions could not be written", rv));
    }
    if (!has_index_) {
      if (std::string why = ReplaceIndex(lines, std::nullopt); !why.empty()) {
        // It may be there all the same, so what it names stays. The next call reads it.
        result->why = std::move(why);
        return true;
      }
      if (FlushNames(&not_swept_)) {
        Sweep(lines);
      } else {
        to_sweep_ = true;
      }
    } else {
      if (good_bytes_ + text.size() > limits_.index_bytes + limits_.spare_index_bytes) return give_up("the index is full, and could not be made shorter: " + result->not_pruned);
      bool started = false;
      fs::EntryStat after;
      if (const int rv = store_.AppendToEntry(kHistoryIndexName, good_bytes_, text, &index_stat_, &after, &started); rv != 0) {
        loaded_ = false;
        // What was written now may be named by what is there instead: the next reading removes what is not.
        if (rv == ESTALE || (rv == ENOENT && !started)) return false;
        if (!started) return give_up(Why("the change could not be written down", rv));
        result->why = Why("the change could not be written down", rv);  // a part of it, or all, may be in the index: likewise
        return true;
      }
      good_bytes_ += text.size();
      index_stat_ = after;
      loaded_ = after.size == good_bytes_;
    }
    for (const HistoryLine& line : lines) {
      Apply(line, &state_);
      if (line.base) {
        folder_ = line.folder;
      } else {
        ++changes_;
        oldest_at_ = std::min(oldest_at_, line.at);
        result->changes.push_back(line.n);
      }
      last_n_ = line.n;
    }
    for (const std::string& hash : made) object_bytes_ += StoredSize(objects_, hash);
  }
  result->new_base = whole;
  // What is written down is recorded when the disk has the name of the file it is in.
  result->recorded = FlushNames(&result->why);
  // A note whose write is there has done its work, and so have the ones before it.
  std::set<std::string> noted;
  for (const Note& note : notes_) noted.insert(note.path);
  for (const std::string& path : noted) {
    if (look.WhyUnknown(path) != nullptr) continue;
    const auto now_seen = seen.find(path);
    const std::optional<size_t> used = NoteOf(path, VersionIn(look.files, path), now_seen == seen.end() ? 0 : now_seen->second.size);
    if (!used) continue;
    size_t at = 0;
    std::erase_if(notes_, [&](const Note& note) { return at++ <= *used && note.path == path; });
  }
  std::erase_if(notes_, [until = clock_()](const Note& note) { return until - note.at > kHistoryNoteSeconds; });
  // What could not be looked at now stays as it was last seen: a held file that was saved meanwhile is then noticed by the next look.
  for (const auto& [path, last] : cache_) {
    if (!seen.contains(path) && look.WhyUnknown(path) != nullptr) seen.emplace(path, last);
  }
  cache_ = std::move(seen);
  if (MustShorten(now)) result->not_pruned = Shorten(now);
  if (result->not_pruned.empty() && to_sweep_) result->not_pruned = not_swept_;
  return true;
}

HistoryRecorder::Forgotten HistoryRecorder::Forget(int64_t now) {
  Forgotten out;
  now = std::clamp<int64_t>(now, 0, kMaxSeconds);
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  data_ = fs::Folder::Open(data_folder_, &result, &error);
  if (!data_.ok()) {
    out.recorded.why = Why("the data folder could not be opened", error);
    return out;
  }
  // The numbers go on, so that one that somebody still has on the screen never means another change.
  if (const HistoryRead read = ReadHistory(data_folder_); read.status == HistoryRead::Status::kOk) last_n_ = std::max(last_n_, read.index.last_n());
  if (last_n_ > kMaxHistoryNumber - kNumbersOfOneLook) last_n_ = 0;
  loaded_ = false;
  has_index_ = false;
  state_.clear();
  cache_.clear();
  store_ = fs::Folder();
  objects_ = fs::Folder();
  // First a mark goes into the store, which says that it, and every store that was put aside, has to go. Then the store goes out of the way by one rename, and that is on the disk before
  // anything is removed. Whatever stops this after the mark, the next start ends it. Without a store an empty one is made for it.
  not_ours_.clear();
  forgets_done_ = false;
  {
    fs::Folder store;
    bool is_new = false;
    if (!OpenOwnFolder(data_, kHistoryFolderName, &store, &is_new, &out.recorded.why)) return out;
    if (const int rv = WriteMark(store, kHistoryForgetMark); rv != 0) {
      out.recorded.why = Why("the history could not be marked as one to remove", rv);
      return out;
    }
  }
  if (std::string why = FinishForget(now); !why.empty()) {
    out.recorded.why = std::move(why);
    return out;
  }
  if (const int flushed = data_.Flush(); flushed != 0 && flushed != ENOTSUP) {
    out.recorded.why = Why("the disk could not say that the history is gone", flushed);
    return out;
  }
  out.forgotten = true;
  notes_.clear();
  out.recorded = Record(HistoryMoment::kReload, now);
  return out;
}

}  // namespace crescent::config
