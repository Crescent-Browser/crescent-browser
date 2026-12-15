// Copyright 2026 Crescent Authors. MIT License.
// Site icon records (see icon_sync.h and SPEC 6.12).
#include "native/core/sync/icon_sync.h"

#include <algorithm>
#include <utility>

namespace crescent::sync {

namespace {

constexpr std::string_view kImagePrefix = kIconImagePrefix;
constexpr std::string_view kPagePrefix = kIconPagePrefix;
// More than any node op adds to the synced state beyond its own text (the same allowance theme_sync.cc makes): split layouts it may leave to be normalized (SPEC 6.8).
constexpr int64_t kNodeOpBytes = 2048;
constexpr int64_t kScopeBytes = 3;  // "all"
constexpr size_t kHexChars = 32;

std::string Str(const Json& object, const char* key) {
  const Json* value = object.Get(key);
  return value && value->is_string() ? value->as_string() : std::string();
}

bool IsHex(std::string_view text, size_t length) {
  return text.size() == length && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

bool StartsWithNoCase(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(text[i]) != prefix[i]) return false;
  }
  return true;
}

// A record's size in the synced state, as the reducer counts it (SPEC 6.8): key, canonical value, scope, 32.
int64_t RowBytes(const std::string& key, const Json& value, int64_t scope) { return static_cast<int64_t>(key.size()) + scope + static_cast<int64_t>(CanonicalJson(value).size()) + 32; }

Json PutOp(const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("value", std::move(value));
  op.Set("scope", "all");
  return op;
}

Json DeleteOp(const std::string& key) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", "settings");
  op.Set("key", key);
  return op;
}

Json Command(Json ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kIconActorName);
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  return command;
}

bool ProfileIdOk(std::string_view id) {
  if (id.empty() || id.size() > 128 || id == "root" || id == "trash") return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'; });
}

IconImageRecord ReadImage(const Crypto& crypto, const std::string& img, const Json& value) {
  IconImageRecord record;
  record.row_bytes = RowBytes(IconImageRecordKey(img), value, kScopeBytes);
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return record;
  if (version->as_int() != kIconRecordVersion) {
    record.kind = IconImageRecord::Kind::kUnknownVersion;
    return record;
  }
  const Json* size = value.Get("size");
  const Json* png = value.Get("png");
  if (png && png->is_string()) record.png_bytes = static_cast<int64_t>(std::min(png->as_string().size() / 4 * 3, kMaxIconPngBytes));
  if (value.members().size() != 3 || !size || !size->is_int() || size->as_int() != kIconPixels || !png || !png->is_string()) return record;
  try {
    if (CanonicalJson(value).size() > kMaxIconValueBytes) return record;
    Bytes bytes = DecodeBase64(png->as_string(), 33, kMaxIconPngBytes);
    if (IconImageKey(crypto, bytes) != img || !IconPngProblem(bytes).empty()) return record;
    record.png_bytes = static_cast<int64_t>(bytes.size());
    record.png = std::move(bytes);
    record.kind = IconImageRecord::Kind::kLive;
  } catch (...) {
  }
  return record;
}

IconPageRecord ReadPage(const std::string& page, const Json& value) {
  IconPageRecord record;
  record.row_bytes = RowBytes(IconPageRecordKey(page), value, kScopeBytes);
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return record;
  if (version->as_int() != kIconRecordVersion) {
    record.kind = IconPageRecord::Kind::kUnknownVersion;
    return record;
  }
  const Json* img = value.Get("img");
  if (value.members().size() == 2 && img && img->is_string() && IsHex(img->as_string(), kHexChars)) {
    record.kind = IconPageRecord::Kind::kLive;
    record.img = img->as_string();
  }
  return record;
}

}  // namespace

// ---- Addresses and keys ----

