// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/code_trust.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <map>
#include <set>

#include "native/core/config/boost_files.h"
#include "native/core/config/canonical_json.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/reset.h"

namespace crescent::config {
namespace {

bool IsHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

// The kinds an approval can take from elsewhere in this version.
bool Approvable(CodeKind kind) { return kind == CodeKind::kMod || kind == CodeKind::kBoost || kind == CodeKind::kScript; }

// A text of an origin or a record: plain, not empty when written, at most kMaxOriginTextBytes, no control character.
bool PlainText(std::string_view text) {
  if (text.size() > kMaxOriginTextBytes || !internal::ValidUtf8(text)) return false;
  return std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

bool IsHexRun(std::string_view text, size_t least, size_t most) {
  return text.size() >= least && text.size() <= most && std::all_of(text.begin(), text.end(), IsHex);
}

// ---- Origin and records as values ----

constexpr std::array<std::string_view, 4> kFromNames = {"folder", "sync", "bundle", "git"};

Value OriginValue(const CodeOrigin& origin) {
  Value out = Value::MakeTable();
  out.Set("at", Value::MakeInteger(origin.at));
  out.Set("from", Value::MakeString(std::string(OriginFromName(origin.from))));
  const auto text = [&](const char* key, const std::string& value) {
    if (!value.empty()) out.Set(key, Value::MakeString(value));
  };
  text("commit", origin.commit);
  text("device", origin.device);
  text("file", origin.file);
  text("folder", origin.folder);
  if (origin.n) out.Set("n", Value::MakeInteger(*origin.n));
  text("url", origin.url);
  return out;
}

// Every key of `table` is one of `allowed`.
bool OnlyKeys(const Value& table, std::initializer_list<std::string_view> allowed) {
  for (size_t i = 0; i < table.size(); ++i) {
    if (std::find(allowed.begin(), allowed.end(), table.key(i)) == allowed.end()) return false;
  }
  return true;
}

bool ReadText(const Value& table, const char* key, std::string* out) {
  const Value* value = table.Find(key);
  if (!value) return true;
  if (!value->IsString() || value->string_value().empty()) return false;
  *out = value->string_value();
  return true;
}

std::optional<CodeOrigin> OriginFromValue(const Value& table) {
  if (!table.IsTable() || !OnlyKeys(table, {"at", "commit", "device", "file", "folder", "from", "n", "url"})) return std::nullopt;
  CodeOrigin origin;
  const Value* from = table.Find("from");
  if (!from || !from->IsString()) return std::nullopt;
  const auto at = std::find(kFromNames.begin(), kFromNames.end(), from->string_value());
  if (at == kFromNames.end()) return std::nullopt;
  origin.from = static_cast<OriginFrom>(at - kFromNames.begin());
  const Value* when = table.Find("at");
  if (!when || !when->IsInteger()) return std::nullopt;
  origin.at = when->integer_value();
  if (!ReadText(table, "commit", &origin.commit) || !ReadText(table, "device", &origin.device) || !ReadText(table, "file", &origin.file) ||
      !ReadText(table, "folder", &origin.folder) || !ReadText(table, "url", &origin.url)) {
    return std::nullopt;
  }
  if (const Value* n = table.Find("n")) {
    if (!n->IsInteger()) return std::nullopt;
    origin.n = n->integer_value();
  }
  if (!CheckOrigin(origin).empty()) return std::nullopt;
  return origin;
}

Value RecordValue(const TrustRecord& record) {
  Value out = Value::MakeTable();
  out.Set("approvedAt", Value::MakeInteger(record.approved_at));
  out.Set("author", Value::MakeString(record.author));
  out.Set("hash", Value::MakeString(record.hash));
  out.Set("n", Value::MakeInteger(record.n));
  out.Set("origin", OriginValue(record.origin));
  return out;
}

constexpr size_t kMaxTransactionBytes = 24u * 1024u;

std::optional<Value> ParseStrict(std::string_view text, size_t most = kMaxOriginBytes) {
  if (text.empty() || text.size() > most) return std::nullopt;
  ParseOptions options;
  options.max_bytes = most;
  options.json_strict = true;
  ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok) return std::nullopt;
  return std::move(parsed.value);
}

// ---- Text ----

std::string Plural(size_t count, std::string_view one, std::string_view many) { return std::to_string(count) + " " + std::string(count == 1 ? one : many); }

// Lines of `text` as a person counts them: the last one counts when it has no end.
size_t LineCount(std::string_view text) {
  if (text.empty()) return 0;
  return static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) + (text.back() == '\n' ? 0 : 1);
}

// "512 bytes", "3 KB", "2 MB".
std::string SizeOf(uint64_t bytes) {
  if (bytes < 1024) return Plural(bytes, "byte", "bytes");
  if (bytes < 1024 * 1024) return std::to_string((bytes + 512) / 1024) + " KB";
  return std::to_string((bytes + 512 * 1024) / (1024 * 1024)) + " MB";
}

bool LooksLikeText(std::string_view bytes) { return internal::ValidUtf8(bytes) && bytes.find('\0') == std::string_view::npos; }

// What JavaScript ends a line with: LF, CR, CR LF, U+2028 and U+2029. Text for the screen has each of them as one line break, so that what a program reads as the next line is
// the next line on the screen too (a bare CR after "//" ends the comment, and what follows runs).
std::string BreakLines(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\r') {
      out.push_back('\n');
      if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
    } else if (c == '\xE2' && i + 2 < text.size() && text[i + 1] == '\x80' && (text[i + 2] == '\xA8' || text[i + 2] == '\xA9')) {
      out.push_back('\n');
      i += 2;
    } else {
      out.push_back(c);
    }
  }
  return out;
}

