// Copyright 2026 Crescent Authors. MIT License.
// The core's view of the host's transactional key-value store (the C table in crescent_sync.h), plus an in-memory store for tests and tools.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

// Wraps a crescent_store. Failures throw ProtocolError("STORAGE"). Keys and values are byte strings; the core only writes text.
class Store {
 public:
  explicit Store(const crescent_store* table);
  void Begin() const;
  void Commit() const;
  void Rollback() const noexcept;
  void Put(const char* space, const std::string& key, const std::string& value) const;
  std::optional<std::string> Get(const char* space, const std::string& key) const;
  void Del(const char* space, const std::string& key) const;
  // All entries whose key starts with `prefix`, ascending by key.
  std::vector<std::pair<std::string, std::string>> Scan(const char* space, const std::string& prefix = std::string()) const;

  // JSON helpers (canonical text).
  void PutJson(const char* space, const std::string& key, const Json& value) const { Put(space, key, CanonicalJson(value)); }
  std::optional<Json> GetJson(const char* space, const std::string& key) const;

 private:
  const crescent_store* t_;
};

// Keys that sort numerically: 16 hex digits.
std::string NumberKey(int64_t n);

// A crescent_store in memory, with real begin/commit/rollback (a rollback restores the state at begin). For tests, the fake phone and tools.
class MemoryStore {
 public:
  MemoryStore();
  const crescent_store* table() const { return &table_; }
  size_t Count(const std::string& space) const;
  // Fails (returns non-zero from put/del/commit) when set: for tests of what happens when the host's storage fails.
  void FailAfter(int operations) { fail_after_ = operations; }
  // Serialize / load everything (for a file-backed tool).
  Json Dump() const;
  void Load(const Json& dump);

 private:
  using Space = std::map<std::string, std::string>;
  crescent_store table_;
  std::map<std::string, Space> data_, saved_;
  bool in_transaction_ = false;
  int fail_after_ = -1;
  friend struct MemoryStoreCallbacks;
};

}  // namespace crescent::sync
