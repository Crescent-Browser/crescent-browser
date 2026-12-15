// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/store.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "native/core/sync/bytes.h"

namespace crescent::sync {

Store::Store(const crescent_store* table) : t_(table) {
  if (!t_ || t_->struct_size < sizeof(crescent_store)) throw ProtocolError("STORAGE", "the store table is shorter than this core expects (older host?)");
  if (!t_->begin || !t_->commit || !t_->rollback || !t_->put || !t_->get || !t_->del || !t_->scan) throw ProtocolError("STORAGE", "the store table is incomplete");
}
void Store::Begin() const { if (t_->begin(t_->user) != 0) throw ProtocolError("STORAGE", "begin"); }
void Store::Commit() const { if (t_->commit(t_->user) != 0) throw ProtocolError("STORAGE", "commit"); }
void Store::Rollback() const noexcept { t_->rollback(t_->user); }
void Store::Put(const char* space, const std::string& key, const std::string& value) const {
  if (t_->put(t_->user, space, reinterpret_cast<const uint8_t*>(key.data()), key.size(), reinterpret_cast<const uint8_t*>(value.data()), value.size()) != 0) throw ProtocolError("STORAGE", "put");
}
std::optional<std::string> Store::Get(const char* space, const std::string& key) const {
  crescent_buffer out{nullptr, 0};
  if (t_->get(t_->user, space, reinterpret_cast<const uint8_t*>(key.data()), key.size(), &out) != 0) throw ProtocolError("STORAGE", "get");
  if (!out.data) return std::nullopt;
  std::string value(reinterpret_cast<const char*>(out.data), out.size);
  std::free(out.data);
  return value;
}
void Store::Del(const char* space, const std::string& key) const {
  if (t_->del(t_->user, space, reinterpret_cast<const uint8_t*>(key.data()), key.size()) != 0) throw ProtocolError("STORAGE", "del");
}
std::vector<std::pair<std::string, std::string>> Store::Scan(const char* space, const std::string& prefix) const {
  std::vector<std::pair<std::string, std::string>> out;
  auto collect = [](void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) -> int {
    static_cast<std::vector<std::pair<std::string, std::string>>*>(ctx)->emplace_back(std::string(reinterpret_cast<const char*>(key), key_len), std::string(reinterpret_cast<const char*>(value), value_len));
    return 0;
  };
  if (t_->scan(t_->user, space, reinterpret_cast<const uint8_t*>(prefix.data()), prefix.size(), collect, &out) != 0) throw ProtocolError("STORAGE", "scan");
  return out;
}
std::optional<Json> Store::GetJson(const char* space, const std::string& key) const {
  const std::optional<std::string> text = Get(space, key);
  if (!text) return std::nullopt;
  ParseOptions options;
  options.strict_keys = false;
  options.max_depth = 128;
  return ParseJson(*text, options);
}

std::string NumberKey(int64_t n) {
  char buffer[17];
  std::snprintf(buffer, sizeof buffer, "%016llx", static_cast<unsigned long long>(n));
  return buffer;
}

// ---- MemoryStore ----
struct MemoryStoreCallbacks {
  static MemoryStore* Self(void* user) { return static_cast<MemoryStore*>(user); }
  static bool Spend(MemoryStore* s) { if (s->fail_after_ < 0) return true; if (s->fail_after_ == 0) return false; --s->fail_after_; return true; }
  static int Begin(void* user) { MemoryStore* s = Self(user); if (s->in_transaction_) return 1; s->saved_ = s->data_; s->in_transaction_ = true; return 0; }
  static int Commit(void* user) { MemoryStore* s = Self(user); if (!s->in_transaction_ || !Spend(s)) return 1; s->in_transaction_ = false; s->saved_.clear(); return 0; }
  static int Rollback(void* user) { MemoryStore* s = Self(user); if (s->in_transaction_) { s->data_ = s->saved_; s->in_transaction_ = false; s->saved_.clear(); } return 0; }
  static int Put(void* user, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    MemoryStore* s = Self(user);
    if (!s->in_transaction_ || !Spend(s)) return 1;
    s->data_[space][std::string(reinterpret_cast<const char*>(key), key_len)] = std::string(reinterpret_cast<const char*>(value), value_len);
    return 0;
  }
  static int Get(void* user, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out) {
    MemoryStore* s = Self(user);
    out->data = nullptr; out->size = 0;
    auto sp = s->data_.find(space);
    if (sp == s->data_.end()) return 0;
    auto it = sp->second.find(std::string(reinterpret_cast<const char*>(key), key_len));
    if (it == sp->second.end()) return 0;
    out->data = static_cast<uint8_t*>(std::malloc(it->second.size() + 1));
    std::memcpy(out->data, it->second.data(), it->second.size());
    out->data[it->second.size()] = 0;
    out->size = it->second.size();
    return 0;
  }
  static int Del(void* user, const char* space, const uint8_t* key, size_t key_len) {
    MemoryStore* s = Self(user);
    if (!s->in_transaction_ || !Spend(s)) return 1;
    s->data_[space].erase(std::string(reinterpret_cast<const char*>(key), key_len));
    return 0;
  }
  static int Scan(void* user, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx) {
    MemoryStore* s = Self(user);
    auto sp = s->data_.find(space);
    if (sp == s->data_.end()) return 0;
    const std::string p(reinterpret_cast<const char*>(prefix), prefix_len);
    for (auto it = sp->second.lower_bound(p); it != sp->second.end() && it->first.compare(0, p.size(), p) == 0; ++it) {
      if (fn(ctx, reinterpret_cast<const uint8_t*>(it->first.data()), it->first.size(), reinterpret_cast<const uint8_t*>(it->second.data()), it->second.size()) != 0) return 1;
    }
    return 0;
  }
};

MemoryStore::MemoryStore() {
  table_ = {};
  table_.struct_size = sizeof(table_);
  table_.user = this;
  table_.begin = MemoryStoreCallbacks::Begin;
  table_.commit = MemoryStoreCallbacks::Commit;
  table_.rollback = MemoryStoreCallbacks::Rollback;
  table_.put = MemoryStoreCallbacks::Put;
  table_.get = MemoryStoreCallbacks::Get;
  table_.del = MemoryStoreCallbacks::Del;
  table_.scan = MemoryStoreCallbacks::Scan;
}
size_t MemoryStore::Count(const std::string& space) const { auto it = data_.find(space); return it == data_.end() ? 0 : it->second.size(); }
Json MemoryStore::Dump() const {
  Json out = Json::MakeObject();
  for (const auto& sp : data_) {
    Json entries = Json::MakeObject();
    // keys are arbitrary bytes: hex them so the dump is canonical text
    for (const auto& kv : sp.second) entries.Set(Hex(ToBytes(kv.first)), Json(kv.second));
    out.Set(sp.first, std::move(entries));
  }
  return out;
}
void MemoryStore::Load(const Json& dump) {
  data_.clear();
  for (const auto& sp : dump.members()) for (const auto& kv : sp.second.members()) data_[sp.first][ToString(DecodeHex(kv.first))] = kv.second.as_string();
}

}  // namespace crescent::sync
