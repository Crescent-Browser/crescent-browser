// Copyright 2026 Crescent Authors. MIT License.
// Migrations of the person's config files (see migrations.h).
#include "native/core/config/migrations.h"

#include <algorithm>
#include <array>
#include <cstdint>

#include "native/core/config/loader.h"

namespace crescent::config {

// ---- SHA-256 ----

std::string Sha256Hex(std::string_view bytes) {
  static constexpr uint32_t kRound[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
      0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
      0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
      0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
      0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
      0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  // The message, a 1 bit, zeros and its length in bits, to a whole number of 64-byte blocks.
  std::string message(bytes);
  const uint64_t bits = static_cast<uint64_t>(bytes.size()) * 8;
  message.push_back('\x80');
  while (message.size() % 64 != 56) message.push_back('\0');
  for (int shift = 56; shift >= 0; shift -= 8) message.push_back(static_cast<char>((bits >> shift) & 0xFF));

  auto rotate = [](uint32_t v, int n) { return (v >> n) | (v << (32 - n)); };
  for (size_t block = 0; block < message.size(); block += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      uint32_t word = 0;
      for (int k = 0; k < 4; ++k) word = (word << 8) | static_cast<unsigned char>(message[block + i * 4 + k]);
      w[i] = word;
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t t1 = hh + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
      const uint32_t t2 = (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (uint32_t word : h) {
    for (int shift = 28; shift >= 0; shift -= 4) out.push_back(kHex[(word >> shift) & 0xF]);
  }
  return out;
}

// ---- Reading a migration ----

namespace {

constexpr size_t kStampLength = 14;  // yyyymmddHHMMSS
constexpr std::string_view kSuffix = ".toml";

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

int Number(std::string_view digits) {
  int value = 0;
  for (char c : digits) value = value * 10 + (c - '0');
  return value;
}

bool ValidStamp(std::string_view stamp) {
  for (char c : stamp) {
    if (!IsDigit(c)) return false;
  }
  const int year = Number(stamp.substr(0, 4));
  const int month = Number(stamp.substr(4, 2));
  const int day = Number(stamp.substr(6, 2));
  if (year < 1970 || month < 1 || month > 12 || day < 1) return false;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (day > kDays[month - 1] + (month == 2 && leap ? 1 : 0)) return false;
  return Number(stamp.substr(8, 2)) < 24 && Number(stamp.substr(10, 2)) < 60 && Number(stamp.substr(12, 2)) < 60;
}

// "appearance.mode": bare keys joined by dots. (A key that itself holds a dot cannot be named; Crescent has none.)
bool ParseKeyName(const Value* value, Path* out) {
  if (!value || !value->IsString()) return false;
  const std::string& text = value->string_value();
  out->clear();
  std::string part;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '.') {
      if (part.empty()) return false;
      out->push_back(std::move(part));
      part.clear();
      continue;
    }
    const char c = text[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || IsDigit(c) || c == '_' || c == '-')) return false;
    part.push_back(c);
  }
  return true;
}

std::string KeyName(const Path& path) {
  std::string name;
  for (size_t i = 0; i < path.size(); ++i) name += (i ? "." : "") + path[i];
  return name;
}

bool IsScalar(const Value* v) { return v && (v->IsString() || v->IsInteger() || v->IsFloat() || v->IsBool()); }

// One of them is the other or holds it.
bool Overlap(const Path& a, const Path& b) { return std::equal(a.begin(), a.begin() + std::min(a.size(), b.size()), b.begin()); }

bool OnlyKeys(const Value& table, std::initializer_list<std::string_view> allowed) {
  for (size_t i = 0; i < table.size(); ++i) {
    if (std::find(allowed.begin(), allowed.end(), table.key(i)) == allowed.end()) return false;
  }
  return true;
}

// The key each edit means once the renames are done: a revalue may name a renamed key by its old name.
std::vector<Path> AfterRenames(const std::vector<MigrationEdit>& edits) {
  std::vector<Path> keys;
  keys.reserve(edits.size());
  for (const MigrationEdit& edit : edits) keys.push_back(edit.key);
  for (const MigrationEdit& rename : edits) {
    if (rename.kind != MigrationEdit::Kind::kRename) continue;
    for (size_t i = 0; i < edits.size(); ++i) {
      if (edits[i].kind == MigrationEdit::Kind::kRevalue && edits[i].key == rename.key) keys[i] = rename.new_key;
    }
  }
  return keys;
}

// What the document holds under a key name. A key under a list (of an [[array of tables]], say) is there, and is never edited.
enum class At { kAbsent, kThere, kInList };
At Look(const Value& root, const Path& key, size_t from, const Value** found) {
  const Value* node = &root;
  for (size_t i = from; i < key.size(); ++i) {
    if (node->IsArray()) {
      for (size_t item = 0; item < node->size(); ++item) {
        if (Look(node->item(item), key, i, nullptr) != At::kAbsent) return At::kInList;
      }
      return At::kAbsent;
    }
    node = node->IsTable() ? node->Find(key[i]) : nullptr;
    if (!node) return At::kAbsent;
  }
  if (found) *found = node;
  return At::kThere;
}

// The part of a new name that stands in its way because it is there and is not a table; empty when none does.
std::string NotATable(const Value& root, const Path& key) {
  const Value* node = &root;
  for (size_t i = 0; i + 1 < key.size(); ++i) {
    node = node->Find(key[i]);
    if (!node) break;
    if (!node->IsTable()) return KeyName(Path(key.begin(), key.begin() + static_cast<std::ptrdiff_t>(i + 1)));
  }
  return std::string();
}

}  // namespace

bool ParseMigrationFileName(std::string_view file_name, std::string* id) {
  if (file_name.size() < kStampLength + 1 + 1 + kSuffix.size() || file_name.substr(file_name.size() - kSuffix.size()) != kSuffix) return false;
  const std::string_view stem = file_name.substr(0, file_name.size() - kSuffix.size());
  if (!ValidStamp(stem.substr(0, kStampLength)) || stem[kStampLength] != '-') return false;
  for (char c : stem.substr(kStampLength + 1)) {
    if (!((c >= 'a' && c <= 'z') || IsDigit(c) || c == '-' || c == '_')) return false;
  }
  if (id) *id = std::string(stem);
  return true;
}

ParsedMigration ParseMigration(std::string_view id, std::string_view text) {
  ParsedMigration out;
  out.migration.id = std::string(id);
  auto fail = [&out](std::string why) {
    out.error = std::move(why);
    return out;
  };
  if (text.size() > kMaxMigrationBytes) return fail("it is larger than 64 KiB");
  const ParseResult parsed = Parse(text);
  if (!parsed.ok) return fail("line " + std::to_string(parsed.error.line) + ": " + parsed.error.message);
  const Value& root = parsed.value;
  const Value* file = root.Find("file");
  if (!file || !file->IsString()) return fail("it names no file");
  out.migration.file = file->string_value();
  if (!HasExample(out.migration.file)) return fail("\"" + out.migration.file + "\" is not a file that can be migrated");
  if (!OnlyKeys(root, {"file", "stock", "rename", "remove", "revalue"})) return fail("it has a key that is not file, stock, rename, remove or revalue");

  if (const Value* stock = root.Find("stock")) {
    if (!stock->IsArray()) return fail("stock is not a list");
    for (size_t i = 0; i < stock->size(); ++i) {
      const Value& item = stock->item(i);
      const bool hex = item.IsString() && item.string_value().size() == 64 && item.string_value().find_first_not_of("0123456789abcdef") == std::string::npos;
      if (!hex) return fail("stock holds something that is not a SHA-256 in lowercase hex");
      out.migration.stock.push_back(item.string_value());
    }
  }

  for (const char* kind : {"rename", "revalue", "remove"}) {  // the order they are applied in
    const Value* list = root.Find(kind);
    if (!list) continue;
    if (!list->IsArray()) return fail(std::string(kind) + " is not written as [[" + kind + "]]");
    for (size_t i = 0; i < list->size(); ++i) {
      const Value& table = list->item(i);
      if (!table.IsTable()) return fail(std::string(kind) + " is not written as [[" + kind + "]]");
      MigrationEdit edit;
      bool ok = false;
      if (std::string_view(kind) == "rename") {
        edit.kind = MigrationEdit::Kind::kRename;
        ok = OnlyKeys(table, {"from", "to"}) && ParseKeyName(table.Find("from"), &edit.key) && ParseKeyName(table.Find("to"), &edit.new_key);
      } else if (std::string_view(kind) == "remove") {
        edit.kind = MigrationEdit::Kind::kRemove;
        ok = OnlyKeys(table, {"key"}) && ParseKeyName(table.Find("key"), &edit.key);
      } else {
        edit.kind = MigrationEdit::Kind::kRevalue;
        ok = OnlyKeys(table, {"key", "from", "to"}) && ParseKeyName(table.Find("key"), &edit.key) && IsScalar(table.Find("from")) &&
             IsScalar(table.Find("to"));
        if (ok) {
          edit.from = *table.Find("from");
          edit.to = *table.Find("to");
        }
      }
      if (!ok) return fail("a [[" + std::string(kind) + "]] entry is incomplete or has a key it should not");
      if (out.migration.edits.size() == kMaxMigrationEdits) return fail("it has more than 256 edits");
      out.migration.edits.push_back(std::move(edit));
    }
  }

  const std::vector<MigrationEdit>& edits = out.migration.edits;
  if (!edits.empty() && FormatOfFile(out.migration.file) == FileFormat::kJsonc) {
    return fail(out.migration.file + " can only be replaced when it is a stock version; Crescent cannot edit it");
  }
  // Every key of rules.toml is under a rule the person named: a migration has nothing of Crescent's there to edit.
  if (!edits.empty() && out.migration.file == "rules.toml") {
    return fail("rules.toml can only be replaced when it is a stock version; Crescent cannot edit its rules");
  }
  // Likewise layout.toml: every key of it is under a widget the person named.
  if (!edits.empty() && out.migration.file == "layout.toml") {
    return fail("layout.toml can only be replaced when it is a stock version; Crescent cannot edit its widgets");
  }
  for (const MigrationEdit& edit : edits) {
    if (out.migration.file == "links.toml" && (edit.key.front() == "route" || (!edit.new_key.empty() && edit.new_key.front() == "route"))) {
      return fail("Crescent cannot edit the [[route]] entries of links.toml");
    }
  }
  // Running a migration twice must give the same bytes (a config folder can be shared by several browser data folders), so no edit may feed another.
  const std::vector<Path> keys = AfterRenames(edits);
  for (size_t i = 0; i < edits.size(); ++i) {
    for (size_t j = 0; j < edits.size(); ++j) {
      const MigrationEdit& a = edits[i];
      const MigrationEdit& b = edits[j];
      if (a.kind == MigrationEdit::Kind::kRename && b.kind == MigrationEdit::Kind::kRename) {
        if (Overlap(a.new_key, b.key)) return fail("a rename's new name is also a rename's old name");
        if (i != j && (a.key == b.key || a.new_key == b.new_key)) return fail("two renames use the same name");
      }
      // A remove of a renamed key would take the person's value with it, or, on a second run, the value that is under that name by then.
      if (a.kind == MigrationEdit::Kind::kRemove && b.kind == MigrationEdit::Kind::kRename && (Overlap(a.key, b.key) || Overlap(a.key, b.new_key))) {
        return fail("a [[remove]] names a key that a [[rename]] moves from or to");
      }
      if (a.kind == MigrationEdit::Kind::kRevalue && b.kind == MigrationEdit::Kind::kRevalue && keys[i] == keys[j] && Equivalent(a.to, b.from)) {
        return fail("a revalue's new value is also an old value of the same key");
      }
    }
  }
  if (edits.empty() && out.migration.stock.empty()) return fail("it changes nothing");
  out.ok = true;
  return out;
}

MigrationSchedule ScheduleMigrations(const std::vector<std::string>& file_names, const std::vector<std::string>& done_ids, bool new_install) {
  MigrationSchedule schedule;
  std::vector<std::string> sorted = file_names;
  std::sort(sorted.begin(), sorted.end());
  for (const std::string& name : sorted) {
    if (name.size() < kSuffix.size() || std::string_view(name).substr(name.size() - kSuffix.size()) != kSuffix) continue;  // a README, a .keep
    std::string id;
    if (!ParseMigrationFileName(name, &id)) {
      schedule.bad_names.push_back(name);
    } else if (std::find(done_ids.begin(), done_ids.end(), id) == done_ids.end()) {
      (new_install ? schedule.mark_only : schedule.run).push_back(std::move(id));
    }
  }
  return schedule;
}

// ---- What a migration does to a file ----

MigrationPlan PlanMigration(const Migration& migration, const MigrationFile& file, const std::optional<std::string>& example) {
  MigrationPlan plan;
  const std::string& name = migration.file;
  auto done = [&plan](MigrationPlan::Action action, std::string detail) {
    plan.action = action;
    plan.detail = std::move(detail);
    return plan;
  };
  switch (file.kind) {
    case MigrationFile::Kind::kMissing:
      return done(MigrationPlan::Action::kNothing, "there is no " + name);
    case MigrationFile::Kind::kLinked:
      return done(MigrationPlan::Action::kSkip, name + " is a link (managed elsewhere)");
    case MigrationFile::Kind::kReadOnly:
      return done(MigrationPlan::Action::kSkip, name + " is read-only");
    case MigrationFile::Kind::kUnreadable:
      return done(MigrationPlan::Action::kStop, name + " cannot be read");
    case MigrationFile::Kind::kTooLarge:
      return done(MigrationPlan::Action::kStop, name + " is larger than 1 MiB");
    case MigrationFile::Kind::kContent:
      break;
  }
  if (!migration.stock.empty() && std::find(migration.stock.begin(), migration.stock.end(), Sha256Hex(file.text)) != migration.stock.end()) {
    if (!example) return done(MigrationPlan::Action::kStop, "Crescent's example of " + name + " cannot be read");
    if (*example == file.text) return done(MigrationPlan::Action::kNothing, "");
    plan.text = *example;
    return done(MigrationPlan::Action::kReplace, "");
  }
  const ParseResult parsed = ParseFile(name, file.text);
  if (!parsed.ok) return done(MigrationPlan::Action::kStop, name + ", line " + std::to_string(parsed.error.line) + ": " + parsed.error.message);

  std::string text = file.text;
  std::string left;  // what was left alone, and why
  auto leave = [&left](const Path& key, const std::string& why) {
    if (!left.empty()) left += "; ";
    left += KeyName(key) + " was left: " + why;
  };
  Value now = parsed.value;  // `text` as read: read again only after a change
  const std::vector<Path> keys = AfterRenames(migration.edits);
  for (size_t i = 0; i < migration.edits.size(); ++i) {
    const MigrationEdit& edit = migration.edits[i];
    const Path& key = keys[i];
    const Value* value = nullptr;
    const At at = Look(now, key, 0, &value);
    if (at == At::kAbsent) continue;
    if (at == At::kInList) {
      leave(key, "it is inside a list, which Crescent does not edit");
      continue;
    }
    EditResult result;
    switch (edit.kind) {
      case MigrationEdit::Kind::kRename: {
        if (Look(now, edit.new_key, 0, nullptr) != At::kAbsent) {
          leave(key, KeyName(edit.new_key) + " is already set");
          continue;
        }
        if (const std::string part = NotATable(now, edit.new_key); !part.empty()) {
          leave(key, part + " is not a table");
          continue;
        }
        result = RenameValue(text, key, edit.new_key);
        break;
      }
      case MigrationEdit::Kind::kRevalue:
        if (value->IsTable() || value->IsArray()) {
          leave(key, "it is not a single value");
          continue;
        }
        if (!Equivalent(*value, edit.from)) continue;
        result = SetValue(text, key, edit.to);
        break;
      case MigrationEdit::Kind::kRemove:
        result = RemoveValue(text, key);
        break;
    }
    if (result.status != EditStatus::kOk) {
      leave(key, result.message);
      continue;
    }
    if (!result.changed) continue;
    text = std::move(result.text);
    const ParseResult again = Parse(text);
    if (!again.ok) return done(MigrationPlan::Action::kStop, name + " could not be edited");  // the editor checks its own result, so never
    now = again.value;
  }
  if (text == file.text) return done(MigrationPlan::Action::kNothing, left);
  plan.text = std::move(text);
  return done(MigrationPlan::Action::kEdit, left);
}

// ---- Running them ----

std::vector<MigrationResult> RunScheduledMigrations(const std::vector<std::string>& ids,
                                                    const std::function<std::optional<std::string>(const std::string& id, std::string* why)>& read,
                                                    const std::function<MigrationResult(const Migration& migration)>& apply,
                                                    const std::function<void(const std::string& id)>& record) {
  std::vector<MigrationResult> results;
  std::vector<std::string> held;  // files whose later migrations wait
  for (const std::string& id : ids) {
    std::string why;
    ParsedMigration parsed;
    if (const std::optional<std::string> text = read(id, &why)) {
      parsed = ParseMigration(id, *text);
    } else {
      parsed.error = std::move(why);
    }
    const std::string file = parsed.migration.file;
    if (std::find(held.begin(), held.end(), file) != held.end()) continue;
    if (parsed.ok) {
      results.push_back(apply(parsed.migration));
    } else {  // a bad build: left unrecorded, so a fixed one runs it
      results.push_back({id, file, MigrationResult::Outcome::kFailed, "Crescent's own migration " + id + " was not used: " + parsed.error, ""});
    }
    if (results.back().outcome != MigrationResult::Outcome::kFailed) {
      record(id);
      continue;
    }
    if (!HasExample(file)) break;
    held.push_back(file);
  }
  return results;
}

// ---- The report ----

const char* MigrationOutcomeName(MigrationResult::Outcome outcome) {
  switch (outcome) {
    case MigrationResult::Outcome::kDone: return "done";
    case MigrationResult::Outcome::kSkipped: return "skipped";
    case MigrationResult::Outcome::kFailed: return "failed";
  }
  return "failed";
}

std::string BuildMigrationsJson(const std::vector<MigrationResult>& results) {
  std::string out = "[";
  for (size_t i = 0; i < results.size(); ++i) {
    const MigrationResult& result = results[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"id\": " + JsonString(result.id) + ", \"file\": " + JsonString(result.file) +
           ", \"result\": " + JsonString(MigrationOutcomeName(result.outcome));
    if (!result.detail.empty()) out += ", \"detail\": " + JsonString(result.detail);
    if (!result.backup.empty()) out += ", \"backup\": " + JsonString(result.backup);
    out += "}";
  }
  out += results.empty() ? "]" : "\n  ]";
  return out;
}

std::string MigrationStatusLine(const std::vector<MigrationResult>& results) {
  const MigrationResult* first = nullptr;
  size_t count = 0;
  for (const MigrationResult& result : results) {
    if (result.outcome == MigrationResult::Outcome::kDone) continue;
    ++count;
    // A failure is the one a person can do something about, so it is shown before a skip.
    if (!first || (result.outcome == MigrationResult::Outcome::kFailed && first->outcome != MigrationResult::Outcome::kFailed)) first = &result;
  }
  if (!first) return std::string();
  std::string line = first->outcome == MigrationResult::Outcome::kFailed
                         ? "Update step failed: " + first->detail + ". It runs again at the next start."
                         : "Update step skipped: " + first->detail + ".";
  if (count > 1) line += " (and " + std::to_string(count - 1) + " more)";
  return line;
}

}  // namespace crescent::config
