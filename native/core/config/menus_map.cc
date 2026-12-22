// Copyright 2026 Crescent Authors. MIT License.
// menus.toml: see menus_map.h.
#include "native/core/config/menus_map.h"

#include <algorithm>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/links_map.h"  // FoldName
#include "native/core/config/loader.h"     // OverlayEntries, IsMenuNodeDefined
#include "native/core/config/mod_panel_ids.h"

namespace crescent::config {

const char* MenuNodeKindName(MenuNodeKind kind) {
  switch (kind) {
    case MenuNodeKind::kOverride: return "override";
    case MenuNodeKind::kRow: return "row";
    case MenuNodeKind::kGroup: return "group";
  }
  return "group";
}

const MenuNode* MenusResolved::Find(std::string_view id) const {
  for (const MenuNode& node : nodes) {
    if (node.id == id) return &node;
  }
  return nullptr;
}

std::vector<const MenuNode*> MenusResolved::Children(std::string_view parent) const {
  std::vector<const MenuNode*> found;
  for (const MenuNode& node : nodes) {
    if (node.kind != MenuNodeKind::kOverride && node.parent == parent) found.push_back(&node);
  }
  return found;
}

const MenuNode* MenusResolved::OverrideOf(std::string_view command) const {
  for (const MenuNode& node : nodes) {
    if (node.kind == MenuNodeKind::kOverride && node.command == command) return &node;
  }
  return nullptr;
}

bool IsReservedMenuName(std::string_view name) {
  if (name == "user" || name == "crescent") return true;
  for (const CommandInfo& command : Commands()) {
    if (command.id.substr(0, command.id.find('.')) == name) return true;
  }
  return false;
}

namespace {

bool IsPartChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

bool IsAsciiSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string_view TrimAscii(std::string_view text) {
  while (!text.empty() && IsAsciiSpace(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsAsciiSpace(text.back())) text.remove_suffix(1);
  return text;
}

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// A key as a warning writes it: as it is when TOML would accept it bare (and it is short), else quoted and cut.
std::string KeyLabel(std::string_view key) {
  bool bare = !key.empty() && key.size() <= 40;
  if (bare) {
    for (const char c : key) bare = bare && (IsPartChar(c) || (c >= 'A' && c <= 'Z') || c == '-');
  }
  return bare ? std::string(key) : Quoted(key);
}

// The tables below `table`, at any depth. A table is a child whatever its name; arrays of tables are not nodes.
size_t CountTables(const Value& table) {
  size_t count = 0;
  std::vector<const Value*> stack;
  for (size_t i = 0; i < table.size(); ++i) {
    if (table.item(i).IsTable()) {
      ++count;
      stack.push_back(&table.item(i));
    }
  }
  while (!stack.empty()) {
    const Value* current = stack.back();
    stack.pop_back();
    for (size_t i = 0; i < current->size(); ++i) {
      const Value& item = current->item(i);
      if (!item.IsTable()) continue;
      ++count;
      stack.push_back(&item);
    }
  }
  return count;
}

// Whether the table has a plain key: a field of its own.
bool HasPlainKey(const Value& table) {
  for (size_t i = 0; i < table.size(); ++i) {
    if (!table.item(i).IsTable()) return true;
  }
  return false;
}

// A table of only tables: the path to children, not a node of its own.
bool IsPathOnly(const Value& table) { return table.size() > 0 && !HasPlainKey(table); }

// A table's plain key of this name (a table of that name is a child, not this field), or null.
const Value* PlainKey(const Value& table, std::string_view key) {
  const Value* found = table.Find(key);
  return found != nullptr && !found->IsTable() ? found : nullptr;
}

const char* AllowedFields(MenuNodeKind kind) {
  switch (kind) {
    case MenuNodeKind::kOverride: return "title, hidden and aliases";
    case MenuNodeKind::kRow: return "command, title, hidden, aliases and order";
    case MenuNodeKind::kGroup: return "title, hidden, aliases and order";
  }
  return "";
}

bool FieldAllowed(MenuNodeKind kind, std::string_view key) {
  if (key == "title" || key == "hidden" || key == "aliases") return true;
  if (key == "command") return kind == MenuNodeKind::kRow;
  if (key == "order") return kind != MenuNodeKind::kOverride;
  return false;
}

struct Fields {
  bool has_title = false;
  std::string title;
  bool hidden = false;
  std::vector<std::string> aliases;
  int64_t order = 0;
  std::string command;
};

// The aliases as commands.jsonc reads them. Returns the problem, or empty.
std::string ReadAliases(const Value& value, std::vector<std::string>* aliases) {
  if (!value.IsArray()) return "aliases must be a list of words in quotes, such as [\"w\"]";
  if (value.size() > kMaxMenuAliases) {
    return "has " + std::to_string(value.size()) + " aliases; at most " + std::to_string(kMaxMenuAliases) + " are allowed";
  }
  for (size_t i = 0; i < value.size(); ++i) {
    const Value& alias = value.item(i);
    if (!alias.IsString()) return "aliases must be words in quotes";
    const std::string_view word = TrimAscii(alias.string_value());
    if (word.empty()) return "an alias is empty";
    if (word.size() > kMaxCommandAliasBytes) return "an alias is longer than " + std::to_string(kMaxCommandAliasBytes) + " bytes";
    if (!IsOneWord(word)) return "alias " + Quoted(word) + " must be one word, with no spaces";
    if (word.front() == '@') {
      return "alias " + Quoted(word) + " can't start with @: the command bar keeps those for its own scopes (@spaces, @actions, @tabs, ...); write it without the @";
    }
    std::string folded = FoldName(word);
    if (std::find(aliases->begin(), aliases->end(), folded) == aliases->end()) aliases->push_back(std::move(folded));
  }
  return std::string();
}

// The title as commands.jsonc reads one. Returns the problem, or empty.
std::string ReadTitle(const Value& value, std::string* title) {
  if (!value.IsString()) return "title must be text in quotes";
  const std::string_view trimmed = TrimTitleText(value.string_value());
  if (trimmed.empty()) return "title is empty";
  if (trimmed.size() > kMaxMenuTitleBytes) return "title is longer than " + std::to_string(kMaxMenuTitleBytes) + " bytes";
  if (HasControlCharacter(trimmed)) return "title has a line break or another control character";
  *title = std::string(trimmed);
  return std::string();
}

// The fields of one node, in the order they are written; the first problem is the node's one warning. Children (its tables) are not looked at here. `kind` says which fields the node may have.
std::string ReadFields(const Value& table, MenuNodeKind kind, Fields* fields) {
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    const Value& value = table.item(i);
    if (value.IsTable()) continue;  // a child, whatever its name
    if (!FieldAllowed(kind, key)) return "unknown key " + Quoted(key) + "; " + (kind == MenuNodeKind::kOverride ? "an " : "a ") + MenuNodeKindName(kind) + " has " + AllowedFields(kind);
    if (key == "title") {
      if (std::string problem = ReadTitle(value, &fields->title); !problem.empty()) return problem;
      fields->has_title = true;
    } else if (key == "hidden") {
      if (!value.IsBool()) return "hidden must be true or false";
      fields->hidden = value.bool_value();
    } else if (key == "aliases") {
      if (std::string problem = ReadAliases(value, &fields->aliases); !problem.empty()) return problem;
    } else if (key == "order") {
      if (!value.IsInteger()) return "order must be a whole number";
      fields->order = value.integer_value();
    } else if (key == "command") {
      if (!value.IsString()) return "command must be text in quotes";
      if (TrimAscii(value.string_value()).empty()) return "command is empty";
      fields->command = value.string_value();
    }
  }
  return std::string();
}

using NameSet = std::set<std::string, std::less<>>;

// One node and what is under it, before the order is applied.
struct Built {
  MenuNode node;
  size_t position = 0;  // among its siblings, as the file has them
  std::vector<Built> children;
};

class Reader {
 public:
  Reader(std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids, MenusResolved* out)
      : runs_(entry_ids.begin(), entry_ids.end()), waits_(inert_entry_ids.begin(), inert_entry_ids.end()), out_(out) {
    const auto known = runs_.find(kModPanelsKnown);
    mods_known_ = known != runs_.end();
    if (mods_known_) runs_.erase(known);
    for (const CommandInfo& command : Commands()) reserved_.emplace(command.id.substr(0, command.id.find('.')));
    reserved_.emplace("user");
    reserved_.emplace("crescent");
  }

