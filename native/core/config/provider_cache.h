// Copyright 2026 Crescent Authors. MIT License.
// The memory of a command-bar provider's answers (docs/plans/v0.2/files-and-rules.md, item b, "Caching"). A row list is remembered for `cache_seconds`, by the entry's
// id, the entry's content and the exact query: the same text typed again inside that time gets the same rows and starts no program. At most 32 queries are kept for
// each provider; a new one past that takes the place of the oldest. A change of commands.jsonc clears everything (Clear). Nothing is written to disk.
//
// The cache takes the time as an argument, in milliseconds on any steady clock, as HookDebouncer does: it never reads a clock, so a test sets it. It is not thread
// safe; the browser uses it on one thread.
//
// What is kept:
//   - `cache_seconds` 0 keeps nothing.
//   - A query of more than 4,096 bytes (kMaxTemplateArgBytes) is not kept. The cache does not refuse the query: whether such a query can be run is the runner's rule on
//     the filled argument. Only its answer is not remembered.
//   - A run that failed is not an answer: the caller does not Put it, so "no answer" is not remembered.
//   - An answer for an entry whose content changed replaces the old ones: Put forgets what was kept for that id under another content, and Get under another content
//     finds nothing.
//   - A time that goes backwards (now earlier than when the answer was put) makes the answer stale: it is forgotten.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/provider_rows.h"

namespace crescent::config {

inline constexpr size_t kMaxCachedQueriesPerProvider = 32;

// Everything of an entry that can change a run or its rows, as one text: the whole stored entry (its title, address, aliases, sites, open, steps and program, every field of
// the provider's own object, the timeout, the notice, and what was found about it) and which file declares it (`local`: the same words in the other file are another entry, whose
// program is held to that file's owner check), written in one canonical form with each text prefixed by its length. Not its id, which
// the cache keys by itself, and not its place in the file (`number`, `shipped`): moving an entry in the file changes nothing it does.
//
// It reads every field of CommandEntry and of the structs inside it through a structured binding, so a field added to one of them does not compile until it is written
// here as well (provider_cache.cc). An edit of any field gives another content, so the answers of the old entry are never given for the new one.
std::string ProviderCacheContent(const CommandEntry& entry);

class ProviderCache {
 public:
  // Remembers `rows` for the entry `entry_id` with the content `content`, for the exact `query`, for `cache_seconds` from `now_ms`. Does nothing when `cache_seconds` is
  // 0 or less, or the query is over 4,096 bytes.
  void Put(std::string_view entry_id, std::string_view content, std::string_view query, std::vector<ProviderRow> rows, int cache_seconds, int64_t now_ms);

  // The rows put for exactly this id, content and query, if they are still fresh at `now_ms`. A stale answer is forgotten.
  std::optional<std::vector<ProviderRow>> Get(std::string_view entry_id, std::string_view content, std::string_view query, int64_t now_ms);

  // Forgets everything (commands.jsonc changed).
  void Clear();

  // How many answers are kept for one provider, and in all. Stale answers still count until a Put or a Get forgets them.
  size_t Size(std::string_view entry_id) const;
  size_t Size() const { return items_.size(); }

 private:
  struct Item {
    std::string id;
    std::string content;
    std::string query;
    std::vector<ProviderRow> rows;
    int64_t put_ms = 0;
    int64_t lifetime_ms = 0;  // how long it is kept; it is up when now - put_ms >= lifetime_ms, which is compared with no overflow
  };
  // Oldest first.
  std::deque<Item> items_;
};

}  // namespace crescent::config