std::optional<std::string> CanonicalIconUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxIconUrlBytes || !ValidUtf8(std::string(url))) return std::nullopt;
  for (const char c : url) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7f || byte == '\\') return std::nullopt;
  }
  std::string_view rest;
  bool https = false;
  if (StartsWithNoCase(url, "https://")) {
    https = true;
    rest = url.substr(8);
  } else if (StartsWithNoCase(url, "http://")) {
    rest = url.substr(7);
  } else {
    return std::nullopt;
  }
  const size_t end = rest.find_first_of("/?#");
  std::string_view authority = end == std::string_view::npos ? rest : rest.substr(0, end);
  const std::string_view tail = end == std::string_view::npos ? std::string_view() : rest.substr(end);
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority.remove_prefix(at + 1);
  std::string_view host = authority;
  std::string_view port;
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    host = authority.substr(0, close + 1);
    const std::string_view after = authority.substr(close + 1);
    if (!after.empty()) {
      if (after[0] != ':') return std::nullopt;
      port = after.substr(1);
    }
  } else {
    if (const size_t colon = authority.rfind(':'); colon != std::string_view::npos) {
      host = authority.substr(0, colon);
      port = authority.substr(colon + 1);
    }
    if (host.find_first_of(":[]") != std::string_view::npos) return std::nullopt;
  }
  if (host.empty() || host == "[]") return std::nullopt;
  std::string port_text;
  if (!port.empty()) {
    if (port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
    int value = 0;
    for (const char c : port) value = value * 10 + (c - '0');
    if (value < 1 || value > 65535) return std::nullopt;
    if (value != (https ? 443 : 80)) port_text = std::to_string(value);
  }
  std::string_view no_fragment = tail.substr(0, tail.find('#'));
  const size_t question = no_fragment.find('?');
  const std::string_view path = no_fragment.substr(0, question);
  const std::string_view query = question == std::string_view::npos ? std::string_view() : no_fragment.substr(question);
  std::string out = https ? "https://" : "http://";
  for (const char c : host) out.push_back(Lower(c));
  if (!port_text.empty()) out += ":" + port_text;
  out += path.empty() ? std::string_view("/") : path;
  out += query;
  return out;
}

std::string IconPageKey(const Crypto& crypto, std::string_view profile_id, std::string_view url) {
  const std::optional<std::string> canonical = CanonicalIconUrl(url);
  if (!canonical || !ProfileIdOk(profile_id)) return std::string();
  const std::string text = std::string(profile_id) + "\n" + *canonical;
  try {
    return Hex(crypto.Sha256(ToBytes(text))).substr(0, kHexChars);
  } catch (...) {
    return std::string();  // the crypto provider failed: no key
  }
}

std::string IconImageKey(const Crypto& crypto, const Bytes& png) {
  try {
    return Hex(crypto.Sha256(png)).substr(0, kHexChars);
  } catch (...) {
    return std::string();
  }
}

std::optional<IconKey> ParseIconKey(std::string_view key) {
  IconKey out;
  if (key.compare(0, kImagePrefix.size(), kImagePrefix) == 0 && IsHex(key.substr(kImagePrefix.size()), kHexChars)) {
    out.image = true;
    out.id = std::string(key.substr(kImagePrefix.size()));
    return out;
  }
  if (key.compare(0, kPagePrefix.size(), kPagePrefix) == 0 && IsHex(key.substr(kPagePrefix.size()), kHexChars)) {
    out.id = std::string(key.substr(kPagePrefix.size()));
    return out;
  }
  return std::nullopt;
}

std::string IconPngProblem(const Bytes& png) {
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  if (png.size() < 33 || !std::equal(kSignature, kSignature + 8, png.begin())) return "NOT_PNG";
  auto be32 = [&](size_t at) { return (static_cast<uint32_t>(png[at]) << 24) | (static_cast<uint32_t>(png[at + 1]) << 16) | (static_cast<uint32_t>(png[at + 2]) << 8) | png[at + 3]; };
  if (be32(8) != 13 || png[12] != 'I' || png[13] != 'H' || png[14] != 'D' || png[15] != 'R') return "NOT_PNG";
  if (be32(16) != static_cast<uint32_t>(kIconPixels) || be32(20) != static_cast<uint32_t>(kIconPixels)) return "WRONG_SIZE";
  return std::string();
}