  void ReadFile(const Value& root) {
    Read(root);
    // The warnings are the first kMaxMenusWarnings problems; the rest are counted.
    for (size_t i = 0; i < out_->diagnostics.size(); ++i) {
      if (i < kMaxMenusWarnings) out_->warnings.push_back(out_->diagnostics[i].text);
      else ++out_->more_warnings;
    }
  }

  // Where the children being read are: the keys that lead to their parent, the parent's id, how many levels deep that is, and what the parent is.
  struct Where {
    std::vector<std::string> path;
    std::string id;
    size_t depth = 0;
  };

  // One table judged on its own, whatever is above it: what is wrong with the node itself (its name, its fields, its title, its command, a first part that is reserved:
  // kNode) and a row that has tables under it (kUnder). `above` is where the table is (the keys that lead to its parent, as written, and the parent's id; the caller keeps
  // it for the whole walk, so no table copies what is above it), `key` is the table's own key. What is under the node is not judged here (each table under it is judged by its
  // own call), and a node does not count against the limit of nodes. CombineMenuFiles asks this of every node the local file writes, so a node that the effective menu
  // never reads (it sits under a row, or under a group that is refused) is still checked.
  std::vector<MenuDiagnostic> CheckNode(const Where& above, const std::string& key, const Value& table) {
    out_->diagnostics.clear();
    out_->nodes.clear();
    tree_.clear();
    overrides_.clear();
    kept_ = 0;
    stop_ = false;
    std::vector<Built> siblings;
    ReadNode(key, table, above, 0, &siblings);
    // What was found at this table is at the level the table is at; what is under it is longer (the table is read down to the levels a menu has, no further).
    std::vector<MenuDiagnostic> own;
    for (MenuDiagnostic& problem : out_->diagnostics) {
      if (problem.path.size() == above.path.size() + 1 && (problem.kind == MenuDiagnosticKind::kNode || problem.kind == MenuDiagnosticKind::kUnder)) own.push_back(std::move(problem));
    }
    out_->diagnostics.clear();
    out_->nodes.clear();
    return own;
  }

