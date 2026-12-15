// Copyright 2026 Crescent Authors. MIT License.
// One config file as two layers: the shipped default and the user's file (see loader.h).
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace crescent::config {

const char* FileStateName(FileState state) {
  switch (state) {
    case FileState::kOk: return "ok";
    case FileState::kMissing: return "missing";
    case FileState::kError: return "error";
    case FileState::kSymlink: return "symlink";
    case FileState::kUnreadable: return "unreadable";
    case FileState::kTooLarge: return "too_large";
  }
  return "unreadable";
}

bool operator==(const FileStatus& a, const FileStatus& b) {
  return a.name == b.name && a.state == b.state && a.symlink == b.symlink && a.read_only == b.read_only && a.hard_linked == b.hard_linked && a.foreign_owner == b.foreign_owner && a.defaults_error == b.defaults_error &&
         a.warnings == b.warnings && a.more_warnings == b.more_warnings &&
         (a.state != FileState::kError || (a.error.line == b.error.line && a.error.column == b.error.column && a.error.message == b.error.message));
}

ParseResult ParseFile(std::string_view name, std::string_view text) {
  return FormatOfFile(name) == FileFormat::kJsonc ? ParseJsonc(text) : Parse(text);
}

Value MergeFile(std::string_view name, const Value& defaults, const Value& user) {
  return name == kCommandsFileName ? OverlayCommands(defaults, user) : Merge(defaults, user);
}

LayerOutput LoadLayer(const LayerInput& input) {
  LayerOutput out;
  out.status.name = input.name;
  out.status.symlink = input.user.symlink;

  // The shipped default. It is ours, so a failure here is a bad build, not a person's mistake: the file then has no defaults and says so.
  Value defaults;
  if (input.defaults_text.has_value()) {
    ParseResult parsed = ParseFile(input.name, *input.defaults_text);
    if (parsed.ok) {
      defaults = std::move(parsed.value);
    } else {
      out.status.defaults_error = "line " + std::to_string(parsed.error.line) + ": " + parsed.error.message;
    }
  } else if (input.defaults_unreadable) {
    out.status.defaults_error = "cannot be read";
  }

  // Failures keep the last good user layer: a half-saved edit never turns the person's settings off.
  auto keep_last_good = [&]() {
    if (input.last_good_user != nullptr) out.user_layer = *input.last_good_user;
  };
  switch (input.user.kind) {
    case UserRead::Kind::kMissing:
      out.status.state = FileState::kMissing;
      out.status.symlink = false;
      break;
    case UserRead::Kind::kUnreadable:
      out.status.state = FileState::kUnreadable;
      keep_last_good();
      break;
    case UserRead::Kind::kTooLarge:
      out.status.state = FileState::kTooLarge;
      keep_last_good();
      break;
    case UserRead::Kind::kContent: {
      if (input.user.text.size() > kMaxUserFileBytes) {
        out.status.state = FileState::kTooLarge;
        keep_last_good();
        break;
      }
      ParseResult parsed = ParseFile(input.name, input.user.text);
      if (parsed.ok) {
        out.status.state = input.user.symlink ? FileState::kSymlink : FileState::kOk;
        out.user_layer = std::move(parsed.value);
      } else {
        out.status.state = FileState::kError;
        out.status.error = parsed.error;
        keep_last_good();
      }
      break;
    }
  }
  // Both layers go through the id rules, also when the person's file is missing (the shipped file may only use "crescent." ids).
  // local/commands.jsonc is its own file: the same rules, numbered in that file, and a "crescent." id only when the shipped file defines it.
  const bool shared_commands = input.name == kCommandsFileName;
  const bool local_commands = input.name == LocalFileName(kCommandsFileName);
  if (shared_commands || local_commands) {
    const Value user = out.user_layer.has_value() ? *out.user_layer : Value();
    if (shared_commands) {
      CommandsOverlay overlay = OverlayCommandsChecked(defaults, user);
      out.merged = std::move(overlay.merged);
      out.command_origins = std::move(overlay.origins);
      out.shipped_command_ids = std::move(overlay.shipped_ids);
    } else {
      const std::vector<std::string> none;
      const std::vector<std::string>& shipped = input.shipped_command_ids != nullptr ? *input.shipped_command_ids : none;
      CommandsOverlay overlay = CheckLocalCommands(user, shipped);
      out.merged = std::move(overlay.merged);
      out.command_origins = std::move(overlay.origins);
    }
    return out;
  }
  out.merged = out.user_layer.has_value() ? MergeFile(input.name, defaults, *out.user_layer) : defaults;
  return out;
}

namespace {

const std::string* EntryId(const Value& entry) {
  if (!entry.IsTable()) return nullptr;
  const Value* id = entry.Find("id");
  return id != nullptr && id->IsString() ? &id->string_value() : nullptr;
}

bool Listed(const std::vector<std::string>& ids, const std::string& id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

std::vector<std::string> ReplacedIds(const Value& local) {
  std::vector<std::string> replaced;
  for (size_t i = 0; i < local.size(); ++i) {
    if (const std::string* id = EntryId(local.item(i))) replaced.push_back(*id);
  }
  return replaced;
}

// One check for the list and for the origins that stay beside it. An empty id is an id: it replaces a shared entry with that same id.
bool ReplacedEntry(const std::string* id, const std::vector<std::string>& replaced) { return id != nullptr && Listed(replaced, *id); }

Value OverlayById(const Value& shared, const Value& local) {
  const std::vector<std::string> replaced = ReplacedIds(local);
  Value out = Value::MakeArray();
  for (size_t i = 0; i < shared.size(); ++i) {
    if (ReplacedEntry(EntryId(shared.item(i)), replaced)) continue;
    out.Append(shared.item(i));
  }
  for (size_t i = 0; i < local.size(); ++i) out.Append(local.item(i));
  return out;
}

Value OverlayKeyed(const Value& shared, const Value& local) {
  std::vector<std::string> local_keys;
  local_keys.reserve(local.size());
  for (size_t i = 0; i < local.size(); ++i) local_keys.push_back(local.key(i));
  Value out = Value::MakeTable();
  for (size_t i = 0; i < shared.size(); ++i) {
    if (Listed(local_keys, shared.key(i))) continue;
    out.Set(shared.key(i), shared.item(i));
  }
  for (size_t i = 0; i < local.size(); ++i) out.Set(local.key(i), local.item(i));
  return out;
}

// A menu id is the whole path (tab.close), not the first part. A table of only child tables is the path to those children, not a new copy of the node.
// An empty table, or one with a field, is the node itself: its fields replace the shared node's fields, and its children are overlaid on their own. The exception is
// an override (a command, an action or an entry of commands.jsonc): an empty table there changes nothing, as the reader says nothing of it, so it must not replace the
// shared override's fields either (an empty [menu.tab.archive] in the local file leaves the shared `hidden = true` alone).
bool MenuNodeDefined(const Value& table, bool override_id) {
  if (table.size() == 0) return !override_id;
  for (size_t i = 0; i < table.size(); ++i) {
    if (!table.item(i).IsTable()) return true;
  }
  return false;
}

using IdSet = std::set<std::string, std::less<>>;

std::string ChildId(const std::string& id, const std::string& key) { return id.empty() ? key : id + "." + key; }

// `id` is the dotted path of `shared` and `local` under menu ("" for the menu table itself); `overrides` are the ids of commands, actions and entries.
Value OverlayMenu(const Value& shared, const Value& local, const std::string& id, const IdSet& overrides) {
  if (!local.IsTable()) return shared;
  if (!shared.IsTable()) return local;
  const bool defined = MenuNodeDefined(local, overrides.contains(id));
  Value out = Value::MakeTable();
  if (defined) {
    for (size_t i = 0; i < local.size(); ++i) {
      if (!local.item(i).IsTable()) out.Set(local.key(i), local.item(i));
    }
  }
  // A shared child keeps its place when the local file does not replace it. A table that is there only because a deeper local node names it is not a
  // replacement: it keeps the shared place too, and its children are overlaid. A node the local file writes itself (a field, or an empty table) does not.
  for (size_t i = 0; i < shared.size(); ++i) {
    const std::string& key = shared.key(i);
    const Value& child = shared.item(i);
    if (!child.IsTable()) {
      if (!defined) out.Set(key, child);
      continue;
    }
    const std::string child_id = ChildId(id, key);
    const Value* local_child = local.Find(key);
    if (local_child != nullptr && local_child->IsTable() && MenuNodeDefined(*local_child, overrides.contains(child_id))) continue;
    if (local_child != nullptr && local_child->IsTable()) out.Set(key, OverlayMenu(child, *local_child, child_id, overrides));
    else out.Set(key, child);
  }
  // Explicit replacements and nodes only the local file has, in the local file's order. A replaced node's children are overlaid, not dropped.
  for (size_t i = 0; i < local.size(); ++i) {
    if (!local.item(i).IsTable()) continue;
    const std::string& key = local.key(i);
    const std::string child_id = ChildId(id, key);
    const Value* shared_child = shared.Find(key);
    if (shared_child != nullptr && shared_child->IsTable()) {
      if (!MenuNodeDefined(local.item(i), overrides.contains(child_id))) continue;
      out.Set(key, OverlayMenu(*shared_child, local.item(i), child_id, overrides));
      continue;
    }
    // A table of the local file with the name of a plain key of the shared node cannot sit beside it, and a plain key is a field: the shared field stays (a node the
    // local file defines replaces the shared fields, so there is no field left to clash with). CombineMenuFiles says so.
    if (shared_child != nullptr && !defined) continue;
    out.Set(key, local.item(i));
  }
  return out;
}

}  // namespace

bool IsMenuNodeDefined(const Value& table, bool override_id) { return MenuNodeDefined(table, override_id); }

std::string_view OverlayKindKey(std::string_view name) {
  if (name == kCommandsFileName) return "commands";
  if (name == "menus.toml") return "menu";
  if (name == "live-folders.toml") return "live";
  if (name == "rules.toml") return "rule";
  if (name == "downloads.toml") return "download";
  if (name == "layout.toml") return "widget";
  return {};
}

OverlayResult OverlayEntries(const Value& shared, const Value& local, std::string_view kind_key, std::span<const std::string> override_ids) {
  OverlayResult result;
  result.merged = shared;
  if (!shared.IsTable() || !local.IsTable() || kind_key.empty()) return result;
  const Value* local_kind = local.Find(kind_key);
  if (local_kind == nullptr) return result;
  const Value* shared_kind = shared.Find(kind_key);
  // Commands are a list. Every other kind is a table. The other shape used to replace the shared value with an empty one.
  if (kind_key == "commands") {
    if (!local_kind->IsArray()) {
      result.problem = "\"commands\" must be a list: [ { ... }, { ... } ]";
      return result;
    }
    const Value empty = Value::MakeArray();
    const Value& base = shared_kind != nullptr && shared_kind->IsArray() ? *shared_kind : empty;
    result.merged.Set(std::string(kind_key), OverlayById(base, *local_kind));
    return result;
  }
  if (!local_kind->IsTable()) {
    result.problem = std::string(kind_key) + " must be a table";
    return result;
  }
  const Value empty = Value::MakeTable();
  const Value& base = shared_kind != nullptr && shared_kind->IsTable() ? *shared_kind : empty;
  if (kind_key == "menu") {
    const IdSet overrides(override_ids.begin(), override_ids.end());
    result.merged.Set(std::string(kind_key), OverlayMenu(base, *local_kind, std::string(), overrides));
  } else {
    result.merged.Set(std::string(kind_key), OverlayKeyed(base, *local_kind));
  }
  return result;
}

CommandLayers OverlayCommandLayers(const Value& shared, const std::vector<CommandOrigin>& shared_origins, const Value& local,
                                   const std::vector<CommandOrigin>& local_origins) {
  CommandLayers result;
  OverlayResult over = OverlayEntries(shared, local, "commands");
  result.merged = std::move(over.merged);
  result.problem = std::move(over.problem);
  const Value* shared_list = shared.IsTable() ? shared.Find("commands") : nullptr;
  const Value* local_list = local.IsTable() ? local.Find("commands") : nullptr;
  const bool shared_list_ok = shared_list != nullptr && shared_list->IsArray() && shared_origins.size() == shared_list->size();
  const bool local_list_ok = local_list != nullptr && local_list->IsArray() && local_origins.size() == local_list->size();
  if (!local_list_ok) {
    if (shared_list_ok) result.origins = shared_origins;
    result.local_at = result.origins.size();
    return result;
  }
  if (!shared_list_ok) {
    result.origins = local_origins;
    result.local_at = 0;
    return result;
  }
  const std::vector<std::string> replaced = ReplacedIds(*local_list);
  for (size_t i = 0; i < shared_list->size(); ++i) {
    if (ReplacedEntry(EntryId(shared_list->item(i)), replaced)) continue;
    result.origins.push_back(shared_origins[i]);
  }
  result.local_at = result.origins.size();
  for (const CommandOrigin& origin : local_origins) result.origins.push_back(origin);
  return result;
}

namespace {

// Where a problem goes among the others of one file: the problems of the file itself first, then the entries in the order they were written (the shipped file's
// entries before the person's).
std::pair<int, size_t> PlaceOf(const CommandDiagnostic& diagnostic) {
  return {diagnostic.at == std::string::npos ? 0 : diagnostic.shipped ? 1 : 2, diagnostic.number};
}

// What makes two problems the same problem: the file or the entry they are about (the shipped file or the person's, and the place in it), what kind of problem it is
// and the key it names. Never the sentence: a long key is cut in a sentence, so two different keys can read alike, and one problem can be worded twice. The key is
// optional because a key written as "" is a key (an unknown-key problem), and a problem that names no key at all (a "commands" that is not a list) is not that one.
using SameProblem = std::tuple<bool, bool, size_t, CommandDiagnosticKind, std::optional<std::string>>;

SameProblem IdentityOf(const CommandDiagnostic& diagnostic) {
  return SameProblem{diagnostic.at == std::string::npos, diagnostic.shipped, diagnostic.number, diagnostic.kind, diagnostic.key};
}

// The lines a file says: in order, none twice, the first kMaxCommandsWarnings of them, and the count of the rest.
CommandFileWarnings Said(std::vector<CommandDiagnostic> problems) {
  std::stable_sort(problems.begin(), problems.end(), [](const CommandDiagnostic& a, const CommandDiagnostic& b) { return PlaceOf(a) < PlaceOf(b); });
  CommandFileWarnings said;
  std::set<SameProblem> seen;
  for (const CommandDiagnostic& problem : problems) {
    if (!seen.insert(IdentityOf(problem)).second) continue;
    if (said.warnings.size() < kMaxCommandsWarnings) said.warnings.push_back(problem.text);
    else ++said.more_warnings;
  }
  return said;
}

}  // namespace

CombinedCommands CombineCommandFiles(const Value& shared, const std::vector<CommandOrigin>& shared_origins, const Value& local,
                                     const std::vector<CommandOrigin>& local_origins, const SiteNormalizer& normalizer, const CommandContext* context) {
  CombinedCommands combined;
  const CommandLayers layers = OverlayCommandLayers(shared, shared_origins, local, local_origins);
  const Value* list = layers.merged.IsTable() ? layers.merged.Find("commands") : nullptr;
  const bool placed = list != nullptr && list->IsArray() && layers.origins.size() == list->size();
  combined.resolved = ResolveCommands(layers.merged, normalizer, placed ? &layers.origins : nullptr, context);
  const CommandsResolved shared_alone = ResolveCommands(shared, normalizer, &shared_origins, context);
  const CommandsResolved local_alone = ResolveCommands(local, normalizer, &local_origins, context);

  std::vector<CommandDiagnostic> shared_problems;
  std::vector<CommandDiagnostic> local_problems;
  if (!placed) {
    // The effective list cannot be told entry by entry (a list that is not one), so each file says what it says alone.
    shared_problems = shared_alone.diagnostics;
    local_problems = local_alone.diagnostics;
  } else {
    // The entries of the shared file that are in the effective list. The others were replaced by an entry of the local file with the same id.
    std::set<std::pair<bool, size_t>> in_effect;
    for (size_t i = 0; i < layers.local_at; ++i) in_effect.emplace(layers.origins[i].layer == CommandLayer::kShipped, layers.origins[i].number);
    for (const CommandDiagnostic& problem : shared_alone.diagnostics) {
      if (problem.kind == CommandDiagnosticKind::kFile) shared_problems.push_back(problem);
      else if (problem.kind == CommandDiagnosticKind::kEntry && !in_effect.contains({problem.shipped, problem.number})) shared_problems.push_back(problem);
    }
    // Every entry of the local file is in the effective list, but the list's limit may leave it out, and nothing is said about an entry the limit leaves out. What is
    // wrong with an entry on its own is the file's to say whatever the limit is, so it is said here, and said once (the same problem is the same, however it was found).
    for (const CommandDiagnostic& problem : local_alone.diagnostics) {
      if (problem.kind == CommandDiagnosticKind::kFile || problem.kind == CommandDiagnosticKind::kEntry) local_problems.push_back(problem);
    }
    // Everything said about an entry of the effective list is said once, by the effective list, and goes to the file that holds the entry.
    for (const CommandDiagnostic& problem : combined.resolved.diagnostics) {
      if (problem.kind == CommandDiagnosticKind::kFile || problem.at == std::string::npos) continue;
      (problem.at >= layers.local_at ? local_problems : shared_problems).push_back(problem);
    }
  }
  if (!layers.problem.empty()) local_problems.push_back(CommandDiagnostic{CommandDiagnosticKind::kFile, std::string::npos, 0, false, layers.problem, std::nullopt});
  combined.shared = Said(std::move(shared_problems));
  combined.local = Said(std::move(local_problems));
  return combined;
}

}  // namespace crescent::config
