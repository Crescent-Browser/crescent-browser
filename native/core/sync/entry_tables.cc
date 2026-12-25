// Copyright 2026 Crescent Authors. MIT License.
// rules.toml and menus.toml for entry sync (see entry_tables.h).
#include "native/core/sync/entry_tables.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

#include "native/core/config/canonical_json.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/mod_panel_ids.h"
#include "native/core/config/program_check.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/secret_scan.h"

namespace crescent::sync {

namespace {

constexpr char kRule[] = "rule";
constexpr char kMenu[] = "menu";
constexpr size_t kMaxDepth = 16;  // of a value: a rule has two levels, a menu node one

// The fields in the order the manual has them: a new table is written so, and not by the alphabet.
constexpr std::string_view kFieldOrder[] = {"command", "site",  "contains",      "title",       "tagged", "profile", "space", "folder",
                                            "pin_to",  "peek",  "archive_after", "keep_loaded", "tag",    "hidden",  "aliases", "order"};

std::optional<config::Value> ValueOf(const Json& json, size_t depth = 0) {
  if (depth > kMaxDepth) return std::nullopt;
  if (json.is_bool()) return config::Value::MakeBool(json.as_bool());
  if (json.is_int()) return config::Value::MakeInteger(json.as_int());
  if (json.is_string()) return config::Value::MakeString(json.as_string());
  if (json.is_array()) {
    config::Value list = config::Value::MakeArray();
    for (const Json& item : json.items()) {
      std::optional<config::Value> value = ValueOf(item, depth + 1);
      if (!value) return std::nullopt;
      list.Append(std::move(*value));
    }
    return list;
  }
  if (!json.is_object()) return std::nullopt;
  std::vector<const Json::Member*> members;
  for (const Json::Member& member : json.members()) members.push_back(&member);
  const auto place = [](const Json::Member* member) { return std::find(std::begin(kFieldOrder), std::end(kFieldOrder), member->first) - std::begin(kFieldOrder); };
  std::stable_sort(members.begin(), members.end(), [&place](const Json::Member* a, const Json::Member* b) { return place(a) < place(b); });
  config::Value table = config::Value::MakeTable();
  for (const Json::Member* member : members) {
    std::optional<config::Value> value = ValueOf(member->second, depth + 1);
    if (!value) return std::nullopt;
    table.Set(member->first, std::move(*value));
  }
  return table;
}

// The table a record or a step holds; none for anything else.
std::optional<config::Value> TableOf(const std::string& canonical) {
  try {
    std::optional<config::Value> value = ValueOf(ParseJson(canonical));
    if (value && value->IsTable()) return value;
  } catch (const ProtocolError&) {
  }
  return std::nullopt;
}

bool HoldsSecret(const config::Value& value) {
  if (value.IsString()) return !config::LooksLikeSecret(value.string_value()).empty();
  if (!value.IsTable() && !value.IsArray()) return false;
  for (size_t i = 0; i < value.size(); ++i) {
    if (HoldsSecret(value.item(i))) return true;
  }
  return false;
}

config::Value Wrapped(const std::vector<std::string>& path, config::Value inside) {
  for (auto key = path.rbegin(); key != path.rend(); ++key) {
    config::Value table = config::Value::MakeTable();
    table.Set(*key, std::move(inside));
    inside = std::move(table);
  }
  return inside;
}

std::optional<std::string> Edited(config::EditResult edited) {
  if (edited.status != config::EditStatus::kOk || edited.rewrote_table) return std::nullopt;
  return std::move(edited.text);
}

// The tables under `name`, or none when that is something else than a table: then nothing can be said of the file's entries. (`*there` is false when nothing has the name.)
const config::Value* TablesOf(const config::Value& root, const char* name, bool* there) {
  const config::Value* const tables = root.IsTable() ? root.Find(name) : nullptr;
  *there = tables != nullptr;
  return tables && tables->IsTable() ? tables : nullptr;
}

// ---- Rules ----

class RulesAdapter : public EntryAdapter {
 public:
  explicit RulesAdapter(config::PatternNormalizer normalizer) : normalizer_(std::move(normalizer)) {}
  ~RulesAdapter() override = default;