std::optional<Json> IconImageValue(const Bytes& png) {
  if (png.size() > kMaxIconPngBytes || !IconPngProblem(png).empty()) return std::nullopt;
  Json value = Json::MakeObject();
  value.Set("v", kIconRecordVersion);
  value.Set("size", kIconPixels);
  value.Set("png", Base64(png));
  if (CanonicalJson(value).size() > kMaxIconValueBytes) return std::nullopt;
  return value;
}

Json IconPageValue(const std::string& img) {
  Json value = Json::MakeObject();
  value.Set("v", kIconRecordVersion);
  value.Set("img", img);
  return value;
}

// ---- Reading ----

IconRecords IconRecordsFrom(const Crypto& crypto, const Json& records) {
  IconRecords out;
  if (!records.is_object()) return out;
  for (const Json::Member& member : records.members()) {
    const std::optional<IconKey> key = ParseIconKey(member.first);
    if (!key) continue;
    if (key->image) {
      IconImageRecord record = ReadImage(crypto, key->id, member.second);
      out.payload_bytes += record.png_bytes;
      out.images[key->id] = std::move(record);
    } else {
      out.pages[key->id] = ReadPage(key->id, member.second);
    }
  }
  return out;
}

const IconImageRecord* IconFor(const IconRecords& records, const std::vector<std::string>& keys, std::string* img) {
  for (const std::string& key : keys) {
    const auto page = records.pages.find(key);
    if (page == records.pages.end() || page->second.kind != IconPageRecord::Kind::kLive) continue;
    const auto image = records.images.find(page->second.img);
    if (image == records.images.end() || image->second.kind != IconImageRecord::Kind::kLive) continue;
    if (img) *img = page->second.img;
    return &image->second;
  }
  return nullptr;
}

std::set<std::string> HeldIconPages(const Crypto& crypto, const State& state) {
  std::set<std::string> held;
  for (const auto& [id, node] : state.nodes) {
    if (node.type != "pin" || !node.content) continue;
    const std::string url = Str(*node.content, "url");
    if (url.empty()) continue;
    std::string profile;
    std::string at = node.parent;
    for (int depth = 0; depth < 32 && profile.empty(); ++depth) {
      if (at.compare(0, 4, "fav:") == 0) {
        const auto owner = state.nodes.find(at.substr(4));
        if (owner != state.nodes.end() && owner->second.type == "profile" && owner->second.parent == "root") profile = owner->first;
        break;
      }
      const auto up = state.nodes.find(at);  // "root", "trash", "today:<id>" and "archive:<id>" are not nodes: the page is not kept
      if (up == state.nodes.end()) break;
      if (up->second.type == "profile") {
        if (up->second.parent == "root") profile = up->first;
        break;
      }
      if (up->second.type != "space" && up->second.type != "folder" && up->second.type != "split") break;
      at = up->second.parent;
    }
    if (profile.empty()) continue;
    const std::string page = IconPageKey(crypto, profile, url);
    if (!page.empty()) held.insert(page);
  }
  return held;
}

