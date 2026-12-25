// Copyright 2026 Crescent Authors. MIT License.
// The memory of a provider's answers: see provider_cache.h.
#include "native/core/config/provider_cache.h"

#include <algorithm>
#include <utility>

#include "native/core/config/templates.h"

namespace crescent::config {

namespace {

// Fresh: not asked for before it was put, and put less than its lifetime ago. The difference is taken as unsigned, which is exact for now >= put whatever their signs,
// so a time near either end of int64 cannot wrap.
bool Fresh(int64_t put_ms, int64_t lifetime_ms, int64_t now_ms) {
  if (now_ms < put_ms) return false;  // a clock that went backwards makes an answer stale
  return static_cast<uint64_t>(now_ms) - static_cast<uint64_t>(put_ms) < static_cast<uint64_t>(lifetime_ms);
}

// One canonical text: a one-letter tag for the kind of value, the value, and ";". A text has its length first, so no value can look like the end of another.
class Writer {
 public:
  void Text(std::string_view text) { out_ += "s" + std::to_string(text.size()) + ":" + std::string(text) + ";"; }
  void Number(int64_t number) { out_ += "i" + std::to_string(number) + ";"; }
  void Flag(bool flag) { out_ += flag ? "t;" : "f;"; }
  void List(const std::vector<std::string>& texts) {
    Number(static_cast<int64_t>(texts.size()));
    for (const std::string& text : texts) Text(text);
  }
  const std::string& str() const { return out_; }

 private:
  std::string out_;
};

void WriteOpen(const OpenSpec& open, Writer* w) {
  const auto& [url, path, in, in_set, space, uses_query, uses_page, uses_title, local_only, inert, inert_code, status] = open;
  w->Text(url);
  w->Text(path);
  w->Number(static_cast<int64_t>(in));
  w->Flag(in_set);
  w->Text(space);
  w->Flag(uses_query);
  w->Flag(uses_page);
  w->Flag(uses_title);
  w->Flag(local_only);
  w->Flag(inert);
  w->Text(inert_code);
  w->Text(status);
}

void WriteStep(const CommandStep& step, Writer* w) {
  const auto& [kind, optional, command, open, argv, wait, wait_ms, mode, local_only, inert, inert_code, status] = step;
  w->Number(static_cast<int64_t>(kind));
  w->Flag(optional);
  w->Text(command);
  WriteOpen(open, w);
  w->List(argv);
  w->Flag(wait);
  w->Number(wait_ms);
  w->Text(mode);
  w->Flag(local_only);
  w->Flag(inert);
  w->Text(inert_code);
  w->Text(status);
}

void WriteProvider(const ProviderSpec& provider, Writer* w) {
  const auto& [argv, min_chars, timeout_ms, cache_seconds, max_rows, action] = provider;
  w->List(argv);
  w->Number(min_chars);
  w->Number(timeout_ms);
  w->Number(cache_seconds);
  w->Number(max_rows);
  w->Number(static_cast<int64_t>(action));
}

}  // namespace

std::string ProviderCacheContent(const CommandEntry& entry) {
  // Every field is named, so one added to CommandEntry stops this from compiling until it is written here.
  const auto& [number, shipped, local, id, title, url, aliases, sites, uses_query, uses_page, kind, open, steps, argv, provider, timeout_s, notify, uses_title, local_only, inert,
               inert_code, status, secrets] = entry;
  (void)number;   // where the entry sits in its file does not change what it does
  (void)shipped;
  (void)id;       // the cache keys by the id itself
  Writer w;
  w.Flag(local);  // which file declares its programs: whether one may start is asked of that file
  w.Text(title);
  w.Text(url);
  w.List(aliases);
  w.List(sites);
  w.Flag(uses_query);
  w.Flag(uses_page);
  w.Number(static_cast<int64_t>(kind));
  WriteOpen(open, &w);
  w.Number(static_cast<int64_t>(steps.size()));
  for (const CommandStep& step : steps) WriteStep(step, &w);
  w.List(argv);
  WriteProvider(provider, &w);
  w.Number(timeout_s);
  w.Number(static_cast<int64_t>(notify));
  w.Flag(uses_title);
  w.Flag(local_only);
  w.Flag(inert);
  w.Text(inert_code);
  w.Text(status);
  w.List(secrets);
  return w.str();
}

void ProviderCache::Put(std::string_view entry_id, std::string_view content, std::string_view query, std::vector<ProviderRow> rows, int cache_seconds, int64_t now_ms) {
  if (cache_seconds <= 0 || query.size() > kMaxTemplateArgBytes) return;
  // What goes: this answer's old self, anything kept for this provider under another content, and anything stale.
  std::erase_if(items_, [&](const Item& item) {
    if (!Fresh(item.put_ms, item.lifetime_ms, now_ms)) return true;
    return item.id == entry_id && (item.content != content || item.query == query);
  });
  // At most kMaxCachedQueriesPerProvider for this provider: the oldest make room.
  size_t kept = Size(entry_id);
  for (auto it = items_.begin(); it != items_.end() && kept >= kMaxCachedQueriesPerProvider;) {
    if (it->id == entry_id) {
      it = items_.erase(it);
      --kept;
    } else {
      ++it;
    }
  }
  Item item;
  item.id = std::string(entry_id);
  item.content = std::string(content);
  item.query = std::string(query);
  item.rows = std::move(rows);
  item.put_ms = now_ms;
  item.lifetime_ms = static_cast<int64_t>(cache_seconds) * 1000;  // no end time is made, so none can overflow
  items_.push_back(std::move(item));
}

std::optional<std::vector<ProviderRow>> ProviderCache::Get(std::string_view entry_id, std::string_view content, std::string_view query, int64_t now_ms) {
  for (auto it = items_.begin(); it != items_.end(); ++it) {
    if (it->id != entry_id || it->content != content || it->query != query) continue;
    if (!Fresh(it->put_ms, it->lifetime_ms, now_ms)) {
      items_.erase(it);
      return std::nullopt;
    }
    return it->rows;
  }
  return std::nullopt;
}

void ProviderCache::Clear() { items_.clear(); }

size_t ProviderCache::Size(std::string_view entry_id) const {
  return static_cast<size_t>(std::count_if(items_.begin(), items_.end(), [&](const Item& item) { return item.id == entry_id; }));
}

}  // namespace crescent::config
