// Copyright 2026 Crescent Authors. MIT License.
// Tests for OverlayEntries: local/<file> replaces a shared entry as a whole and comes after it.
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"

using crescent::config::HasLocalOverlay;
using crescent::config::LocalFileName;
using crescent::config::OverlayEntries;
using crescent::config::OverlayKindKey;
using crescent::config::OverlayResult;
using crescent::config::Parse;
using crescent::config::ParseJsonc;
using crescent::config::Value;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

Value Json(const std::string& text) {
  crescent::config::ParseResult parsed = ParseJsonc(text);
  Check(parsed.ok, "json parses: " + parsed.error.message);
  return parsed.ok ? parsed.value : Value();
}

Value Toml(const std::string& text) {
  crescent::config::ParseResult parsed = Parse(text);
  Check(parsed.ok, "toml parses: " + parsed.error.message);
  return parsed.ok ? parsed.value : Value();
}

std::string Ids(const Value& list) {
  std::string out;
  for (size_t i = 0; i < list.size(); ++i) {
    const Value* id = list.item(i).Find("id");
    if (!out.empty()) out.push_back(' ');
    if (id != nullptr && id->IsString()) out += id->string_value();
  }
  return out;
}

std::string Keys(const Value& table) {
  std::string out;
  for (size_t i = 0; i < table.size(); ++i) {
    if (!out.empty()) out.push_back(' ');
    out += table.key(i);
  }
  return out;
}

void Commands() {
  const Value shared = Json("{\"note\":\"keep\",\"commands\":[{\"id\":\"user.a\",\"title\":\"A\",\"url\":\"https://a.example\",\"aliases\":[\"a\"]},{\"id\":\"user.b\",\"title\":\"B\",\"url\":\"https://b.example\"},{\"id\":\"user.c\",\"title\":\"C\",\"url\":\"https://c.example\"}]}");
  const Value local = Json("{\"drop\":\"me\",\"commands\":[{\"id\":\"user.b\",\"title\":\"Local\"},{\"id\":\"user.d\",\"title\":\"D\",\"url\":\"https://d.example\"}]}");
  const OverlayResult over_result = OverlayEntries(shared, local, "commands");
  Check(over_result.problem.empty(), "a list over a list has nothing to report");
  const Value& over = over_result.merged;
  const Value* list = over.Find("commands");
  Check(list != nullptr && list->IsArray(), "the list is still a list");
  CheckEq(list == nullptr ? std::string() : Ids(*list), "user.a user.c user.b user.d", "a replaced entry comes after the shared ones");
  const Value* replaced = list == nullptr ? nullptr : &list->item(2);
  Check(replaced != nullptr && replaced->Find("title") != nullptr && replaced->Find("title")->string_value() == "Local", "the local title wins");
  Check(replaced != nullptr && replaced->Find("url") == nullptr && replaced->Find("aliases") == nullptr, "the shared fields are not merged in");
  Check(over.Find("note") != nullptr && over.Find("note")->string_value() == "keep", "a shared key outside the list stays");
  Check(over.Find("drop") == nullptr, "a local key outside the list is ignored");
  Check(crescent::config::Equivalent(OverlayEntries(shared, Value::MakeTable(), "commands").merged, shared), "an empty local file changes nothing");
  const OverlayResult text = OverlayEntries(shared, Json("{\"commands\":\"nope\"}"), "commands");
  Check(crescent::config::Equivalent(text.merged, shared), "a local list that is not a list changes nothing");
  CheckEq(text.problem, "\"commands\" must be a list: [ { ... }, { ... } ]", "a string is reported");
  const OverlayResult object = OverlayEntries(shared, Json("{\"commands\":{}}"), "commands");
  Check(crescent::config::Equivalent(object.merged, shared), "a local commands object keeps the shared list");
  CheckEq(object.problem, text.problem, "an object is reported the same way");
}