 private:
  void Read(const Value& root) {
    if (!root.IsTable()) return;
    for (size_t i = 0; i < root.size(); ++i) {
      if (root.key(i) != "menu") Warn({}, "unknown key " + Quoted(root.key(i)) + "; menus.toml has [menu...] tables only", MenuDiagnosticKind::kFile, root.key(i), /*under_menu=*/false);
    }
    const Value* menu = root.Find("menu");
    if (menu == nullptr) return;
    if (!menu->IsTable()) {
      Warn({}, "menu must be a table", MenuDiagnosticKind::kFile, std::nullopt, /*under_menu=*/false);
      return;
    }
    // A plain key straight under [menu] is no node's field: there is no node there.
    for (size_t i = 0; i < menu->size(); ++i) {
      if (!menu->item(i).IsTable()) Warn({}, "unknown key " + Quoted(menu->key(i)) + "; write [menu.<id>] tables, such as [menu.work]", MenuDiagnosticKind::kFile, menu->key(i));
    }
    ReadChildren(*menu, Where{}, &tree_);
    Flatten(&tree_);
    WarnOfHiddenRows();
    for (MenuNode& node : overrides_) out_->nodes.push_back(std::move(node));
  }

  // A row that names a command an override hides is not shown anywhere in the bar (hidden wins over every place the command is listed), so it says so.
  void WarnOfHiddenRows() {
    NameSet hidden;
    for (const MenuNode& node : overrides_) {
      if (node.hidden) hidden.insert(node.command);
    }
    if (hidden.empty()) return;
    for (const MenuNode& node : out_->nodes) {
      if (node.kind != MenuNodeKind::kRow || node.hidden || !hidden.contains(node.command)) continue;
      std::vector<std::string> path;
      for (size_t from = 0;;) {
        const size_t dot = node.id.find('.', from);
        path.push_back(node.id.substr(from, dot == std::string::npos ? std::string::npos : dot - from));
        if (dot == std::string::npos) break;
        from = dot + 1;
      }
      Warn(std::move(path), "names " + ShownText(node.command) + ", which is hidden; the row is not shown", MenuDiagnosticKind::kHidden);
    }
  }