  std::string FileName() const override { return config::kRulesFileName; }
  bool Owns(const EntryKey& key) const override { return key.kind == EntryKind::kRule && config::IsEntryId(key.id); }

  std::optional<EntryListing> List(const std::string& text) const override {
    const config::ParseResult parsed = config::Parse(text);
    if (!parsed.ok) return std::nullopt;
    EntryListing listing;
    for (size_t i = 0; i < parsed.value.size(); ++i) listing.warnings += parsed.value.key(i) != kRule;
    bool there = false;
    const config::Value* const tables = TablesOf(parsed.value, kRule, &there);
    if (!tables) return there ? std::nullopt : std::optional<EntryListing>(std::move(listing));
    std::set<std::string> used;
    for (const config::Rule& rule : config::ResolveRules(parsed.value, normalizer_).rules) used.insert(rule.id);
    for (size_t i = 0; i < tables->size(); ++i) {
      const std::string& id = tables->key(i);
      const config::Value& table = tables->item(i);
      if (!config::IsEntryId(id)) {
        ++listing.warnings;
        continue;
      }
      EntryHere here;
      if (table.IsTable()) here.value = config::CanonicalJson(table).value_or(std::string());
      if (here.value.empty()) {
        here.problem = kEntryHasMistake;
      } else if (used.count(id) == 0) {
        here.problem = AloneOk(id, table) ? kEntryTooMany : kEntryHasMistake;  // the reader stops at its limit
      } else if (HoldsSecret(table)) {
        here.problem = kEntryHoldsSecret;
      }
      listing.warnings += used.count(id) == 0;
      listing.here[FormatEntryKey({EntryKind::kRule, id})] = std::move(here);
    }
    return listing;
  }

  bool Takes(const EntryKey& key, const std::string& value) const override {
    const std::optional<config::Value> table = Owns(key) ? TableOf(value) : std::nullopt;
    return table && AloneOk(key.id, *table);
  }

  std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const override {
    if (!Owns(key)) return std::nullopt;
    const config::Path path = {kRule, key.id};
    if (!value) return Edited(config::RemoveTable(text, path, config::TablesInside::kFields));
    const std::optional<config::Value> table = TableOf(*value);
    if (!table) return std::nullopt;
    return Edited(config::SetTable(text, path, *table, config::TablesInside::kFields));
  }

 private:
  // One rule judged on its own: the reader uses it, and none of its actions starts a program (program_check.h; today none can).
  bool AloneOk(const std::string& id, const config::Value& table) const {
    const config::RulesResolved alone = config::ResolveRules(Wrapped({kRule, id}, table), normalizer_);
    return alone.rules.size() == 1 && !config::MayStartProgram(config::CheckRule(alone.rules.front()));
  }

  const config::PatternNormalizer normalizer_;
};

// ---- Menus ----

std::vector<std::string> PartsOf(const std::string& id) {
  std::vector<std::string> parts;
  for (size_t from = 0;;) {
    const size_t dot = id.find('.', from);
    parts.push_back(id.substr(from, dot == std::string::npos ? std::string::npos : dot - from));
    if (dot == std::string::npos) return parts;
    from = dot + 1;
  }
}

bool IsField(std::string_view key) { return key == "command" || key == "title" || key == "hidden" || key == "aliases" || key == "order"; }

// The nodes of [menu], by id: the fields of each, without the tables in it. A table with nothing in it says nothing and is no node: it can be all that is left above an entry that was taken out. None for something that has a node's place and is no table.
using MenuFields = std::map<std::string, std::optional<config::Value>>;
void CollectNodes(const config::Value& table, const std::string& above, MenuFields* nodes) {
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string id = above.empty() ? table.key(i) : above + "." + table.key(i);
    const config::Value& item = table.item(i);
    // (A key with a dot is not the path it looks like: the reader refuses it.)
    if (table.key(i).find('.') != std::string::npos || !config::IsMenuId(id)) continue;
    if (!item.IsTable()) {
      if (above.empty() || !IsField(table.key(i))) nodes->emplace(id, std::nullopt);
      continue;
    }
    config::Value fields = config::Value::MakeTable();
    for (size_t j = 0; j < item.size(); ++j) {
      if (!item.item(j).IsTable()) fields.Set(item.key(j), item.item(j));
    }
    if (fields.size() > 0) (*nodes)[id] = std::move(fields);
    CollectNodes(item, id, nodes);
  }
}

// A table, and at most such tables in it.
bool Nothing(const config::Value& table) {
  if (!table.IsTable()) return false;
  for (size_t i = 0; i < table.size(); ++i) {
    if (!Nothing(table.item(i))) return false;
  }
  return true;
}
// The reader's word about a table with nothing in it, which is no node here.
bool OfNothing(const config::MenuDiagnostic& problem, const config::Value& tables) {
  const config::Value* at = &tables;
  for (const std::string& part : problem.path) at = at && at->IsTable() ? at->Find(part) : nullptr;
  return !problem.path.empty() && at && Nothing(*at);
}

class MenusAdapter : public EntryAdapter {
 public:
  explicit MenusAdapter(EntryCommands commands) : commands_(std::move(commands)) {}
  ~MenusAdapter() override = default;