void Rules() {
  const Value shared = Toml("[rule.a]\nsite = \"a.example\"\n\n[rule.b]\nsite = \"b.example\"\npin_to = \"Old\"\n\n[rule.c]\nsite = \"c.example\"\n");
  const Value local = Toml("[rule.b]\nsite = \"local.example\"\n\n[rule.d]\nsite = \"d.example\"\n");
  const OverlayResult over_result = OverlayEntries(shared, local, OverlayKindKey("rules.toml"));
  Check(over_result.problem.empty(), "a table over a table has nothing to report");
  const Value& over = over_result.merged;
  const Value* rules = over.Find("rule");
  Check(rules != nullptr, "the rule table");
  CheckEq(rules == nullptr ? std::string() : Keys(*rules), "a c b d", "local rules come after the shared ones that remain");
  const Value* replaced = rules == nullptr ? nullptr : rules->Find("b");
  Check(replaced != nullptr && replaced->Find("site") != nullptr && replaced->Find("site")->string_value() == "local.example", "the local rule wins");
  Check(replaced != nullptr && replaced->Find("pin_to") == nullptr, "pin_to is not kept from the shared rule");
  const OverlayResult bad = OverlayEntries(shared, Toml("rule = []\n"), "rule");
  Check(crescent::config::Equivalent(bad.merged, shared), "an array does not replace the rule table");
  CheckEq(bad.problem, "rule must be a table", "the local error names the table");
}

// Tens of thousands of ids in both files. Ids are looked up in an index: a scan of the local ids for every shared one would not end within the test's time limit.
void Large() {
  constexpr int kEach = 200000;
  Value shared_table = Value::MakeTable(), local_table = Value::MakeTable();
  Value shared_list = Value::MakeArray(), local_list = Value::MakeArray();
  for (int i = 0; i < kEach; ++i) {
    const std::string number = std::to_string(1000000 + i);
    shared_table.Set("s" + number, Value::MakeTable());
    local_table.Set("l" + number, Value::MakeTable());
    Value shared_entry = Value::MakeTable(), local_entry = Value::MakeTable();
    shared_entry.Set("id", Value::MakeString("s" + number));
    local_entry.Set("id", Value::MakeString("l" + number));
    shared_list.Append(std::move(shared_entry));
    local_list.Append(std::move(local_entry));
  }
  // The last shared entry is replaced, so the order is checked too.
  local_table.Set("s1000000", Value::MakeTable());
  Value replacing = Value::MakeTable();
  replacing.Set("id", Value::MakeString("s1000000"));
  local_list.Append(std::move(replacing));

  Value shared = Value::MakeTable(), local = Value::MakeTable();
  shared.Set("rule", std::move(shared_table));
  local.Set("rule", std::move(local_table));
  const OverlayResult tables = OverlayEntries(shared, local, "rule");
  const Value* rules = tables.merged.Find("rule");
  Check(rules != nullptr && rules->size() == 2 * kEach && rules->key(0) == "s1000001" && rules->key(kEach - 1) == "l1000000" &&
            rules->key(2 * kEach - 1) == "s1000000",
        "two large tables, in order");

  Value shared_commands = Value::MakeTable(), local_commands = Value::MakeTable();
  shared_commands.Set("commands", std::move(shared_list));
  local_commands.Set("commands", std::move(local_list));
  const OverlayResult lists = OverlayEntries(shared_commands, local_commands, "commands");
  const Value* commands = lists.merged.Find("commands");
  Check(commands != nullptr && commands->size() == 2 * kEach && commands->item(0).GetString({"id"}) == std::optional<std::string>("s1000001") &&
            commands->item(2 * kEach - 1).GetString({"id"}) == std::optional<std::string>("s1000000"),
        "two large lists, in order");
}