  void Warn(std::vector<std::string> path, const std::string& text, MenuDiagnosticKind kind = MenuDiagnosticKind::kNode, std::optional<std::string> key = std::nullopt,
            bool under_menu = true) {
    MenuDiagnostic diagnostic;
    std::string label = under_menu ? "menu" : "";
    for (const std::string& part : path) label += "." + KeyLabel(part);
    diagnostic.kind = kind;
    if (kind == MenuDiagnosticKind::kFile && under_menu) diagnostic.table = "menu";
    diagnostic.text = label.empty() ? text : label + ": " + text;
    diagnostic.path = std::move(path);
    diagnostic.key = std::move(key);
    out_->diagnostics.push_back(std::move(diagnostic));
  }

  // The node is wrong: one warning, and what is under it is left out too (counted, so the person knows).
  void Refuse(const Where& where, const std::string& key, const Value& table, const std::string& text) {
    std::vector<std::string> path = where.path;
    path.push_back(key);
    const size_t under = CountTables(table);
    Warn(std::move(path), under == 0 ? text : text + "; the " + std::to_string(under) + (under == 1 ? " table" : " tables") + " under it " + (under == 1 ? "is" : "are") + " left out too");
  }

  void ReadChildren(const Value& table, const Where& where, std::vector<Built>* siblings) {
    for (size_t i = 0; i < table.size() && !stop_; ++i) {
      const Value& child = table.item(i);
      if (!child.IsTable()) continue;  // a field of the parent, read by the parent
      ReadNode(table.key(i), child, where, i, siblings);
    }
  }

  void ReadNode(const std::string& key, const Value& table, const Where& where, size_t position, std::vector<Built>* siblings) {
    const size_t depth = where.depth + 1;
    // The id is made when it is shown or used, not first: under a very long id (a parent that is refused) every table would copy it only to find it too long.
    const auto id_of = [&where, &key] { return where.id.empty() ? key : where.id + "." + key; };
    const size_t id_size = where.id.empty() ? key.size() : where.id.size() + 1 + key.size();
    // The name.
    if (key.find('.') != std::string::npos) return Refuse(where, key, table, "write [menu." + ShownText(id_of()) + "] without quotes");
    if (key.empty() || !std::all_of(key.begin(), key.end(), IsPartChar)) {
      return Refuse(where, key, table, Quoted(key) + " is not an id; use lowercase letters, digits and _ (a-z, 0-9, _), as in [menu.work]");
    }
    if (depth > kMaxMenuLevels) return Refuse(where, key, table, "is more than " + std::to_string(kMaxMenuLevels) + " levels deep");
    if (id_size > kMaxMenuIdBytes) return Refuse(where, key, table, "id is longer than " + std::to_string(kMaxMenuIdBytes) + " bytes");
    const std::string id = id_of();

    const CommandInfo* command = FindCommand(id);
    const bool runs = Runs(id);
    const bool waits = waits_.contains(id);
    if (command != nullptr || runs || waits) {
      ReadOverride(key, table, where, id, depth, command, waits);
      return;
    }
    const std::string first = id.substr(0, id.find('.'));
    const bool row = PlainKey(table, "command") != nullptr;
    if (reserved_.contains(first)) {
      // The path to an override ([menu.tab] above [menu.tab.archive]) is not a node and says nothing. A table of its own fields, or an empty one, is not a command; the
      // tables under it are still read, each by its own whole path, so one bad table never takes a command's override or its siblings with it.
      Where below{where.path, id, depth};
      below.path.push_back(key);
      if (!IsPathOnly(table)) {
        std::vector<std::string> path = where.path;
        path.push_back(key);
        Warn(std::move(path), ShownText(id) + " is not a command; a " + (row ? "row" : "group") + " of your own cannot be called " + first);
      }
      std::vector<Built> none;
      ReadChildren(table, below, &none);
      return;
    }
    ReadRowOrGroup(key, table, where, id, depth, position, row ? MenuNodeKind::kRow : MenuNodeKind::kGroup, siblings);
  }