Json IconRecordsAnswer(const Crypto& crypto, const State& confirmed, const std::vector<Replica::Pending>& waiting, bool with_held) {
  State view;  // the icon rows alone, counting for the whole state's size
  view.bytes = confirmed.bytes;
  auto& rows = view.collections["settings"];
  if (const auto settings = confirmed.collections.find("settings"); settings != confirmed.collections.end()) {
    for (const std::string_view prefix : {kImagePrefix, kPagePrefix}) {
      for (auto row = settings->second.lower_bound(std::string(prefix)); row != settings->second.end() && row->first.compare(0, prefix.size(), prefix) == 0; ++row) {
        if (ParseIconKey(row->first)) rows.insert(*row);
      }
    }
  }
  std::set<std::string> queued;
  // The size with the waiting commands, never under what applying them gives: nothing is taken off for what they remove or replace.
  int64_t bytes = confirmed.bytes;
  for (const Replica::Pending& pending : waiting) {
    const Json* ops = pending.command.Get("ops");
    if (!ops || !ops->is_array()) continue;
    Json icon_ops = Json::MakeArray();
    for (const Json& op : ops->items()) {
      const std::string name = Str(op, "op");
      if (name.rfind("collection.", 0) != 0) {
        bytes += static_cast<int64_t>(CanonicalJson(op).size()) + kNodeOpBytes;
        continue;
      }
      const std::string key = Str(op, "key");
      if (const Json* value = op.Get("value"); value && name == "collection.put") bytes += RowBytes(key, *value, static_cast<int64_t>(Str(op, "scope").size()));
      if (Str(op, "collection") != "settings" || !ParseIconKey(key)) continue;
      icon_ops.Push(op);
      queued.insert(key);
    }
    if (icon_ops.items().empty()) continue;
    Json command = pending.command;
    command.Set("ops", std::move(icon_ops));
    ApplyContext context;
    context.base_seq = pending.base_seq;
    context.track = false;
    ApplyCommand(&view, command, context);
  }
  Json records = Json::MakeObject();
  for (const auto& [key, row] : view.collections["settings"]) {
    if (ParseIconKey(key)) records.Set(key, row.value);
  }
  Json keys = Json::MakeArray();
  for (const std::string& key : queued) keys.Push(key);
  Json answer = Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("records", std::move(records));
  answer.Set("queued", std::move(keys));
  answer.Set("stateBytes", bytes);
  answer.Set("stateBudget", kStateBudget);
  if (with_held) {
    Json held = Json::MakeArray();
    for (const std::string& page : HeldIconPages(crypto, confirmed)) held.Push(page);
    answer.Set("held", std::move(held));
    answer.Set("whole", true);
  }
  return answer;
}

bool ReadIconRecords(const crescent_crypto* table, const std::string& answer, IconAnswer* out) {
  *out = IconAnswer();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json parsed = ParseJson(answer, options);
    const Json* ok = parsed.Get("ok");
    const Json* records = parsed.Get("records");
    const Json* queued = parsed.Get("queued");
    const Json* bytes = parsed.Get("stateBytes");
    const Json* budget = parsed.Get("stateBudget");
    if (!ok || !ok->is_bool() || !ok->as_bool() || !records || !records->is_object() || !queued || !queued->is_array() || !bytes || !bytes->is_int() || !budget || !budget->is_int()) {
      return false;
    }
    const Crypto crypto(table);
    IconAnswer result;
    result.records = IconRecordsFrom(crypto, *records);
    for (const Json& key : queued->items()) {
      const std::optional<IconKey> parsed_key = key.is_string() ? ParseIconKey(key.as_string()) : std::nullopt;
      if (!parsed_key) continue;
      result.records.queued.insert(key.as_string());
    }
    result.records.state_bytes = bytes->as_int();
    result.records.state_budget = budget->as_int();
    if (const Json* held = parsed.Get("held")) {
      const Json* whole = parsed.Get("whole");
      if (!held->is_array() || !whole || !whole->is_bool()) return false;
      result.has_held = whole->as_bool();
      for (const Json& page : held->items()) {
        if (page.is_string() && IsHex(page.as_string(), kHexChars)) result.held.insert(page.as_string());
      }
    }
    *out = std::move(result);
    return true;
  } catch (...) {
    *out = IconAnswer();
    return false;
  }
}

// ---- What a joined computer may send ----