void Menus() {
  const Value shared = Toml("[menu.tab.close]\ntitle = \"Close\"\n\n[menu.tab.archive]\ntitle = \"Old\"\nhidden = true\n\n[menu.work]\ntitle = \"Work\"\n\n[menu.work.standup]\ncommand = \"user.standup\"\n");
  const Value local = Toml("[menu.tab.archive]\ntitle = \"Done\"\n\n[menu.site.toggle]\nhidden = true\n");
  const OverlayResult over = OverlayEntries(shared, local, OverlayKindKey("menus.toml"));
  Check(over.problem.empty(), "menu tables overlay");
  const Value* menu = over.merged.Find("menu");
  Check(menu != nullptr, "the menu table");
  CheckEq(menu == nullptr ? std::string() : Keys(*menu), "tab work site", "a new branch comes after the shared ones");
  const Value* tab = menu == nullptr ? nullptr : menu->Find("tab");
  Check(tab != nullptr, "tab stays");
  CheckEq(tab == nullptr ? std::string() : Keys(*tab), "close archive", "close stays, and archive keeps its place");
  const Value* archive = tab == nullptr ? nullptr : tab->Find("archive");
  Check(archive != nullptr && archive->GetString({"title"}) == std::optional<std::string>("Done"), "the local title wins");
  Check(archive != nullptr && archive->Find("hidden") == nullptr, "hidden is not kept from the shared node");
  const Value* work = menu == nullptr ? nullptr : menu->Find("work");
  Check(work != nullptr && work->Find("standup") != nullptr && work->GetString({"title"}) == std::optional<std::string>("Work"), "an untouched node's child stays");

  const OverlayResult titled = OverlayEntries(shared, Toml("[menu.work]\ntitle = \"Mine\"\n"), "menu");
  const Value* mine = titled.merged.Find("menu");
  const Value* mine_work = mine == nullptr ? nullptr : mine->Find("work");
  Check(mine_work != nullptr && mine_work->GetString({"title"}) == std::optional<std::string>("Mine") && mine_work->Find("standup") != nullptr, "replacing a node keeps its children");
  // An empty table is the node itself, except for an override: told the ids of the overrides, the overlay leaves the shared override's fields alone.
  const std::vector<std::string> overrides = {"tab.archive"};
  const OverlayResult emptied = OverlayEntries(shared, Toml("[menu.tab.archive]\n"), "menu", overrides);
  const Value* emptied_archive = emptied.merged.Find("menu") == nullptr ? nullptr : emptied.merged.Find("menu")->Find("tab") == nullptr ? nullptr : emptied.merged.Find("menu")->Find("tab")->Find("archive");
  Check(emptied_archive != nullptr && emptied_archive->Find("hidden") != nullptr && emptied_archive->GetString({"title"}) == std::optional<std::string>("Old"), "an empty override keeps the shared fields");
  const OverlayResult cleared = OverlayEntries(shared, Toml("[menu.tab.archive]\n"), "menu");
  const Value* cleared_archive = cleared.merged.Find("menu") == nullptr ? nullptr : cleared.merged.Find("menu")->Find("tab") == nullptr ? nullptr : cleared.merged.Find("menu")->Find("tab")->Find("archive");
  Check(cleared_archive != nullptr && cleared_archive->size() == 0, "an empty table that is told nothing is the node, with no field");
  const OverlayResult array = OverlayEntries(shared, Toml("menu = []\n"), "menu");
  Check(crescent::config::Equivalent(array.merged, shared), "a menu written as an array keeps the shared nodes");
  CheckEq(array.problem, "menu must be a table", "and that shape is reported");

  // Equal order: a node the local file writes itself follows the shared nodes that remain, in the local file's order (section 0.2).
  const Value rows = Toml("[menu.a]\ntitle = \"A\"\n\n[menu.b]\ntitle = \"B\"\n");
  const OverlayResult replaced = OverlayEntries(rows, Toml("[menu.c]\ntitle = \"C\"\n\n[menu.a]\ntitle = \"Local\"\n"), "menu");
  const Value* replaced_menu = replaced.merged.Find("menu");
  CheckEq(replaced_menu == nullptr ? std::string() : Keys(*replaced_menu), "b c a", "a replaced row comes after the shared rows, in the local file's order");
  const Value* replaced_a = replaced_menu == nullptr ? nullptr : replaced_menu->Find("a");
  Check(replaced_a != nullptr && replaced_a->GetString({"title"}) == std::optional<std::string>("Local"), "the local title wins");

  // file exists in the local file only because move is named under it, so file keeps its shared place. nest is written as the node, so it moves, and stay is kept.
  const Value nested = Toml("[menu.file.move]\ntitle = \"Old\"\n\n[menu.file.keep]\ntitle = \"Keep\"\n\n[menu.b]\ntitle = \"B\"\n\n[menu.nest]\ntitle = \"Nest\"\n\n[menu.nest.stay]\ntitle = \"Stay\"\n\n[menu.nest.child]\ntitle = \"Child\"\n");
  const OverlayResult deep = OverlayEntries(nested, Toml("[menu.file.move]\ntitle = \"Moved\"\n\n[menu.c]\ntitle = \"C\"\n\n[menu.nest]\ntitle = \"Local\"\n\n[menu.nest.child]\ntitle = \"Local child\"\n"), "menu");
  const Value* deep_menu = deep.merged.Find("menu");
  CheckEq(deep_menu == nullptr ? std::string() : Keys(*deep_menu), "file b c nest", "an implicit ancestor keeps its shared place");
  const Value* file = deep_menu == nullptr ? nullptr : deep_menu->Find("file");
  CheckEq(file == nullptr ? std::string() : Keys(*file), "keep move", "a replaced child comes after the siblings that remain");
  Check(file != nullptr && file->GetString({"move", "title"}) == std::optional<std::string>("Moved"), "the replaced child's title wins");
  const Value* nest = deep_menu == nullptr ? nullptr : deep_menu->Find("nest");
  Check(nest != nullptr && nest->GetString({"title"}) == std::optional<std::string>("Local") && nest->Find("stay") != nullptr, "moving a node keeps the children the local file does not name");
  CheckEq(nest == nullptr ? std::string() : Keys(*nest), "title stay child", "the replaced child follows the one that stayed");
  Check(nest != nullptr && nest->GetString({"child", "title"}) == std::optional<std::string>("Local child"), "and that child's local title wins");
}