// `text` for the screen, line by line: a tab is four spaces, and every character that shows nothing or looks like another is written out
// (code_item.h's ExactCodeText: a mark that somebody typed never looks like a real one). Stops at the last whole line within `most` bytes; *cut says it stopped before the end.
std::string ShowableText(std::string_view text, size_t most, bool* cut) {
  std::string out;
  *cut = false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    const bool last = end == std::string_view::npos;
    if (last) end = text.size();
    std::string line;
    for (const char c : text.substr(pos, end - pos)) {
      if (c == '\t') line += "    ";
      else if (c != '\r') line.push_back(c);
    }
    line = ExactCodeText(line);
    if (!out.empty() && out.size() + line.size() + 1 > most) {
      *cut = true;
      return out;
    }
    if (out.empty() && line.size() > most) {  // one line longer than all: its first `most` bytes, cut between two characters
      *cut = true;
      size_t at = most;
      while (at > 0 && (static_cast<unsigned char>(line[at]) & 0xC0) == 0x80) --at;
      return line.substr(0, at);
    }
    out += line;
    out.push_back('\n');
    pos = end + 1;
    if (last) break;
  }
  return out;
}

const ApprovalFileBytes* FindBytes(const std::vector<ApprovalFileBytes>* files, std::string_view path) {
  if (!files) return nullptr;
  for (const ApprovalFileBytes& file : *files) {
    if (file.path == path) return &file;
  }
  return nullptr;
}

const CodeFile* FindFile(const CodeItem* item, std::string_view path) {
  if (!item) return nullptr;
  for (const CodeFile& file : item->files) {
    if (file.path == path) return &file;
  }
  return nullptr;
}

std::string OriginPhrase(const CodeOrigin& origin) {
  switch (origin.from) {
    case OriginFrom::kFolder: return "the folder " + WholeCodeText(origin.folder);
    case OriginFrom::kBundle: return "the file " + WholeCodeText(origin.file);
    case OriginFrom::kGit: {
      std::string_view url = origin.url;
      for (const std::string_view scheme : {"https://", "http://", "ssh://", "git://"}) {
        if (url.starts_with(scheme)) url.remove_prefix(scheme.size());
      }
      if (url.ends_with(".git")) url.remove_suffix(4);
      return WholeCodeText(url) + " at " + WholeCodeText(origin.commit.substr(0, 7));
    }
    case OriginFrom::kSync: return WholeCodeText(origin.device);
  }
  return std::string();
}

}  // namespace

// ---- Names ----

bool IsQuarantineHash(std::string_view text) { return text.size() == 64 && std::all_of(text.begin(), text.end(), IsHex); }

std::string QuarantineItemName(CodeKind kind, std::string_view id) { return std::string(CodeKindName(kind)) + "." + std::string(id); }

std::optional<QuarantineKey> ParseQuarantineName(std::string_view name) {
  const size_t dot = name.find('.');
  if (dot == std::string_view::npos) return std::nullopt;
  const std::optional<CodeKind> kind = CodeKindFromName(name.substr(0, dot));
  if (!kind || !Approvable(*kind)) return std::nullopt;
  const std::string_view id = name.substr(dot + 1);
  if (!CheckCodeItemId(*kind, id).empty() || !ApprovalRefusal(CodeItem{*kind, std::string(id), {}, std::nullopt, {}}).empty()) return std::nullopt;
  return QuarantineKey{*kind, std::string(id)};
}

std::string QuarantineVersionPath(CodeKind kind, std::string_view id, std::string_view hash) {
  if (!Approvable(kind) || !CheckCodeItemId(kind, id).empty() || !IsQuarantineHash(hash)) return std::string();
  return std::string(kQuarantineFolderName) + "/" + QuarantineItemName(kind, id) + "/" + std::string(hash);
}

std::string QuarantineOriginPath(CodeKind kind, std::string_view id, std::string_view hash) {
  const std::string version = QuarantineVersionPath(kind, id, hash);
  return version.empty() ? version : version + kOriginFileSuffix;
}

std::string ConfigDestination(CodeKind kind, std::string_view id) {
  if (!CheckCodeItemId(kind, id).empty()) return std::string();
  switch (kind) {
    case CodeKind::kMod: return "mods/" + std::string(id);
    case CodeKind::kBoost: return "superboosts/" + std::string(id);
    case CodeKind::kScript: return "scripts/" + std::string(id);
    case CodeKind::kHook: return std::string();
  }
  return std::string();
}

bool DestinationIsFolder(CodeKind kind) { return kind != CodeKind::kScript; }