  // Returns false when the limit is reached: the node is not kept and nothing more is read.
  bool Keep(const Where& where, const std::string& key) {
    if (kept_ < kMaxMenuNodes) {
      ++kept_;
      return true;
    }
    std::vector<std::string> path = where.path;
    path.push_back(key);
    Warn(std::move(path), "is past the limit of " + std::to_string(kMaxMenuNodes) + " nodes; this and the rest of the file are not read", MenuDiagnosticKind::kLimit);
    stop_ = true;
    return false;
  }

  // A command, an action or an entry of commands.jsonc. A table with no field changes nothing and says nothing. The tables under it are read by their own whole paths:
  // another command (user.jira.board under user.jira) is an override of its own, and anything else is refused on its own, as under any reserved first part.
  void ReadOverride(const std::string& key, const Value& table, const Where& where, const std::string& id, size_t depth, const CommandInfo* command, bool waits) {
    std::vector<std::string> path = where.path;
    path.push_back(key);
    Fields fields;
    if (std::string problem = ReadFields(table, MenuNodeKind::kOverride, &fields); !problem.empty()) {
      Warn(path, problem);
    } else if (HasPlainKey(table) && Keep(where, key)) {
      MenuNode node;
      node.id = id;
      node.kind = MenuNodeKind::kOverride;
      node.command = id;
      node.target = command == nullptr ? MenuTarget::kEntry : command->is_action ? MenuTarget::kAction : MenuTarget::kCommand;
      node.title = std::move(fields.title);
      node.hidden = fields.hidden;
      node.aliases = std::move(fields.aliases);
      node.runs = !waits;
      overrides_.push_back(std::move(node));
    }
    if (stop_) return;
    Where below{where.path, id, depth};
    below.path.push_back(key);
    std::vector<Built> none;
    ReadChildren(table, below, &none);
  }

  void ReadRowOrGroup(const std::string& key, const Value& table, const Where& where, const std::string& id, size_t depth, size_t position, MenuNodeKind kind,
                      std::vector<Built>* siblings) {
    Fields fields;
    if (std::string problem = ReadFields(table, kind, &fields); !problem.empty()) return Refuse(where, key, table, problem);
    MenuNode node;
    node.id = id;
    node.kind = kind;
    node.title = std::move(fields.title);
    node.hidden = fields.hidden;
    node.aliases = std::move(fields.aliases);
    node.order = fields.order;
    node.parent = where.id;
    if (kind == MenuNodeKind::kGroup) {
      if (!fields.has_title) return Refuse(where, key, table, "needs a title");
    } else {
      node.command = fields.command;
      const CommandInfo* command = FindCommand(fields.command);
      if (command != nullptr) {
        node.target = command->is_action ? MenuTarget::kAction : MenuTarget::kCommand;
      } else if (Runs(fields.command)) {
        node.target = MenuTarget::kEntry;
      } else if (waits_.contains(fields.command)) {
        node.target = MenuTarget::kEntry;
        node.runs = false;
      } else {
        return Refuse(where, key, table,
                      IsModPanelCommandId(fields.command) ? ModPanelNotOnText(fields.command) + ", so this row cannot name " + Quoted(fields.command)
                                                          : "command " + Quoted(fields.command) + " is not a command or an entry of commands.jsonc");
      }
    }
    if (!Keep(where, key)) return;
    if (!node.runs) {
      std::vector<std::string> path = where.path;
      path.push_back(key);
      Warn(std::move(path), ShownText(node.command) + " is a provider, which runs only after its alias in the command bar, so this row is left out", MenuDiagnosticKind::kNote);
    }
    Built built;
    built.node = std::move(node);
    built.position = position;
    if (kind == MenuNodeKind::kGroup) {
      Where below{where.path, id, depth};
      below.path.push_back(key);
      ReadChildren(table, below, &built.children);
    } else if (const size_t under = CountTables(table); under > 0) {
      std::vector<std::string> path = where.path;
      path.push_back(key);
      Warn(std::move(path), "a row holds nothing under it; the " + std::to_string(under) + (under == 1 ? " table" : " tables") + " under it " + (under == 1 ? "is" : "are") + " left out",
           MenuDiagnosticKind::kUnder);
    }
    siblings->push_back(std::move(built));
  }