  std::string FileName() const override { return config::kMenusFileName; }
  bool Owns(const EntryKey& key) const override { return key.kind == EntryKind::kMenu && config::IsMenuId(key.id); }

  std::optional<EntryListing> List(const std::string& text) const override {
    const config::ParseResult parsed = config::Parse(text);
    if (!parsed.ok) return std::nullopt;
    EntryListing listing;
    bool there = false;
    const config::Value* const tables = TablesOf(parsed.value, kMenu, &there);
    if (there && !tables) return std::nullopt;
    const config::MenusResolved resolved = config::ResolveMenus(parsed.value, commands_.ids.runs, commands_.ids.waits);
    // What is left out. That a row is not shown because its command is hidden, or waits, is no fault of an entry.
    bool past_limit = false;
    for (const config::MenuDiagnostic& problem : resolved.diagnostics) {
      if (tables && OfNothing(problem, *tables)) continue;
      listing.warnings += problem.kind != config::MenuDiagnosticKind::kNote && problem.kind != config::MenuDiagnosticKind::kHidden;
      past_limit = past_limit || problem.kind == config::MenuDiagnosticKind::kLimit;
    }
    if (!tables) return listing;
    std::map<std::string, const config::MenuNode*> used;
    for (const config::MenuNode& node : resolved.nodes) used[node.id] = &node;
    MenuFields nodes;
    CollectNodes(*tables, std::string(), &nodes);
    for (const auto& [id, fields] : nodes) {
      EntryHere here;
      if (fields) here.value = config::CanonicalJson(*fields).value_or(std::string());
      const auto node = used.find(id);
      if (here.value.empty()) {
        here.problem = kEntryHasMistake;
      } else if (config::IsModPanelCommandId(id)) {
        here.problem = kEntryNamesProgram;  // the code of a mod, whether or not it is on here
      } else if (node != used.end()) {
        if (config::MayStartProgram(config::CheckMenuNode(*node->second, commands_.entries))) here.problem = kEntryNamesProgram;
      } else if (!AloneOk(id, *fields, commands_.ids)) {
        here.problem = AloneOk(id, *fields, AnyCommand(id, *fields)) ? kEntryUnknownCommand : kEntryHasMistake;
      } else {
        here.problem = past_limit ? kEntryTooMany : kEntryNoGroup;
      }
      if (here.problem.empty() && HoldsSecret(*fields)) here.problem = kEntryHoldsSecret;
      listing.here[FormatEntryKey({EntryKind::kMenu, id})] = std::move(here);
    }
    return listing;
  }

  // Whatever is in commands.jsonc: a command that is missing or runs a program here holds the change, and can be mended.
  bool Takes(const EntryKey& key, const std::string& value) const override {
    const std::optional<config::Value> table = Owns(key) ? TableOf(value) : std::nullopt;
    if (!table || table->size() == 0) return false;
    for (size_t i = 0; i < table->size(); ++i) {
      if (table->item(i).IsTable()) return false;  // a node of its own
    }
    return AloneOk(key.id, *table, AnyCommand(key.id, *table));
  }