std::string ApprovalRefusal(const CodeItem& item) {
  switch (item.kind) {
    case CodeKind::kHook: return "a hook is not taken from elsewhere in this version";
    case CodeKind::kMod:
      if (IsReservedModId(item.id)) return "ids that start with “crescent.” are the mods that ship with Crescent";
      return std::string();
    case CodeKind::kScript:
      // The name has to be one the config folder's backups can keep (config_sync_files.h): letters, digits, ".", "_" and "-", no dot first.
      if (item.id.empty() || item.id.front() == '.' ||
          !std::all_of(item.id.begin(), item.id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'; })) {
        return "a script from elsewhere is named with small letters, digits, “.”, “_” and “-” only, and not starting with a dot";
      }
      return std::string();
    case CodeKind::kBoost: return std::string();
  }
  return std::string();
}

// ---- Origin ----

std::string_view OriginFromName(OriginFrom from) { return kFromNames[static_cast<size_t>(from)]; }

std::string CheckOrigin(const CodeOrigin& origin) {
  for (const std::string* text : {&origin.device, &origin.url, &origin.commit, &origin.file, &origin.folder}) {
    if (!PlainText(*text)) return "an origin text is too long, or holds a control character or text that is not UTF-8";
  }
  if (origin.at < 0) return "an origin has no time";
  if (origin.n && (*origin.n < 0 || *origin.n > (int64_t{1} << 53) - 1)) return "an origin's counter is out of range";
  const auto only = [&](bool device, bool url, bool commit, bool file, bool folder, bool n) {
    return (device || origin.device.empty()) && (url || origin.url.empty()) && (commit || origin.commit.empty()) && (file || origin.file.empty()) &&
           (folder || origin.folder.empty()) && (n || !origin.n);
  };
  switch (origin.from) {
    case OriginFrom::kFolder:
      if (origin.folder.empty()) return "a folder origin names the folder";
      return only(false, false, false, false, true, false) ? std::string() : "a folder origin names only the folder";
    case OriginFrom::kSync:
      if (origin.device.empty()) return "a sync origin names the computer";
      return only(true, false, false, false, false, true) ? std::string() : "a sync origin names only the computer and its counter";
    case OriginFrom::kBundle:
      if (origin.file.empty()) return "a bundle origin names the file";
      return only(false, false, false, true, false, false) ? std::string() : "a bundle origin names only the file";
    case OriginFrom::kGit:
      if (origin.url.empty() || !IsHexRun(origin.commit, 7, 64)) return "a git origin names the address and a commit of 7 to 64 hex digits";
      return only(false, true, true, false, false, false) ? std::string() : "a git origin names only the address and the commit";
  }
  return "an origin of no known kind";
}

std::optional<std::string> FormatOrigin(const CodeOrigin& origin) {
  if (!CheckOrigin(origin).empty()) return std::nullopt;
  return CanonicalJson(OriginValue(origin));
}

std::optional<CodeOrigin> ParseOrigin(std::string_view text) {
  const std::optional<Value> value = ParseStrict(text);
  if (!value) return std::nullopt;
  return OriginFromValue(*value);
}

std::string OriginLine(const CodeOrigin& origin) { return "From " + OriginPhrase(origin); }

std::string SignatureLine(const CodeOrigin& origin, bool signature_verified) {
  if (origin.from == OriginFrom::kSync && signature_verified) return "Signed by " + WholeCodeText(origin.device);
  return "Not signed";
}

// ---- Records ----

std::string CheckTrustRecord(const TrustRecord& record) {
  if (!IsQuarantineHash(record.hash)) return "the approved hash is not a SHA-256";
  if (record.n < 0 || record.n > (int64_t{1} << 53) - 1 || record.approved_at < 0) return "the counter or the time is out of range";
  if (!PlainText(record.author)) return "the author is not plain text";
  return CheckOrigin(record.origin);
}

std::optional<std::string> FormatTrustRecord(const TrustRecord& record) {
  if (!CheckTrustRecord(record).empty()) return std::nullopt;
  return CanonicalJson(RecordValue(record));
}

std::optional<TrustRecord> ParseTrustRecord(std::string_view text) {
  const std::optional<Value> value = ParseStrict(text);
  if (!value || !value->IsTable() || !OnlyKeys(*value, {"approvedAt", "author", "hash", "n", "origin"})) return std::nullopt;
  TrustRecord record;
  const Value* hash = value->Find("hash");
  const Value* n = value->Find("n");
  const Value* at = value->Find("approvedAt");
  const Value* author = value->Find("author");
  const Value* origin = value->Find("origin");
  if (!hash || !hash->IsString() || !n || !n->IsInteger() || !at || !at->IsInteger() || !author || !author->IsString() || !origin) return std::nullopt;
  const std::optional<CodeOrigin> read = OriginFromValue(*origin);
  if (!read) return std::nullopt;
  record.hash = hash->string_value();
  record.n = n->integer_value();
  record.approved_at = at->integer_value();
  record.author = author->string_value();
  record.origin = *read;
  if (!CheckTrustRecord(record).empty()) return std::nullopt;
  return record;
}

int64_t NextApprovalCounter(const TrustRecord* approved, const CodeOrigin& origin) {
  if (origin.n) return *origin.n;
  return approved ? approved->n + 1 : 1;
}

bool IsOlderVersion(const TrustRecord* approved, const CodeOrigin& origin) {
  return approved && origin.n && !approved->author.empty() && approved->author == origin.device && *origin.n < approved->n;
}

bool IsStillApproved(const TrustRecord& record, std::string_view hash_now) { return IsQuarantineHash(record.hash) && record.hash == hash_now; }

// ---- An approval that is under way ----

std::string StagedName(std::string_view hex) { return std::string(kStagedPrefix) + std::string(hex.substr(0, 16)); }
std::string ParkedName(std::string_view hex) { return std::string(kParkedPrefix) + std::string(hex.substr(0, 16)); }

namespace {
bool IsTransactionName(std::string_view name, std::string_view prefix) {
  return name.size() == prefix.size() + 16 && name.starts_with(prefix) && std::all_of(name.begin() + static_cast<std::ptrdiff_t>(prefix.size()), name.end(), IsHex);
}
}  // namespace
bool IsStagedName(std::string_view name) { return IsTransactionName(name, kStagedPrefix); }
bool IsParkedName(std::string_view name) { return IsTransactionName(name, kParkedPrefix); }

RecoveryStep DecideRecovery(FoundDestination destination, FoundParked parked, FoundStaged staged) {
  if (destination == FoundDestination::kUnlooked || parked == FoundParked::kUnlooked || staged == FoundStaged::kUnlooked) return RecoveryStep::kStuck;
  if (destination == FoundDestination::kNew) return RecoveryStep::kCommit;
  switch (parked) {
    case FoundParked::kAbsent:
      return RecoveryStep::kRollBack;
    case FoundParked::kRight:
      return destination == FoundDestination::kAbsent ? RecoveryStep::kPutBackThenRollBack : RecoveryStep::kStuck;
    case FoundParked::kWrong:
    case FoundParked::kUnlooked:
      break;
  }
  return RecoveryStep::kStuck;
}

std::string CheckTrustTransaction(const TrustTransaction& transaction) {
  if (!Approvable(transaction.kind) || !CheckCodeItemId(transaction.kind, transaction.id).empty()) return "the transaction is not for an item that can be approved";
  if (!IsQuarantineHash(transaction.new_hash) || transaction.pending.hash != transaction.new_hash) return "the transaction's hash is not the pending approval's";
  if (const std::string why = CheckTrustRecord(transaction.pending); !why.empty()) return why;
  if (transaction.had_old ? !(transaction.old_hash.empty() || IsQuarantineHash(transaction.old_hash)) : !transaction.old_hash.empty()) return "the transaction's old hash does not fit what was there";
  if (!IsStagedName(transaction.staged) || !IsParkedName(transaction.parked)) return "the transaction's names are not the ones an approval makes";
  return std::string();
}

std::optional<std::string> FormatTrustTransaction(const TrustTransaction& transaction) {
  if (!CheckTrustTransaction(transaction).empty()) return std::nullopt;
  Value out = Value::MakeTable();
  out.Set("hadOld", Value::MakeBool(transaction.had_old));
  out.Set("id", Value::MakeString(transaction.id));
  out.Set("kind", Value::MakeString(std::string(CodeKindName(transaction.kind))));
  out.Set("newHash", Value::MakeString(transaction.new_hash));
  out.Set("oldHash", Value::MakeString(transaction.old_hash));
  out.Set("parked", Value::MakeString(transaction.parked));
  out.Set("pending", RecordValue(transaction.pending));
  out.Set("staged", Value::MakeString(transaction.staged));
  return CanonicalJson(out);
}

std::optional<TrustTransaction> ParseTrustTransaction(std::string_view text) {
  const std::optional<Value> value = ParseStrict(text, kMaxTransactionBytes);
  if (!value || !value->IsTable() || !OnlyKeys(*value, {"hadOld", "id", "kind", "newHash", "oldHash", "parked", "pending", "staged"})) return std::nullopt;
  const Value* had_old = value->Find("hadOld");
  const Value* id = value->Find("id");
  const Value* kind = value->Find("kind");
  const Value* new_hash = value->Find("newHash");
  const Value* old_hash = value->Find("oldHash");
  const Value* parked = value->Find("parked");
  const Value* pending = value->Find("pending");
  const Value* staged = value->Find("staged");
  if (!had_old || !had_old->IsBool() || !id || !id->IsString() || !kind || !kind->IsString() || !new_hash || !new_hash->IsString() || !old_hash || !old_hash->IsString() || !parked ||
      !parked->IsString() || !pending || !staged || !staged->IsString()) {
    return std::nullopt;
  }
  const std::optional<CodeKind> kind_read = CodeKindFromName(kind->string_value());
  if (!kind_read) return std::nullopt;
  // The pending record is read by the record's own parser from its canonical text, so it passes every rule of a record.
  const std::optional<std::string> pending_text = CanonicalJson(*pending);
  const std::optional<TrustRecord> record = pending_text ? ParseTrustRecord(*pending_text) : std::nullopt;
  if (!record) return std::nullopt;
  TrustTransaction transaction;
  transaction.kind = *kind_read;
  transaction.id = id->string_value();
  transaction.new_hash = new_hash->string_value();
  transaction.pending = *record;
  transaction.had_old = had_old->bool_value();
  transaction.old_hash = old_hash->string_value();
  transaction.staged = staged->string_value();
  transaction.parked = parked->string_value();
  if (!CheckTrustTransaction(transaction).empty()) return std::nullopt;
  return transaction;
}

// ---- What a file is ----

std::set<std::string> ManifestNamedCode(std::string_view manifest_text, std::string_view mod_id) {
  std::set<std::string> named;
  const ModParse parse = ParseModManifest(manifest_text, mod_id);
  if (!parse.manifest) return named;
  for (const ModFileRef& ref : parse.manifest->file_refs) {
    if (ref.key.find("icon") == std::string::npos) named.insert(ref.path);
  }
  return named;
}

FileClass ClassifyApprovalFile(CodeKind kind, std::string_view path, std::string_view bytes, const std::set<std::string>& named_as_code) {
  const FileClass code;
  if (kind != CodeKind::kMod || named_as_code.count(std::string(path)) != 0) return code;
  const std::string_view name = path.substr(path.find_last_of('/') == std::string_view::npos ? 0 : path.find_last_of('/') + 1);
  const size_t dot = name.find_last_of('.');
  if (dot == std::string_view::npos) return code;
  std::string ext(name.substr(dot + 1));
  for (char& c : ext) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  const auto picture = [&](bool matches, const char* label) {
    FileClass out;
    if (!matches) return out;
    out.code = false;
    out.binary = true;
    out.kind = label;
    return out;
  };
  const auto text = [&](bool matches, const char* label) {
    FileClass out;
    if (!matches) return out;
    out.code = false;
    out.kind = label;
    return out;
  };
  if (ext == "png") return picture(bytes.starts_with(std::string_view("\x89PNG\r\n\x1a\n", 8)), "PNG picture");
  if (ext == "jpg" || ext == "jpeg") return picture(bytes.starts_with(std::string_view("\xFF\xD8\xFF", 3)), "JPEG picture");
  if (ext == "gif") return picture(bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a"), "GIF picture");
  if (ext == "webp") return picture(bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP", "WebP picture");
  if (ext == "woff") return picture(bytes.starts_with("wOFF"), "WOFF font");
  if (ext == "woff2") return picture(bytes.starts_with("wOF2"), "WOFF2 font");
  if (ext == "json") {
    if (!LooksLikeText(bytes)) return code;
    ParseOptions options;
    options.max_bytes = bytes.size() + 1;
    options.json_strict = true;
    return text(ParseJsonc(bytes, options).ok, "JSON");
  }
  if (ext == "css") return text(LooksLikeText(bytes), "CSS");
  if (ext == "txt" || ext == "md") return text(LooksLikeText(bytes), "text");
  return code;
}

// ---- Text for a label ----

std::vector<DisplayChunk> ChunkForDisplay(std::string_view text, size_t most) {
  most = std::max<size_t>(most, 4);
  std::vector<DisplayChunk> chunks;
  DisplayChunk current;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    end = end == std::string_view::npos ? text.size() : end + 1;  // the line with its end
    std::string_view line = text.substr(pos, end - pos);
    pos = end;
    if (line.size() > most) {
      if (!current.text.empty()) {
        chunks.push_back(std::move(current));
        current = DisplayChunk();
      }
      while (line.size() > most) {
        size_t at = most;
        while (at > 0 && (static_cast<unsigned char>(line[at]) & 0xC0) == 0x80) --at;  // between two characters
        if (at == 0) at = most;  // not UTF-8: cut where it is
        DisplayChunk piece;
        piece.text = std::string(line.substr(0, at));
        piece.continues = true;
        chunks.push_back(std::move(piece));
        line.remove_prefix(at);
      }
      current.text = std::string(line);
      continue;
    }
    if (!current.text.empty() && current.text.size() + line.size() > most) {
      chunks.push_back(std::move(current));
      current = DisplayChunk();
    }
    current.text += line;
  }
  if (!current.text.empty()) chunks.push_back(std::move(current));
  return chunks;
}

// ---- Versions and size ----

std::string QuarantineApprovedKey(std::string_view item, std::string_view hash) { return std::string(item) + "/" + std::string(hash); }

QuarantineAddPlan PlanQuarantineAdd(const std::vector<QuarantinedVersion>& there, const QuarantinedVersion& incoming, const std::vector<std::string>& approved_hashes,
                                    bool may_evict) {
  QuarantineAddPlan plan;
  const std::set<std::string> approved(approved_hashes.begin(), approved_hashes.end());
  const auto is_approved = [&](const QuarantinedVersion& v) { return approved.count(QuarantineApprovedKey(v.item, v.hash)) != 0; };
  if (std::any_of(there.begin(), there.end(), [&](const QuarantinedVersion& v) { return v.item == incoming.item && v.hash == incoming.hash; })) {
    plan.outcome = QuarantineAddPlan::Outcome::kAlreadyThere;
    return plan;
  }
  if (incoming.bytes > kMaxQuarantineBytes) {
    plan.reason = "it is larger than the 64 MB that Crescent keeps for code from elsewhere";
    return plan;
  }
  std::vector<QuarantinedVersion> left = there;
  const auto older = [](const QuarantinedVersion& a, const QuarantinedVersion& b) {
    if (a.at != b.at) return a.at < b.at;
    if (a.item != b.item) return a.item < b.item;
    return a.hash < b.hash;
  };
  const auto evict = [&](const QuarantinedVersion& v) {
    plan.evict.push_back(v);
    left.erase(std::find(left.begin(), left.end(), v));
  };
  // Five versions of one item, the new one included: the oldest that was not approved go first.
  for (;;) {
    std::vector<QuarantinedVersion> mine;
    for (const QuarantinedVersion& v : left) {
      if (v.item == incoming.item) mine.push_back(v);
    }
    if (mine.size() + 1 <= kMaxQuarantineVersions) break;
    std::sort(mine.begin(), mine.end(), older);
    const auto drop = std::find_if(mine.begin(), mine.end(), [&](const QuarantinedVersion& v) { return !is_approved(v); });
    if (drop == mine.end()) {
      plan.reason = "it already has five versions here that were all approved";
      plan.evict.clear();
      return plan;
    }
    evict(*drop);
  }
  const auto total = [&] {
    uint64_t sum = incoming.bytes;
    for (const QuarantinedVersion& v : left) sum += v.bytes;
    return sum;
  };
  // Over 64 MiB: the oldest versions that are neither approved nor the newest of their item, whichever item they are of.
  while (total() > kMaxQuarantineBytes) {
    std::map<std::string, const QuarantinedVersion*> newest;
    for (const QuarantinedVersion& v : left) {
      auto [at, fresh] = newest.emplace(v.item, &v);
      if (!fresh && older(*at->second, v)) at->second = &v;
    }
    std::vector<QuarantinedVersion> candidates;
    for (const QuarantinedVersion& v : left) {
      if (!is_approved(v) && newest[v.item] != &v) candidates.push_back(v);
    }
    if (candidates.empty()) {
      plan.reason = "Crescent keeps at most 64 MB of code from elsewhere, and what is here is all approved or the latest of its item";
      plan.evict.clear();
      return plan;
    }
    evict(*std::min_element(candidates.begin(), candidates.end(), older));
  }
  if (!may_evict && !plan.evict.empty()) {
    plan.evict.clear();
    plan.reason = "there is no room for it beside what waits for you already: approve or remove something under Code from elsewhere first";
    return plan;
  }
  plan.outcome = QuarantineAddPlan::Outcome::kAdd;
  return plan;
}

size_t ShownLineCount(std::string_view bytes) {
  const std::string text = BreakLines(bytes);
  return static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) + (!text.empty() && text.back() != '\n' ? 1 : 0);
}

std::string FileSizeText(uint64_t bytes) { return SizeOf(bytes); }

std::string ShownFileText(std::string_view bytes, size_t most, bool* cut) { return ShowableText(BreakLines(bytes), most, cut); }

// ---- Building ----

namespace {

std::atomic<bool (*)(std::string_view)> g_public_suffix{nullptr};

void AddProblems(const std::vector<CodeProblem>& problems, size_t more, TrustBuild* out) {
  for (const CodeProblem& problem : problems) out->problems.push_back(problem.message);
  if (more > 0) out->problems.push_back(std::to_string(more) + " more problems");
}

const CodeFileInput* FindInput(const std::vector<CodeFileInput>& files, std::string_view path) {
  for (const CodeFileInput& file : files) {
    if (file.path == path) return &file;
  }
  return nullptr;
}

void Finish(CodeItemResult result, TrustBuild* out) {
  if (!result.item) {
    AddProblems(result.problems, result.more_problems, out);
    return;
  }
  if (const std::string refusal = ApprovalRefusal(*result.item); !refusal.empty()) {
    out->problems.push_back(refusal);
    return;
  }
  out->hash = CodeItemHash(*result.item);
  out->item = std::move(result.item);
}

void BuildMod(const std::string& id, std::vector<CodeFileInput> files, TrustBuild* out) {
  ModFolderInput input;
  input.folder_name = id;
  input.files = std::move(files);
  ModReading reading = ReadModFolder(input);
  out->hidden_files = reading.hidden_files;
  for (const ModProblem& problem : reading.problems) (problem.warning ? out->warnings : out->problems).push_back(problem.message);
  if (reading.more_problems > 0) out->problems.push_back(std::to_string(reading.more_problems) + " more problems");
  if (reading.needs_newer) out->problems.push_back("the mod needs a newer Crescent");
  if (reading.manifest) out->name = reading.manifest->name;
  if (!reading.ok || !reading.item || reading.needs_newer || !out->problems.empty()) return;
  CodeItemResult result;
  result.item = std::move(reading.item);
  Finish(std::move(result), out);
}

void BuildBoost(const std::string& id, std::vector<CodeFileInput> files, TrustBuild* out) {
  const CodeFileInput* toml = FindInput(files, "boost.toml");
  std::optional<std::string_view> text;
  if (toml && toml->bytes) text = *toml->bytes;
  const BoostFile file = ReadBoostFile(id, text, Os::kMac, g_public_suffix.load());
  if (!file.ok) {
    out->problems.push_back(file.error.empty() ? std::string("boost.toml is not one Crescent reads") : file.error);
    return;
  }
  out->warnings = file.warnings;
  const CodeFileInput* script = FindInput(files, "script.js");
  bool loads = !file.var_loads.empty();
  for (const char* css : {"style.css", "zap.css"}) {
    const CodeFileInput* sheet = FindInput(files, css);
    if (!sheet || !sheet->bytes) continue;
    const BoostCssCheck check = CheckBoostCss(*sheet->bytes);
    if (!check.problem.empty()) out->problems.push_back(std::string(css) + " " + check.problem);
    loads = loads || check.loads_from_network();
  }
  if (script && script->bytes) {
    if (const std::string why = BoostScriptProblem(*script->bytes); !why.empty()) out->problems.push_back("script.js " + why);
  }
  const bool no_code = !script && !loads;
  const std::string no_code_text =
      "this SuperBoost holds no code (a stylesheet that loads nothing from the network is data), so it needs no approval: put it in superboosts/ yourself";
  if (!out->problems.empty()) {
    if (no_code) out->problems.push_back(no_code_text);
    return;
  }
  CodeItemInput input;
  input.kind = CodeKind::kBoost;
  input.id = id;
  input.files = std::move(files);
  BoostMatch match;
  for (const BoostSite& site : file.sites) match.sites.push_back((site.subdomains ? "*." : "") + site.host);
  match.paths = file.paths;
  match.exclude = file.exclude;
  match.http = file.http;
  match.frames = file.all_frames ? "all" : "top";
  match.world = file.world == BoostWorld::kMain ? "main" : "isolated";
  match.run_at = file.run_at == BoostRunAt::kStart ? "start" : file.run_at == BoostRunAt::kEnd ? "end" : "idle";
  input.match = std::move(match);
  input.permissions.crescent = file.permissions;
  out->name = file.name;
  if (no_code) {
    // Data keeps the same rules (its files, its names, its sites); it only gets no item, because nobody has to approve it.
    const CodeItemResult built = BuildCodeItem(input);
    out->data_only = built.item.has_value();
    if (!built.item) AddProblems(built.problems, built.more_problems, out);
    out->problems.push_back(no_code_text);
    return;
  }
  Finish(BuildCodeItem(input), out);
}

}  // namespace

void SetPublicSuffixCheck(bool (*is_public_suffix)(std::string_view host)) { g_public_suffix.store(is_public_suffix); }

bool (*PublicSuffixCheck())(std::string_view host) { return g_public_suffix.load(); }

TrustBuild BuildTrustItem(CodeKind kind, const std::string& id, std::vector<CodeFileInput> files) {
  TrustBuild out;
  out.name = id;
  if (!Approvable(kind)) {
    out.problems.push_back("a hook is not taken from elsewhere in this version");
    return out;
  }
  if (const std::string why = CheckCodeItemId(kind, id); !why.empty()) {
    out.problems.push_back(why);
    return out;
  }
  switch (kind) {
    case CodeKind::kMod: BuildMod(id, std::move(files), &out); break;
    case CodeKind::kBoost: BuildBoost(id, std::move(files), &out); break;
    case CodeKind::kScript: {
      CodeItemInput input;
      input.kind = kind;
      input.id = id;
      input.files = std::move(files);
      Finish(BuildCodeItem(input), &out);
      break;
    }
    case CodeKind::kHook: break;
  }
  if (!out.item && out.problems.empty()) out.problems.push_back("the files are not an item Crescent can take");
  if (out.name.empty()) out.name = id;
  return out;
}

// ---- The prompt ----

std::string ApprovalDayText(int64_t seconds) {
  static constexpr std::array<const char*, 12> kMonths = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  // Days since 1970 to a civil date (Howard Hinnant's algorithm).
  int64_t days = seconds / 86400;
  if (seconds % 86400 < 0) --days;
  days += 719468;
  const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const int64_t day_of_era = days - era * 146097;
  const int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
  const int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const int64_t month_part = (5 * day_of_year + 2) / 153;
  const int64_t day = day_of_year - (153 * month_part + 2) / 5 + 1;
  const int64_t month = month_part < 10 ? month_part + 3 : month_part - 9;
  return std::to_string(day) + " " + kMonths[static_cast<size_t>(month - 1)];
}

ApprovalView BuildApprovalView(const ApprovalInput& input) {
  ApprovalView view;
  const CodeItem& next = *input.next;
  const bool first = input.approved == nullptr;
  view.prompt = DescribeCodeItem(input.approved, next);
  view.name = input.name.empty() ? next.id : input.name;
  const CodeOrigin fallback;
  const CodeOrigin& origin = input.origin ? *input.origin : fallback;
  view.from_line = OriginLine(origin);
  view.title = "“" + WholeCodeText(view.name) + "” from " + OriginPhrase(origin);
  view.signature_line = SignatureLine(origin, input.signature_verified);
  view.kind_line = view.prompt.kind_text + " · " + view.prompt.size_text;
  view.runs_inside = view.prompt.runs_inside;
  view.older = IsOlderVersion(input.approved_record, origin);
  if (!input.approved_record) {
    view.version_line = origin.n ? "Version " + std::to_string(*origin.n) : "First version";
  } else {
    const std::string was = "you approved version " + std::to_string(input.approved_record->n) + " on " + ApprovalDayText(input.approved_record->approved_at);
    if (view.older) view.version_line = "An older version" + std::string(origin.n ? " (version " + std::to_string(*origin.n) + ")" : "") + "; " + was;
    else view.version_line = (origin.n ? "Version " + std::to_string(*origin.n) : std::string("A new version")) + "; " + was;
  }
  view.after_line = next.kind == CodeKind::kMod ? "After this it is on this computer, switched off." : "After this it is on this computer.";
  if (input.in_config_folder_now) {
    view.replaces_line = "This replaces what is in " + ConfigDestination(next.kind, next.id) + " now. A copy of it is kept in config-backups.";
  }
  view.must_read_to_end = next.kind == CodeKind::kScript || (next.kind == CodeKind::kBoost && FindFile(&next, "script.js") != nullptr);

  std::set<std::string> named_as_code;
  if (next.kind == CodeKind::kMod) {
    if (const ApprovalFileBytes* manifest = FindBytes(input.next_files, "manifest.json")) named_as_code = ManifestNamedCode(manifest->bytes, next.id);
  }
  size_t shown = 0;
  // A file of code that is not shown whole cannot be read, and so cannot be approved: the first such file says why.
  const auto block = [&](const std::string& path, const std::string& why) {
    if (view.blocked.empty()) view.blocked = WholeCodeText(path) + " " + why + ", so this cannot be approved here.";
  };
  for (const CodeFileLine& line : view.prompt.files) {
    ApprovalFileText file;
    file.path = line.path;
    // What it is is decided from its bytes, never from its name alone; a file whose bytes are not here is code.
    const ApprovalFileBytes* bytes_now = FindBytes(input.next_files, line.path);
    const FileClass file_class = bytes_now ? ClassifyApprovalFile(next.kind, line.path, bytes_now->bytes, named_as_code) : FileClass();
    const bool is_code = file_class.code;
    bool hidden = false;  // its text is not here
    if (view.files.size() >= kMaxApprovalShownFiles) {
      ++view.files_not_shown;
      if (view.must_read_to_end) view.can_read_to_end = false;
      if (is_code) block(line.path, "is one of more files than this window shows");
      continue;
    }
    const bool removed = line.change && *line.change == CodeFileDelta::Change::kRemoved;
    const ApprovalFileBytes* now = removed ? nullptr : FindBytes(input.next_files, line.path);
    const ApprovalFileBytes* before = FindBytes(input.approved_files, line.path);
    if (removed) {
      file.summary = "removed";
    } else if (!now) {
      file.summary = "not shown here";
      hidden = true;
      if (is_code) block(line.path, "could not be read for this window");
    } else if (file_class.binary) {
      file.summary = file_class.kind + ", " + SizeOf(now->bytes.size()) + (line.change && *line.change == CodeFileDelta::Change::kChanged ? ", changed" : "");
    } else if (!LooksLikeText(now->bytes) || (before && !LooksLikeText(before->bytes))) {
      file.summary = "not text, " + SizeOf(now->bytes.size());
      if (is_code) block(line.path, internal::ValidUtf8(now->bytes) ? "holds a NUL byte, which is not text" : "is not valid UTF-8 text");
    } else if (before && line.change && *line.change == CodeFileDelta::Change::kChanged) {
      // Line ends are compared as the program reads them; a file that only changed its line ends says so.
      const std::string before_text = BreakLines(before->bytes);
      const std::string now_text = BreakLines(now->bytes);
      if (before->bytes == now->bytes) {
        const CodeFile* was = FindFile(input.approved, line.path);
        const CodeFile* is = FindFile(&next, line.path);
        file.summary = is && is->exec ? "now may be run" : was && was->exec ? "may no longer be run" : "changed";
      } else if (before_text == now_text) {
        file.summary = "only its line endings changed";
        file.is_change = true;
      } else if (before_text.size() > kMaxApprovalFileBytes || now_text.size() > kMaxApprovalFileBytes ||
                 (LineCount(before_text) + 1) * (LineCount(now_text) + 1) > kMaxApprovalDiffCells) {
        // Too big to compare without a table that grows with both: nothing is allocated for one, and both versions are shown whole.
        file.summary = "changed; too large to compare here, so both versions are shown whole";
        file.is_change = true;
        const std::string both = "The version you approved:\n" + before_text + "\nThis version:\n" + now_text;
        if (shown + kMaxApprovalFileBytes <= kMaxApprovalShownBytes || shown == 0) file.text = ShowableText(both, kMaxApprovalFileBytes, &file.cut);
        else hidden = true;
      } else {
        const LineDiff diff = DiffLines(before_text, now_text, line.path, line.path, 100000);
        file.summary = Plural(std::max(diff.removed, diff.added), "line changed", "lines changed");
        file.is_change = true;
        if (shown + kMaxApprovalFileBytes <= kMaxApprovalShownBytes || shown == 0) file.text = ShowableText(diff.text, kMaxApprovalFileBytes, &file.cut);
        else hidden = true;
      }
    } else {
      const std::string now_text = BreakLines(now->bytes);
      file.summary = (first ? "" : "new file, ") + Plural(LineCount(now_text), "line", "lines");
      if (first && now->bytes.empty()) file.summary = "empty";
      if (shown + now_text.size() <= kMaxApprovalShownBytes || shown == 0) file.text = ShowableText(now_text, kMaxApprovalFileBytes, &file.cut);
      else hidden = true;
    }
    if (!file_class.code && !file_class.binary && now && !removed) file.summary = file_class.kind + ", " + file.summary;
    if (hidden && file.summary.find("not shown here") == std::string::npos) file.summary += ", not shown here";
    if ((hidden || file.cut) && view.must_read_to_end) view.can_read_to_end = false;
    if (is_code && file.cut) block(line.path, "is too long to be shown in full");
    if (is_code && hidden && now) block(line.path, "does not fit in this window with the others");
    shown += file.text.size();
    view.files.push_back(std::move(file));
  }
  if (!view.blocked.empty()) view.can_read_to_end = false;
  return view;
}

}  // namespace crescent::config