bool IconOpsAllowed(const Crypto& crypto, const Json& ops) {
  if (!ops.is_array() || ops.items().empty()) return false;
  for (const Json& op : ops.items()) {
    if (!op.is_object() || op.members().size() != 5) return false;
    if (Str(op, "op") != "collection.put" || Str(op, "collection") != "settings" || Str(op, "scope") != "all") return false;
    const Json* value = op.Get("value");
    const std::optional<IconKey> key = ParseIconKey(Str(op, "key"));
    if (!key || !value) return false;
    if (key->image) {
      if (ReadImage(crypto, key->id, *value).kind != IconImageRecord::Kind::kLive) return false;
    } else if (ReadPage(key->id, *value).kind != IconPageRecord::Kind::kLive) {
      return false;
    }
  }
  return true;
}

// ---- Writing ----

// The plans' bodies; the public ones below catch whatever the crypto provider or the allocator throws, for hosts that cannot unwind.
IconPublishPlan PlanIconPublishUnchecked(const Crypto& crypto, const IconPublishInput& input);
IconCleanupPlan PlanIconCleanupUnchecked(const IconCleanupInput& input);

namespace {

// Commands of puts or deletes made op by op, each within the op and byte limits.
class Batches {
 public:
  explicit Batches(size_t max_commands) : max_commands_(max_commands) {}
  // Starts a new command when `size` more bytes (or `count` more ops) would pass a limit. False when that would be past the number of commands this plan may make.
  bool Fits(size_t count, size_t size) const {
    if (current_.items().empty()) return commands_.size() < max_commands_ && Overhead() + size <= kMaxIconCommandBytes;
    if (current_.items().size() + count <= kMaxIconCommandOps && bytes_ + size <= kMaxIconCommandBytes) return true;
    return commands_.size() + 1 < max_commands_ && Overhead() + size <= kMaxIconCommandBytes;
  }
  void Add(const std::vector<Json>& ops) {
    size_t size = 0;
    for (const Json& op : ops) size += CanonicalJson(op).size() + 1;
    if (!current_.items().empty() && (current_.items().size() + ops.size() > kMaxIconCommandOps || bytes_ + size > kMaxIconCommandBytes)) Close();
    if (current_.items().empty()) {
      current_ = Json::MakeArray();
      bytes_ = Overhead();
    }
    for (const Json& op : ops) current_.Push(op);
    bytes_ += size;
  }
  std::vector<Json> Finish() {
    Close();
    return std::move(commands_);
  }
  size_t count() const { return commands_.size() + (current_.items().empty() ? 0 : 1); }

 private:
  static size_t Overhead() {
    Json empty = Command(Json::MakeArray());
    return CanonicalJson(empty).size();
  }
  void Close() {
    if (current_.items().empty()) return;
    commands_.push_back(Command(std::move(current_)));
    current_ = Json::MakeArray();
    bytes_ = 0;
  }
  size_t max_commands_;
  std::vector<Json> commands_;
  Json current_ = Json::MakeArray();
  size_t bytes_ = 0;
};

}  // namespace

IconPublishPlan PlanIconPublish(const Crypto& crypto, const IconPublishInput& input) {
  try {
    return PlanIconPublishUnchecked(crypto, input);
  } catch (...) {
    return IconPublishPlan();  // a failure gives no commands
  }
}