  // The nodes in the order the bar lists them: each level by `order`, then by place in the file, a group before what it holds.
  void Flatten(std::vector<Built>* siblings) {
    std::stable_sort(siblings->begin(), siblings->end(), [](const Built& a, const Built& b) {
      if (a.node.order != b.node.order) return a.node.order < b.node.order;
      return a.position < b.position;
    });
    for (Built& built : *siblings) {
      out_->nodes.push_back(std::move(built.node));
      Flatten(&built.children);
    }
  }

  NameSet reserved_;
  // A key runs it: an entry of commands.jsonc, or a mod's panel that is on, or could be (mod_panel_ids.h).
  bool Runs(std::string_view id) const { return runs_.contains(id) || (!mods_known_ && IsModPanelCommandId(id)); }

  NameSet runs_;
  bool mods_known_ = false;
  NameSet waits_;
  MenusResolved* out_;
  std::vector<Built> tree_;
  std::vector<MenuNode> overrides_;
  size_t kept_ = 0;
  bool stop_ = false;
};

// What makes two problems the same problem: what they are about, where, the table a key of the file is in, and the key they name. Never the sentence: a long key is cut in
// a sentence, so two different keys can read alike, and one problem can be worded twice (a count of the tables under a node differs between two readings of it).
using SameProblem = std::tuple<MenuDiagnosticKind, std::vector<std::string>, std::string, std::optional<std::string>>;

SameProblem IdentityOf(const MenuDiagnostic& problem) { return SameProblem{problem.kind, problem.path, problem.table, problem.key}; }

// The problems one file says, as they are found. The first kMaxMenusWarnings are kept (their lines), the rest are only counted: a file can make a problem for each of its thousands
// of tables, and each one holds the whole path of its table (a very long key above them is in every one). Two ways in:
//   Add          a problem that is kept whole elsewhere anyway (the file's own, those of the effective menu): in order, none twice (SameProblem);
//   AddFromWalk  a problem found while walking the tables of a file, one table at a time: no two of them are the same (a table is met once), so they are not compared with each
//                other, only with what Add has taken, and nothing of them is kept past the lines. `Room` tells a walk whether a problem would still be a line.
class ProblemList {
 public:
  void Add(const MenuDiagnostic& problem) {
    if (!seen_.insert(IdentityOf(problem)).second) return;
    Say(problem.text);
  }
  void AddFromWalk(const MenuDiagnostic& problem) {
    if (!seen_.empty() && seen_.contains(IdentityOf(problem))) return;
    Say(problem.text);
  }
  bool Room() const { return said_.warnings.size() < kMaxMenusWarnings; }
  // A problem a walk found and did not build (there was no room for its line): it is counted.
  void CountBeyond() { ++said_.more_warnings; }
  const MenuFileWarnings& said() const { return said_; }