  std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const override {
    if (!Owns(key)) return std::nullopt;
    config::Path path = {kMenu};
    for (std::string& part : PartsOf(key.id)) path.push_back(std::move(part));
    if (!value) return Edited(config::RemoveTable(text, path, config::TablesInside::kEntries));
    const std::optional<config::Value> table = TableOf(*value);
    if (!table) return std::nullopt;
    return Edited(config::SetTable(text, path, *table, config::TablesInside::kEntries));
  }

 private:
  // The commands of a computer that has whatever this node names. An id of commands.jsonc begins with `user` or `crescent`; under any other first part of Crescent's own a name that is no
  // command is a mistake, or a command of a later version.
  static config::CommandKeyIds AnyCommand(const std::string& id, const config::Value& fields) {
    config::CommandKeyIds ids;
    if (id.starts_with("user.") || id.starts_with("crescent.") || config::IsModPanelCommandId(id)) ids.runs.push_back(id);
    if (const config::Value* command = fields.Find("command"); command && command->IsString()) ids.runs.push_back(command->string_value());
    return ids;
  }

  // One node judged on its own, with every group above it in order.
  static bool AloneOk(const std::string& id, const config::Value& fields, const config::CommandKeyIds& ids) {
    std::vector<std::string> path = PartsOf(id);
    const bool reserved = config::IsReservedMenuName(path.front());
    config::Value inside = fields;
    for (auto part = path.rbegin(); part != path.rend(); ++part) {
      config::Value table = config::Value::MakeTable();
      if (!reserved && part + 1 != path.rend()) table.Set("title", config::Value::MakeString("Group"));
      table.Set(*part, std::move(inside));
      inside = std::move(table);
    }
    const config::MenusResolved alone = config::ResolveMenus(Wrapped({kMenu}, std::move(inside)), ids.runs, ids.waits);
    return std::none_of(alone.diagnostics.begin(), alone.diagnostics.end(), [](const config::MenuDiagnostic& problem) { return problem.kind == config::MenuDiagnosticKind::kNode; });
  }

  const EntryCommands commands_;
};

}  // namespace

EntryCommands::EntryCommands() = default;
EntryCommands::EntryCommands(const EntryCommands&) = default;
EntryCommands::EntryCommands(EntryCommands&&) noexcept = default;
EntryCommands& EntryCommands::operator=(const EntryCommands&) = default;
EntryCommands& EntryCommands::operator=(EntryCommands&&) noexcept = default;
EntryCommands::~EntryCommands() = default;

std::unique_ptr<EntryAdapter> MakeRulesAdapter(config::PatternNormalizer normalizer) { return std::make_unique<RulesAdapter>(std::move(normalizer)); }
std::unique_ptr<EntryAdapter> MakeMenusAdapter(EntryCommands commands) { return std::make_unique<MenusAdapter>(std::move(commands)); }

std::set<std::string> ArrivedMenuNodes(const Crypto& crypto, const EntryNotes* notes, const config::Value& shared, const config::Value& local) {
  std::set<std::string> arrived;
  bool there = false;
  const config::Value* const tables = TablesOf(shared, kMenu, &there);
  if (!tables) return arrived;
  MenuFields own, nodes;
  if (const config::Value* const mine = TablesOf(local, kMenu, &there)) CollectNodes(*mine, std::string(), &own);
  CollectNodes(*tables, std::string(), &nodes);
  for (const auto& [id, fields] : nodes) {
    if (!fields) continue;
    const auto mine = own.find(id);
    if (mine != own.end() && mine->second) continue;
    const std::optional<std::string> value = config::CanonicalJson(*fields);
    if (!notes || !value || EntryArrived(*notes, FormatEntryKey({EntryKind::kMenu, id}), EntryVersion(crypto, *value))) arrived.insert(id);
  }
  return arrived;
}

std::string EntryName(const std::string& key, const std::string& value) {
  const std::optional<EntryKey> parsed = ParseEntryKey(key);
  if (!parsed) return config::IdWithoutSecret(key);
  const std::string id = config::IdWithoutSecret(parsed->id);
  if (parsed->kind != EntryKind::kMenu) return id;
  const std::optional<config::Value> fields = TableOf(value);
  const config::Value* const title = fields ? fields->Find("title") : nullptr;
  return title && title->IsString() && !title->string_value().empty() ? "“" + title->string_value() + "” (" + id + ")" : id;
}

}  // namespace crescent::sync