IconPublishPlan PlanIconPublishUnchecked(const Crypto& crypto, const IconPublishInput& input) {
  IconPublishPlan plan;
  const IconRecords& records = input.records;
  Batches batches(std::max<size_t>(input.max_commands, 1));
  size_t pages = records.pages.size(), images = records.images.size();
  int64_t payload = records.payload_bytes;
  int64_t state = records.state_bytes;
  std::set<std::string> written_pages, written_images;
  for (size_t index = 0; index < input.pages.size(); ++index) {
    const IconSource& source = input.pages[index];
    if (source.keys.empty() || !std::all_of(source.keys.begin(), source.keys.end(), [](const std::string& key) { return IsHex(key, kHexChars); })) {
      plan.skipped.push_back({source.keys.empty() ? std::string() : source.keys.front(), "NO_KEY"});
      continue;
    }
    const std::string& page = source.keys.front();
    if (source.png.empty() || written_pages.count(page)) continue;
    // Is it written already? A healthy mapping under any of its keys (a live one to a live image), or anything a waiting command writes, or a later format, is left as it is.
    bool healthy = false, waiting = false, newer = false;
    for (const std::string& key : source.keys) {
      if (records.queued.count(IconPageRecordKey(key))) waiting = true;
      const auto found = records.pages.find(key);
      if (found == records.pages.end()) continue;
      if (found->second.kind == IconPageRecord::Kind::kUnknownVersion) newer = true;
      if (found->second.kind != IconPageRecord::Kind::kLive) continue;
      const auto image = records.images.find(found->second.img);
      if (image == records.images.end()) continue;
      if (image->second.kind == IconImageRecord::Kind::kLive || image->second.kind == IconImageRecord::Kind::kUnknownVersion) healthy = true;
    }
    if (healthy) continue;
    if (waiting) {
      plan.skipped.push_back({page, "WAITING"});
      continue;
    }
    if (newer) {
      plan.skipped.push_back({page, "NEWER"});
      continue;
    }
    if (!IconPngProblem(source.png).empty()) {
      plan.skipped.push_back({page, "NOT_ICON"});
      continue;
    }
    const std::optional<Json> value = IconImageValue(source.png);
    if (!value) {
      plan.skipped.push_back({page, "TOO_LARGE"});
      continue;
    }
    const std::string img = IconImageKey(crypto, source.png);
    // The picture: written unless the vault (or an earlier page of this plan, or a waiting command) has it.
    bool put_image = !written_images.count(img) && !records.queued.count(IconImageRecordKey(img));
    int64_t image_growth = 0;
    bool new_image_row = false;
    if (const auto image = records.images.find(img); image != records.images.end()) {
      if (image->second.kind == IconImageRecord::Kind::kUnknownVersion) {
        plan.skipped.push_back({page, "NEWER"});
        continue;
      }
      if (image->second.kind == IconImageRecord::Kind::kLive) put_image = false;
    }
    if (put_image) {
      const auto row = records.images.find(img);
      new_image_row = row == records.images.end();
      const int64_t size = RowBytes(IconImageRecordKey(img), *value, kScopeBytes);
      image_growth = std::max<int64_t>(size - (new_image_row ? 0 : row->second.row_bytes), 0);
      if (new_image_row && images + 1 > kMaxIconImageRecords) {
        plan.skipped.push_back({page, "IMAGES_FULL"});
        continue;
      }
      const int64_t old_payload = new_image_row ? 0 : row->second.png_bytes;
      if (payload - old_payload + static_cast<int64_t>(source.png.size()) > static_cast<int64_t>(kMaxIconPayloadBytes)) {
        plan.skipped.push_back({page, "PAYLOAD_FULL"});
        continue;
      }
    }
    const Json mapping = IconPageValue(img);
    const auto existing = records.pages.find(page);
    const bool new_page_row = existing == records.pages.end();
    const int64_t page_growth = std::max<int64_t>(RowBytes(IconPageRecordKey(page), mapping, kScopeBytes) - (new_page_row ? 0 : existing->second.row_bytes), 0);
    if (new_page_row && pages + 1 > kMaxIconPageRecords) {
      plan.skipped.push_back({page, "PAGES_FULL"});
      continue;
    }
    if (state + image_growth + page_growth > records.state_budget - kIconStateHeadroomBytes) {
      plan.skipped.push_back({page, "VAULT_FULL"});
      continue;
    }
    std::vector<Json> ops;
    if (put_image) ops.push_back(PutOp(IconImageRecordKey(img), *value));
    ops.push_back(PutOp(IconPageRecordKey(page), mapping));
    size_t size = 0;
    for (const Json& op : ops) size += CanonicalJson(op).size() + 1;
    if (!batches.Fits(ops.size(), size)) {
      plan.more = true;
      break;
    }
    batches.Add(ops);
    written_pages.insert(page);
    ++plan.pages;
    state += image_growth + page_growth;
    if (put_image) {
      written_images.insert(img);
      if (new_image_row) ++images;
      const auto row = records.images.find(img);
      payload += static_cast<int64_t>(source.png.size()) - (new_image_row ? 0 : row->second.png_bytes);
    }
    if (new_page_row) ++pages;
  }
  plan.commands = batches.Finish();
  return plan;
}