void CommandOrigins() {
  const Value shared = Json("{\"commands\":[{\"id\":\"user.a\"},{\"id\":\"user.b\"},{\"id\":\"user.c\"}]}");
  const Value local = Json("{\"commands\":[{\"id\":\"user.b\"},{\"id\":\"user.d\"}]}");
  const std::vector<crescent::config::CommandOrigin> shared_origins = {
      {crescent::config::CommandLayer::kUser, 1, {}},
      {crescent::config::CommandLayer::kUser, 2, {}},
      {crescent::config::CommandLayer::kUser, 4, {}},
  };
  const std::vector<crescent::config::CommandOrigin> local_origins = {
      {crescent::config::CommandLayer::kUser, 7, {}},
      {crescent::config::CommandLayer::kUser, 8, {}},
  };
  const crescent::config::CommandLayers layers = crescent::config::OverlayCommandLayers(shared, shared_origins, local, local_origins);
  Check(layers.problem.empty() && layers.origins.size() == 4 && layers.local_at == 2, "origins drop the shared copy of a replaced id");
  if (layers.origins.size() == 4) {
    Check(layers.origins[0].number == 1 && layers.origins[1].number == 4, "the shared entries that remain keep their numbers");
    Check(layers.origins[2].number == 7 && layers.origins[3].number == 8, "the replaced id is the local entry, then the new one");
  }
}

void WhichFiles() {
  Check(HasLocalOverlay("commands.jsonc") && OverlayKindKey("commands.jsonc") == "commands", "commands");
  Check(HasLocalOverlay("menus.toml") && OverlayKindKey("menus.toml") == "menu", "menus");
  Check(HasLocalOverlay("live-folders.toml") && OverlayKindKey("live-folders.toml") == "live", "live folders");
  Check(HasLocalOverlay("rules.toml") && OverlayKindKey("rules.toml") == "rule", "rules");
  Check(HasLocalOverlay("downloads.toml") && OverlayKindKey("downloads.toml") == "download", "downloads");
  Check(HasLocalOverlay("layout.toml") && OverlayKindKey("layout.toml") == "widget", "layout");
  Check(!HasLocalOverlay("settings.toml") && !HasLocalOverlay("links.toml") && !HasLocalOverlay("keybindings.toml") && !HasLocalOverlay("local/paths.toml"),
        "settings, links, keybindings and paths have no local twin");
  CheckEq(LocalFileName("commands.jsonc"), "local/commands.jsonc", "the local file's name");
  CheckEq(LocalFileName("rules.toml"), "local/rules.toml", "local/rules.toml");
}

}  // namespace

int main() {
  Commands();
  Rules();
  Large();
  Menus();
  CommandOrigins();
  WhichFiles();
  std::printf("overlay: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