 private:
  void Say(const std::string& line) {
    if (Room()) said_.warnings.push_back(line);
    else ++said_.more_warnings;
  }
  std::set<SameProblem> seen_;
  MenuFileWarnings said_;
};

// The table at `path` in a file's "menu" table, or null.
const Value* TableAt(const Value* menu, const std::vector<std::string>& path) {
  const Value* at = menu;
  for (const std::string& key : path) {
    at = at != nullptr && at->IsTable() ? at->Find(key) : nullptr;
  }
  return at != nullptr && at->IsTable() ? at : nullptr;
}

std::string IdOf(const std::vector<std::string>& path) {
  std::string id;
  for (const std::string& key : path) id += (id.empty() ? "" : ".") + key;
  return id;
}

// The ids of the commands, the actions and the entries: the tables that are overrides, whose empty table changes nothing.
struct OverrideIds {
  std::vector<std::string> list;
  NameSet set;
  size_t longest = 0;  // the longest id: no table with a longer id is one, so a long id is not even joined to be looked for
  bool Has(const std::vector<std::string>& path) const {
    size_t size = 0;  // the length of IdOf(path), which is not made when it is too long to be an id of an override
    for (const std::string& key : path) size += (size == 0 ? 0 : 1) + key.size();
    return size <= longest && set.contains(IdOf(path));
  }
  // The id `key` has under the table with id `parent` (empty: at the top).
  bool HasUnder(const std::string& parent, const std::string& key) const {
    const size_t size = parent.empty() ? key.size() : parent.size() + 1 + key.size();
    return size <= longest && set.contains(parent.empty() ? key : parent + "." + key);
  }
};
OverrideIds OverrideIdsOf(std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  OverrideIds ids;
  for (const CommandInfo& command : Commands()) ids.list.push_back(std::string(command.id));
  for (const std::string& id : entry_ids) ids.list.push_back(id);
  for (const std::string& id : inert_entry_ids) ids.list.push_back(id);
  ids.set.insert(ids.list.begin(), ids.list.end());
  for (const std::string& id : ids.list) ids.longest = std::max(ids.longest, id.size());
  return ids;
}

// Whether the local file writes the node at `path` itself, as the overlay reads it: it has a field there (or an empty table that is not an override), or the shared file has
// no table there at all. A table the local file only has to name the nodes below holds nothing.
bool LocalWrites(const Value* shared_menu, const Value* local_menu, const std::vector<std::string>& path, const OverrideIds& overrides) {
  const Value* local = TableAt(local_menu, path);
  if (local == nullptr) return false;
  return IsMenuNodeDefined(*local, overrides.Has(path)) || TableAt(shared_menu, path) == nullptr;
}

// Walks the tables of the local file, and has each one that is a node the file writes itself judged on its own (Reader::CheckNode), as it is met: nothing is collected, and the
// keys above a table (`where`: their path and the id they make) are kept once for the whole walk, put on as it goes down and taken off as it comes up, so a table never
// copies what is above it however long that is. What a table says goes to `problems` (ProblemList::AddFromWalk), which keeps its line while there is room and only counts it after.
void CheckLocalNodes(const Value& table, Reader::Where* where, const OverrideIds& overrides, Reader* reader, ProblemList* problems) {
  for (size_t i = 0; i < table.size(); ++i) {
    const Value& child = table.item(i);
    if (!child.IsTable()) continue;
    const std::string& key = table.key(i);
    if (IsMenuNodeDefined(child, overrides.HasUnder(where->id, key))) {
      for (const MenuDiagnostic& problem : reader->CheckNode(*where, key, child)) problems->AddFromWalk(problem);
    }
    const size_t id_size = where->id.size();
    if (!where->id.empty()) where->id += '.';
    where->id += key;
    where->path.push_back(key);
    ++where->depth;
    CheckLocalNodes(child, where, overrides, reader, problems);
    --where->depth;
    where->path.pop_back();
    where->id.resize(id_size);
  }
}

// A field and a table with the same name in the same node, one in each file: the node cannot have both, so the shared file's stays (the overlay keeps it) and the local
// file says which of its keys is left out. Each is a problem of its own place, found once (ProblemList::AddFromWalk); with no room for its line it is counted, not built.
void FindClashes(const Value& shared, const Value& local, std::vector<std::string>* path, const OverrideIds& overrides, ProblemList* problems) {
  const bool defined = IsMenuNodeDefined(local, overrides.Has(*path));
  for (size_t i = 0; i < local.size(); ++i) {
    const std::string& key = local.key(i);
    const Value& value = local.item(i);
    const Value* other = shared.Find(key);
    if (other == nullptr) continue;
    path->push_back(key);
    if (value.IsTable() && other->IsTable()) {
      FindClashes(*other, value, path, overrides, problems);
    } else if ((value.IsTable() && !defined) || (!value.IsTable() && other->IsTable() && defined)) {
      if (problems->Room()) {
        MenuDiagnostic problem;
        problem.kind = MenuDiagnosticKind::kClash;
        problem.path = *path;
        problem.text = "menu";
        for (const std::string& part : *path) problem.text += "." + KeyLabel(part);
        problem.text += value.IsTable() ? ": the shared menus.toml has a field of this name here, and a table cannot share a name with a field; the shared field stays and this table is left out"
                                        : ": the shared menus.toml has a table of this name here, and a field cannot share a name with a table; the shared table stays and this field is ignored";
        problems->AddFromWalk(problem);
      } else {
        problems->CountBeyond();
      }
    }
    path->pop_back();
  }
}

}  // namespace

MenusResolved ResolveMenus(const Value& merged, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  MenusResolved resolved;
  Reader reader(entry_ids, inert_entry_ids, &resolved);
  reader.ReadFile(merged);
  return resolved;
}

CombinedMenus CombineMenuFiles(const Value& shared, const Value& local, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  CombinedMenus combined;
  const OverrideIds overrides = OverrideIdsOf(entry_ids, inert_entry_ids);
  OverlayResult over = OverlayEntries(shared, local, "menu", overrides.list);
  combined.resolved = ResolveMenus(over.merged, entry_ids, inert_entry_ids);
  const MenusResolved shared_alone = ResolveMenus(shared, entry_ids, inert_entry_ids);
  const MenusResolved local_alone = ResolveMenus(local, entry_ids, inert_entry_ids);
  const Value* shared_menu = shared.IsTable() ? shared.Find("menu") : nullptr;
  const Value* local_menu = local.IsTable() ? local.Find("menu") : nullptr;

  ProblemList shared_problems;
  ProblemList local_problems;
  // The shared file says what it says read alone, as another computer with no local file would read it. Only the warning about a row that names a hidden command is not
  // said from there: it depends on the other nodes, so it is judged on the effective menu below, and the local file may have undone the hide.
  std::set<SameProblem> said_by_shared;
  for (const MenuDiagnostic& problem : shared_alone.diagnostics) {
    if (problem.kind == MenuDiagnosticKind::kHidden) continue;
    shared_problems.Add(problem);
    said_by_shared.insert(IdentityOf(problem));
  }
  // The local file as a whole, read alone: a key that is not "menu" never reaches the overlay, and a stray key under [menu] is the local file's own.
  for (const MenuDiagnostic& problem : local_alone.diagnostics) {
    if (problem.kind == MenuDiagnosticKind::kFile) local_problems.Add(problem);
  }
  // A local "menu" that is not a table: the shared menu stays.
  if (!over.problem.empty()) local_problems.Add(MenuDiagnostic{MenuDiagnosticKind::kFile, {}, std::nullopt, over.problem, std::string()});
  // A field and a table of one name.
  if (shared_menu != nullptr && shared_menu->IsTable() && local_menu != nullptr && local_menu->IsTable()) {
    std::vector<std::string> path;
    FindClashes(*shared_menu, *local_menu, &path, overrides, &local_problems);
  }
  // What is wrong with the effective menu belongs to the file that holds the node it is reported at. Tables under a row are the exception: they are said by the local file
  // when it has a table at the row (it put tables under a row, or made the row that the shared file's tables are under), unless the shared file read alone says it already.
  for (const MenuDiagnostic& problem : combined.resolved.diagnostics) {
    if (problem.kind == MenuDiagnosticKind::kFile) continue;
    const bool local_says = problem.kind == MenuDiagnosticKind::kUnder ? TableAt(local_menu, problem.path) != nullptr && !said_by_shared.contains(IdentityOf(problem))
                                                                       : LocalWrites(shared_menu, local_menu, problem.path, overrides);
    (local_says ? local_problems : shared_problems).Add(problem);
  }
  // What is wrong with a node the local file writes, judged on its own: said even when the effective menu does not get to read the node (it sits under a row, or under a
  // group that is refused).
  if (local_menu != nullptr && local_menu->IsTable()) {
    MenusResolved scratch;
    Reader reader(entry_ids, inert_entry_ids, &scratch);
    Reader::Where where;
    CheckLocalNodes(*local_menu, &where, overrides, &reader, &local_problems);
  }

  combined.shared = shared_problems.said();
  combined.local = local_problems.said();
  return combined;
}

}  // namespace crescent::config