// ---- Clean-up ----

IconCleanupPlan PlanIconCleanup(const IconCleanupInput& input) {
  try {
    return PlanIconCleanupUnchecked(input);
  } catch (...) {
    IconCleanupPlan plan;  // a failure deletes nothing and forgets nothing
    plan.unreferenced_since = input.unreferenced_since;
    return plan;
  }
}

IconCleanupPlan PlanIconCleanupUnchecked(const IconCleanupInput& input) {
  IconCleanupPlan plan;
  if (!input.whole) {
    plan.unreferenced_since = input.unreferenced_since;
    return plan;
  }
  const IconRecords& records = input.records;
  std::map<std::string, int64_t> next;
  auto remember = [&](const std::string& key) {
    const auto before = input.unreferenced_since.find(key);
    const int64_t since = before == input.unreferenced_since.end() || before->second > input.now_ms ? input.now_ms : before->second;
    next[key] = since;
    return input.now_ms - since >= kIconGraceMillis;
  };
  // A record a waiting command of this computer's touches is left alone and its memory is kept as it was.
  auto carry = [&](const std::string& key) {
    if (const auto before = input.unreferenced_since.find(key); before != input.unreferenced_since.end()) next[key] = before->second;
  };
  const bool due = input.last_run_ms == 0 || input.now_ms - input.last_run_ms >= kIconCleanupEveryMillis;
  std::vector<std::string> doomed;
  std::set<std::string> deleting_pages;
  bool later_page_format = false;
  for (const auto& [page, record] : records.pages) {
    const std::string key = IconPageRecordKey(page);
    if (record.kind == IconPageRecord::Kind::kUnknownVersion) {
      later_page_format = true;
      continue;
    }
    if (records.queued.count(key)) {
      carry(key);
      continue;
    }
    if (input.held.count(page)) continue;
    if (remember(key) && due) {
      doomed.push_back(key);
      deleting_pages.insert(page);
    }
  }
  std::set<std::string> kept_names, deleting_names;
  for (const auto& [page, record] : records.pages) {
    if (record.kind != IconPageRecord::Kind::kLive) continue;
    (deleting_pages.count(page) ? deleting_names : kept_names).insert(record.img);
  }
  for (const auto& [img, record] : records.images) {
    const std::string key = IconImageRecordKey(img);
    if (record.kind == IconImageRecord::Kind::kUnknownVersion) continue;
    if (records.queued.count(key)) {
      carry(key);
      continue;
    }
    if (later_page_format || kept_names.count(img)) continue;
    // Named only by pages deleted now: they have waited their time.
    const bool ready = deleting_names.count(img) ? (next[key] = input.now_ms, true) : remember(key);
    if (ready && due) doomed.push_back(key);
  }
  for (const std::string& key : doomed) next.erase(key);
  plan.unreferenced_since = std::move(next);
  // Deletes, in as many commands as the limits need.
  Batches batches(static_cast<size_t>(-1));
  for (const std::string& key : doomed) batches.Add({DeleteOp(key)});
  plan.commands = batches.Finish();
  plan.deleted = doomed.size();
  return plan;
}

}  // namespace crescent::sync
