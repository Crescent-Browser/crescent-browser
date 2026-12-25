// Copyright 2026 Crescent Authors. MIT License.
// Tests for the mod manifest (mod_manifest.h) and the permission table (mod_permissions.h): every key and limit of manifest.json and its crescent key, every
// refusal with its code and the key it names, the folder rules, the permission table and what it feeds (the code item's prompt, boost.toml's list), the
// conversion into a code item (a hash that holds still, a permission change that shows), the files of a new mod, and input made to hurt.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "native/core/config/boost_files.h"
#include "native/core/config/code_item.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/mod_manifest.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 80) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 900).c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
std::string Joined(const std::vector<std::string>& list) {
  std::string out;
  for (const std::string& item : list) out += "[" + item + "]";
  return out;
}
void Equal(const std::vector<std::string>& got, const std::vector<std::string>& want, const std::string& what) { Equal(Joined(got), Joined(want), what); }

std::string Repeated(const std::string& text, size_t count) {
  std::string out;
  out.reserve(text.size() * count);
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

// ---- A mod folder made of text ----

// The manifest every case starts from: one line for each key, so a case can change a line.
const std::string kBase = R"({
  "manifest_version": 3,
  "name": "Pomodoro",
  "version": "0.1.0",
  "description": "A timer in a side panel.",
  "permissions": ["crescent", "sidePanel", "storage", "alarms"],
  "side_panel": { "default_path": "panel.html" },
  "background": { "service_worker": "worker.js" },
  "crescent": {
    "v": 1,
    "id": "alex.pomodoro",
    "kinds": ["panel", "sidebar_widget", "start_page", "page"],
    "entries": {
      "panel": { "title": "Pomodoro", "icon": "icons/timer.svg" },
      "sidebar_widget": [{ "id": "timer", "title": "Pomodoro", "on_click": "panel" }],
      "start_page": { "path": "start.html" },
      "page": [{ "id": "stats", "path": "stats.html", "title": "Focus stats" }]
    },
    "permissions": ["spaces.read", "spaces.switch", "widgets"],
    "optional_permissions": ["pins.read"]
  }
}
)";

struct Dir {
  std::string name = "alex.pomodoro";
  std::map<std::string, std::string> files;  // the values stay where they are, so the views below stay good
  std::vector<std::string> links;            // paths that are symbolic links
  std::vector<std::string> binaries;         // paths that start like a compiled program
  std::vector<std::string> hard_links;
  std::vector<CodeFileInput> Inputs() const {
    std::vector<CodeFileInput> out;
    for (const auto& [path, text] : files) {
      CodeFileInput input;
      input.path = path;
      input.bytes = std::string_view(text);
      input.exec = true;  // the staged copy is never run: this must not matter
      if (std::find(links.begin(), links.end(), path) != links.end()) input.type = CodeFileType::kSymbolicLink;
      if (std::find(hard_links.begin(), hard_links.end(), path) != hard_links.end()) input.hard_linked = true;
      out.push_back(std::move(input));
    }
    return out;
  }
  ModReading Read() const { return ReadModFolder({name, Inputs()}); }
};

Dir Base(const std::string& manifest = kBase) {
  Dir dir;
  dir.files = {{"manifest.json", manifest},
               {"panel.html", "<p>panel</p>"},
               {"worker.js", "// worker"},
               {"icons/timer.svg", "<svg/>"},
               {"start.html", "<p>start</p>"},
               {"stats.html", "<p>stats</p>"}};
  return dir;
}

// `text` with `from` (which must be in it once) written as `to`.
std::string Replace(const std::string& text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  Check(at != std::string::npos && text.find(from, at + 1) == std::string::npos, "the manifest has \"" + from.substr(0, 60) + "\" once");
  if (at == std::string::npos) return text;
  return text.substr(0, at) + to + text.substr(at + from.size());
}
std::string With(const std::string& from, const std::string& to) { return Replace(kBase, from, to); }

const ModProblem* Find(const std::vector<ModProblem>& problems, ModProblemCode code, const std::string& key, bool warning = false) {
  for (const ModProblem& problem : problems) {
    if (problem.code == code && problem.key == key && problem.warning == warning) return &problem;
  }
  return nullptr;
}

std::string Dump(const std::vector<ModProblem>& problems) {
  std::string out;
  for (const ModProblem& problem : problems) {
    out += std::string(problem.warning ? " warn " : " ERROR ") + std::string(ModProblemCodeName(problem.code)) + " " + problem.key + ": " + problem.message + ";";
  }
  return out;
}

// The reading refuses with this problem: its code, the key it names and a part of its words.
void Refused(const ModReading& reading, ModProblemCode code, const std::string& key, const std::string& part, const std::string& what) {
  const ModProblem* found = Find(reading.problems, code, key);
  Check(found != nullptr, what + ": no " + std::string(ModProblemCodeName(code)) + " problem for \"" + key + "\" in" + Dump(reading.problems));
  if (found != nullptr) Check(found->message.find(part) != std::string::npos, what + ": \"" + found->message + "\" holds \"" + part + "\"");
  Check(!reading.ok && !reading.item && reading.hash.empty(), what + ": no item is made");
  Check(reading.HasErrors(), what + ": it has errors");
}

void Warned(const ModReading& reading, ModProblemCode code, const std::string& key, const std::string& part, const std::string& what) {
  const ModProblem* found = Find(reading.problems, code, key, true);
  Check(found != nullptr, what + ": no warning for \"" + key + "\" in" + Dump(reading.problems));
  if (found != nullptr) Check(found->message.find(part) != std::string::npos, what + ": \"" + found->message + "\" holds \"" + part + "\"");
  Check(reading.ok && reading.item, what + ": the mod still reads");
}

// ---- The permission table ----

void PermissionTable() {
  // The names and sentences are the ones the prompt has always said.
  const std::vector<std::pair<std::string, std::string>> want = {
      {"spaces.read", "See the names of your Spaces"},
      {"tabs.read", "See which tabs are in which Space"},
      {"pins.read", "See your pins and Favorites, with their addresses"},
      {"folders.read", "See the names of your folders"},
      {"tabs.open", "Open pages"},
      {"pins.write", "Pin tabs"},
      {"spaces.switch", "Switch between your Spaces"},
      {"widgets", "Show a line in your sidebar"},
      {"pages", "Fill sections of your pages"},
      {"history.visited", "See which pages on %s you have visited"},
      {"history.search", "See the pages on %s you have visited, with their titles"},
  };
  Check(kCrescentPermissions.size() == want.size(), "the table has " + std::to_string(want.size()) + " permissions");
  for (size_t i = 0; i < kCrescentPermissions.size() && i < want.size(); ++i) {
    Equal(std::string(kCrescentPermissions[i].name), want[i].first, "permission " + std::to_string(i) + "'s name");
    Equal(std::string(kCrescentPermissions[i].sentence), want[i].second, "permission " + std::to_string(i) + "'s sentence");
  }
  for (const CrescentPermission& permission : kCrescentPermissions) {
    const std::string name(permission.name);
    Check(FindCrescentPermission(name) == &permission, name + " is found by its name");
    Check(!permission.unlocks.empty(), name + " says what it unlocks");
    // Only the history permissions name sites, ask for them later and cannot be asked for in the open.
    const bool history = name.starts_with("history.");
    Check(permission.needs_sites == history, name + ": needs_sites is for the history permissions");
    Check(permission.optional_only == history, name + ": optional_only is for the history permissions");
    Check((permission.sentence.find("%s") != std::string_view::npos) == permission.needs_sites, name + ": a sentence names the sites exactly when it needs them");
    // A name has this shape, and is in the table once.
    Check(std::count_if(kCrescentPermissions.begin(), kCrescentPermissions.end(), [&](const CrescentPermission& other) { return other.name == permission.name; }) == 1,
          name + " is in the table once");
  }
  Check(FindCrescentPermission("") == nullptr && FindCrescentPermission("spaces") == nullptr && FindCrescentPermission("Spaces.read") == nullptr &&
            FindCrescentPermission("spaces.read ") == nullptr && FindCrescentPermission("crescent") == nullptr,
        "a name that is not in the table is not found, and the browser's own \"crescent\" is not one of its permissions");

  // A SuperBoost's script may ask for the permissions marked for boosts, and for no others.
  std::vector<std::string> for_boosts;
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (permission.for_boosts) for_boosts.push_back(std::string(permission.name));
  }
  std::sort(for_boosts.begin(), for_boosts.end());
  std::vector<std::string> boost_list;
  for (const std::string_view name : kBoostPermissions) boost_list.push_back(std::string(name));
  Equal(for_boosts, boost_list, "the permissions a boost may ask for are boost.toml's list");

  // The gate: every method has one permission, every permission unlocks its methods, and nothing else is allowed.
  std::vector<std::string> methods;
  for (const CrescentPermission& permission : kCrescentPermissions) {
    for (size_t begin = 0; begin <= permission.unlocks.size();) {
      const size_t comma = permission.unlocks.find(", ", begin);
      const std::string method(permission.unlocks.substr(begin, comma == std::string_view::npos ? std::string_view::npos : comma - begin));
      methods.push_back(method);
      const std::optional<std::string_view> needs = ModApiPermissionFor(method);
      Check(needs && *needs == permission.name, method + " needs " + std::string(permission.name));
      if (comma == std::string_view::npos) break;
      begin = comma + 2;
    }
  }
  std::vector<std::string> sorted = methods;
  std::sort(sorted.begin(), sorted.end());
  Check(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(), "no method is unlocked by two permissions");
  Check(methods.size() == 18, "version 1 has 18 methods and events that need a permission: " + std::to_string(methods.size()));
  for (const char* free_method : {"theme.get", "theme.onChanged"}) {
    const std::optional<std::string_view> needs = ModApiPermissionFor(free_method);
    Check(needs && needs->empty(), std::string(free_method) + " needs no permission of chrome.crescent");
  }
  for (const char* unknown : {"", "spaces", "spaces.hide", "tabs.close", "pins.delete", "theme", "theme.set", "Spaces.list", "spaces.list ", "history", "widgets.get", "spaces.read"}) {
    Check(!ModApiPermissionFor(unknown), std::string("\"") + unknown + "\" is no method: the gate refuses it");
  }
}

// ---- Ids and folders ----

void Ids() {
  for (const char* good : {"alex.pomodoro", "a.b", "0.0", "alex-b.pomo-doro", "alex.pomodoro2", "x9.y8"}) Check(IsModId(good), std::string(good) + " is a mod id");
  const std::string long32(32, 'a');
  Check(IsModId(long32 + "." + long32), "32 and 32 characters are allowed");
  for (const char* bad : {"", "alex", "alex.", ".pomodoro", "Alex.pomodoro", "alex.Pomodoro", "alex.pomo.doro", "-alex.pomodoro", "alex.-pomodoro", "alex_x.pomodoro", "alex.pomodoro/x",
                          "alex.pomo doro", "alex..pomodoro", "../x.y", "alex.pomodoro\n", "alex.po\xc3\xa9"}) {
    Check(!IsModId(bad), std::string("\"") + bad + "\" is not a mod id");
  }
  Check(!IsModId(long32 + "a." + long32) && !IsModId(long32 + "." + long32 + "a"), "33 characters are not allowed");
  Check(IsReservedModId("crescent.hello") && !IsReservedModId("crescent") && !IsReservedModId("alex.crescent") && !IsReservedModId("crescents.hello"),
        "only \"crescent.\" ids are reserved");

  ModFolders folders = SelectModFolders({"zed.one", "alex.b", "alex.a", ".hidden", "", "NotAMod", "crescent.core", "alex"});
  Equal(folders.read, {"alex.a", "alex.b", "zed.one"}, "the mods read, in byte order");
  Check(folders.skipped.size() == 3, "three folders are skipped: " + std::to_string(folders.skipped.size()));
  for (const ModFolderSkip& skip : folders.skipped) {
    if (skip.name == "crescent.core") Check(skip.reason.find("ship with Crescent") != std::string::npos, "a reserved name says why");
    if (skip.name == "NotAMod") Check(skip.reason.find("not a mod's") != std::string::npos, "a bad name says why");
  }
  std::vector<std::string> many;
  for (int i = 0; i < 100; ++i) many.push_back("alex.m" + std::string(i < 10 ? "0" : "") + std::to_string(i));
  folders = SelectModFolders(many);
  Check(folders.read.size() == kMaxMods && folders.read.front() == "alex.m00" && folders.read.back() == "alex.m63", "the first 64 by name are read");
  Check(folders.skipped.size() == 1 && folders.skipped[0].reason.find("36 are not") != std::string::npos, "the others are counted: " + std::to_string(folders.skipped.size()));
  std::vector<std::string> odd(40, "Bad");
  folders = SelectModFolders(odd, true);
  Check(folders.skipped.size() == kMaxSkippedModFolders + 2, "16 bad names are listed, then one line for the rest, then the cut: " + std::to_string(folders.skipped.size()));
  Check(folders.skipped[kMaxSkippedModFolders].reason == "24 more folders are skipped for their names", "the rest are counted: " + folders.skipped[kMaxSkippedModFolders].reason);
  Check(folders.skipped.back().reason.find("more than 1024 entries") != std::string::npos, "a cut listing is said");
  folders = SelectModFolders({"alex.a\xff"});
  Check(folders.read.empty() && folders.skipped.size() == 1, "a name that is not UTF-8 is skipped, not read");

  for (const ModKind kind : {ModKind::kPanel, ModKind::kSidebarWidget, ModKind::kStartPage, ModKind::kPage}) {
    const std::string name(ModKindName(kind));
    Check(ModKindFromName(name) == kind, name + " is a kind by its name");
  }
  Check(!ModKindFromName("") && !ModKindFromName("Panel") && !ModKindFromName("sidebar") && !ModKindFromName("page "), "other words are no kind");
  Equal(std::string(ModKindName(ModKind::kPanel)) + "," + std::string(ModKindName(ModKind::kSidebarWidget)) + "," + std::string(ModKindName(ModKind::kStartPage)) + "," +
            std::string(ModKindName(ModKind::kPage)),
        "panel,sidebar_widget,start_page,page", "the kinds' names");
  Equal(std::string(ModProblemCodeName(ModProblemCode::kManifest)) + " " + std::string(ModProblemCodeName(ModProblemCode::kId)) + " " + std::string(ModProblemCodeName(ModProblemCode::kEntry)) +
            " " + std::string(ModProblemCodeName(ModProblemCode::kPermission)) + " " + std::string(ModProblemCodeName(ModProblemCode::kRefusedKey)) + " " +
            std::string(ModProblemCodeName(ModProblemCode::kFiles)) + " " + std::string(ModProblemCodeName(ModProblemCode::kHistory)),
        "MANIFEST ID ENTRY PERMISSION REFUSED_KEY FILES HISTORY", "the problem codes' names");
}

// ---- A good mod ----

void GoodMod() {
  const ModReading reading = Base().Read();
  Check(reading.ok && reading.item && reading.manifest && !reading.needs_newer, "the base mod reads: " + Dump(reading.problems));
  Check(reading.problems.empty() && reading.more_problems == 0 && !reading.HasErrors(), "the base mod has no problem, not even a warning: " + Dump(reading.problems));
  if (!reading.manifest) return;
  const ModManifest& m = *reading.manifest;
  Equal(m.name, "Pomodoro", "name");
  Equal(m.version, "0.1.0", "version");
  Equal(m.description, "A timer in a side panel.", "description");
  Equal(m.id, "alex.pomodoro", "id");
  Check(m.v == 1, "v");
  Check((m.kinds == std::vector<ModKind>{ModKind::kPanel, ModKind::kSidebarWidget, ModKind::kStartPage, ModKind::kPage}), "kinds, in the order of the enum");
  Check(m.panel && m.panel->title == "Pomodoro" && m.panel->icon == "icons/timer.svg", "the panel entry");
  Check(m.widgets.size() == 1 && m.widgets[0].id == "timer" && m.widgets[0].title == "Pomodoro" && m.widgets[0].click == ModWidgetClick::kPanel && m.widgets[0].open.empty(),
        "the widget entry");
  Check(m.start_page && m.start_page->path == "start.html" && m.start_page->title.empty(), "the start page entry");
  Check(m.pages.size() == 1 && m.pages[0].id == "stats" && m.pages[0].path == "stats.html" && m.pages[0].title == "Focus stats", "the page entry");
  Equal(m.permissions, {"crescent", "sidePanel", "storage", "alarms"}, "permissions, with crescent, in the order written");
  Equal(m.crescent_permissions, {"spaces.read", "spaces.switch", "widgets"}, "crescent.permissions");
  Equal(m.crescent_optional_permissions, {"pins.read"}, "crescent.optional_permissions");
  Check(m.host_permissions.empty() && m.optional_permissions.empty() && m.optional_host_permissions.empty() && m.history_hosts.empty() && m.content_scripts.empty(),
        "the lists that are not written are empty");
  Equal(m.side_panel_path, "panel.html", "side_panel.default_path");
  std::vector<std::string> refs;
  for (const ModFileRef& ref : m.file_refs) refs.push_back(ref.key + "=" + ref.path);
  Equal(refs,
        {"side_panel.default_path=panel.html", "background.service_worker=worker.js", "crescent.entries.panel.icon=icons/timer.svg", "crescent.entries.start_page.path=start.html",
         "crescent.entries.page[0].path=stats.html"},
        "the files the manifest names");
  Check(reading.hash.size() == 64 && reading.hash == CodeItemHash(*reading.item), "the hash is the item's");
  Check(reading.hidden_files == 0, "no hidden file");
  Check(reading.item->kind == CodeKind::kMod && reading.item->id == "alex.pomodoro" && reading.item->files.size() == 6, "the item: a mod, its id, six files");
  for (const CodeFile& file : reading.item->files) Check(!file.exec, file.path + " is never run");

  // Optional things, written out.
  const std::string full = With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["pins.read"], "history_hosts": ["youtube.com", "www.youtube.com"])");
  Check(Base(full).Read().ok, "history_hosts with no history permission only warns");
  // Every key of a widget's click.
  const std::string open = With(R"("on_click": "panel")", R"("on_click": { "open": "https://example.com/timer" })");
  const ModReading opened = Base(open).Read();
  Check(opened.ok && opened.manifest->widgets[0].click == ModWidgetClick::kOpen && opened.manifest->widgets[0].open == "https://example.com/timer", "on_click can open an address");
  const ModReading event = Base(With(R"(, "on_click": "panel")", "")).Read();
  Check(event.ok && event.manifest->widgets[0].click == ModWidgetClick::kEvent, "no on_click is an event");
  Check(Base(With(R"("on_click": "panel")", R"("on_click": "event")")).Read().ok, "on_click can be \"event\"");
  // Names with an accent, and an emoji with its variation selector, are plain text.
  Check(Base(With("\"name\": \"Pomodoro\"", "\"name\": \"Pomodor\xc3\xb3 \xe2\x9d\xa4\xef\xb8\x8f\"")).Read().ok, "a name may have an accent and an emoji");
  // A leading slash names the same file.
  Check(Base(With(R"("default_path": "panel.html")", R"("default_path": "/panel.html")")).Read().ok, "a file may be written with a leading slash");
  // A page is opened by its address: a name that is another file's there is refused, also when the file is there. A % that is only a % is not.
  const auto named = [](const std::string& key, const std::string& before, const std::string& name) {
    Dir dir = Base(With("\"" + key + "\": \"" + before + "\"", "\"" + key + "\": \"" + name + "\""));
    dir.files[name] = "x";
    return dir.Read();
  };
  for (const char* name : {"stats#daily.html", "stats?daily.html", "stats%41.html", "stats%2f.html"}) {
    Refused(named("path", "stats.html", name), ModProblemCode::kEntry, "crescent.entries.page[0].path", "its address would name another file", name);
    Refused(named("default_path", "panel.html", name), ModProblemCode::kEntry, "side_panel.default_path", "its address would name another file", name);
  }
  Refused(named("service_worker", "worker.js", "a#b.js"), ModProblemCode::kEntry, "background.service_worker", "its address would name another file", "a worker");
  Check(named("path", "stats.html", "100% mine.html").ok && named("path", "stats.html", "100%.html").ok, "a % of its own is allowed");
  Check(named("icon", "icons/timer.svg", "icons/a#b.svg").ok, "and an icon, which is read as a file, may have a #");
  // The order kinds are written in does not matter.
  const ModReading shuffled = Base(With(R"("kinds": ["panel", "sidebar_widget", "start_page", "page"])", R"("kinds": ["page", "start_page", "sidebar_widget", "panel"])")).Read();
  Check(shuffled.ok && shuffled.manifest->kinds == m.kinds, "kinds are kept in the order of the enum");
  Check(shuffled.hash != reading.hash, "but the manifest's text is another file, so the hash is another");
  // A repeated entry of a list is kept once.
  const ModReading twice = Base(With(R"("alarms"])", R"("alarms", "storage", "crescent"])")).Read();
  Check(twice.ok && twice.manifest->permissions.size() == 4, "a repeated permission is kept once");
}

// ---- Every refusal ----

struct Case {
  const char* what;
  std::string manifest;
  ModProblemCode code;
  const char* key;
  const char* part;
};

void Refusals() {
  const std::vector<Case> cases = {
      // MANIFEST
      {"manifest_version 2", With("\"manifest_version\": 3", "\"manifest_version\": 2"), ModProblemCode::kManifest, "manifest_version", "must be 3"},
      {"manifest_version text", With("\"manifest_version\": 3", "\"manifest_version\": \"3\""), ModProblemCode::kManifest, "manifest_version", "must be 3"},
      {"manifest_version 3.0", With("\"manifest_version\": 3", "\"manifest_version\": 3.0"), ModProblemCode::kManifest, "manifest_version", "must be 3"},
      {"no manifest_version", With("  \"manifest_version\": 3,\n", ""), ModProblemCode::kManifest, "manifest_version", "is missing"},
      {"name a number", With("\"name\": \"Pomodoro\",", "\"name\": 5,"), ModProblemCode::kManifest, "name", "must be text, not a number"},
      {"no name", With("  \"name\": \"Pomodoro\",\n", ""), ModProblemCode::kManifest, "name", "is missing"},
      {"name empty", With("\"name\": \"Pomodoro\"", "\"name\": \"\""), ModProblemCode::kManifest, "name", "is empty"},
      {"name spaces", With("\"name\": \"Pomodoro\"", "\"name\": \"   \""), ModProblemCode::kManifest, "name", "is empty"},
      {"name null", With("\"name\": \"Pomodoro\"", "\"name\": null"), ModProblemCode::kManifest, "name", "not null"},
      {"name with a bell", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\\u0007doro\""), ModProblemCode::kManifest, "name", "control character"},
      {"name with a line break", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\\ndoro\""), ModProblemCode::kManifest, "name", "control character"},
      {"name with a right-to-left override", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\\u202edoro\""), ModProblemCode::kManifest, "name", "does not show"},
      {"name with a zero-width space", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\\u200bdoro\""), ModProblemCode::kManifest, "name", "does not show"},
      {"name too long", With("\"name\": \"Pomodoro\"", "\"name\": \"" + std::string(201, 'a') + "\""), ModProblemCode::kManifest, "name", "longer than 200"},
      {"no version", With("  \"version\": \"0.1.0\",\n", ""), ModProblemCode::kManifest, "version", "is missing"},
      {"version a number", With("\"version\": \"0.1.0\"", "\"version\": 1"), ModProblemCode::kManifest, "version", "must be text"},
      {"version five numbers", With("\"version\": \"0.1.0\"", "\"version\": \"1.2.3.4.5\""), ModProblemCode::kManifest, "version", "one to four numbers"},
      {"version leading zero", With("\"version\": \"0.1.0\"", "\"version\": \"01.2\""), ModProblemCode::kManifest, "version", "one to four numbers"},
      {"version empty part", With("\"version\": \"0.1.0\"", "\"version\": \"1..2\""), ModProblemCode::kManifest, "version", "one to four numbers"},
      {"version too big", With("\"version\": \"0.1.0\"", "\"version\": \"1.65536\""), ModProblemCode::kManifest, "version", "one to four numbers"},
      {"version letters", With("\"version\": \"0.1.0\"", "\"version\": \"1.0-beta\""), ModProblemCode::kManifest, "version", "one to four numbers"},
      {"version empty", With("\"version\": \"0.1.0\"", "\"version\": \"\""), ModProblemCode::kManifest, "version", "is empty"},
      {"description a list", With("\"description\": \"A timer in a side panel.\"", "\"description\": []"), ModProblemCode::kManifest, "description", "must be text"},
      {"description too long", With("\"description\": \"A timer in a side panel.\"", "\"description\": \"" + std::string(401, 'd') + "\""), ModProblemCode::kManifest, "description",
       "longer than 400"},
      {"no crescent key", With("\"crescent\": {", "\"not_crescent\": {"), ModProblemCode::kManifest, "crescent", "not a mod"},
      {"an unknown key of crescent", With("\"v\": 1,", "\"v\": 1, \"extra\": true,"), ModProblemCode::kManifest, "crescent.extra", "is not a key of version 1"},
      {"side_panel a list", With("\"side_panel\": { \"default_path\": \"panel.html\" }", "\"side_panel\": []"), ModProblemCode::kManifest, "side_panel", "must be an object"},
      {"background a text", With("\"background\": { \"service_worker\": \"worker.js\" }", "\"background\": \"worker.js\""), ModProblemCode::kManifest, "background", "must be an object"},
      {"content_scripts an object", With("\"side_panel\"", "\"content_scripts\": {}, \"side_panel\""), ModProblemCode::kManifest, "content_scripts", "must be a list"},
      {"a content script a text", With("\"side_panel\"", "\"content_scripts\": [\"a.js\"], \"side_panel\""), ModProblemCode::kManifest, "content_scripts[0]", "must be an object"},
      {"a content script with no matches", With("\"side_panel\"", "\"content_scripts\": [{}], \"side_panel\""), ModProblemCode::kManifest, "content_scripts[0].matches", "is missing"},
      {"a content script with empty matches", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": []}], \"side_panel\""), ModProblemCode::kManifest,
       "content_scripts[0].matches", "run nowhere"},
      {"a content script's bad world",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"world\": \"isolated\"}], \"side_panel\""), ModProblemCode::kManifest,
       "content_scripts[0].world", "\"ISOLATED\" or \"MAIN\""},
      {"a content script's bad run_at",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"run_at\": \"start\"}], \"side_panel\""), ModProblemCode::kManifest,
       "content_scripts[0].run_at", "document_start"},
      {"a content script's all_frames a text",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"all_frames\": \"yes\"}], \"side_panel\""), ModProblemCode::kManifest,
       "content_scripts[0].all_frames", "true or false"},
      {"a content script's match_about_blank of true", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_about_blank\": true}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_about_blank", "not allowed in a mod"},
      {"a content script's match_about_blank of false", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_about_blank\": false}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_about_blank", "not allowed in a mod"},
      {"a content script's match_about_blank of 1", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_about_blank\": 1}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_about_blank", "not allowed in a mod"},
      {"a content script's match_origin_as_fallback of true", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_origin_as_fallback\": true}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_origin_as_fallback", "not allowed in a mod"},
      {"a content script's match_origin_as_fallback of false", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_origin_as_fallback\": false}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_origin_as_fallback", "not allowed in a mod"},
      {"a content script's match_origin_as_fallback of a text", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"match_origin_as_fallback\": \"x\"}], \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_scripts[0].match_origin_as_fallback", "not allowed in a mod"},
      {"a content script's matches a text",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": \"https://a.com/*\"}], \"side_panel\""), ModProblemCode::kManifest, "content_scripts[0].matches", "must be a list"},
      {"a content script's js has a number",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"js\": [1]}], \"side_panel\""), ModProblemCode::kEntry, "content_scripts[0].js[0]",
       "must be text"},
      {"a content script's js is missing",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"js\": [\"gone.js\"]}], \"side_panel\""), ModProblemCode::kEntry, "content_scripts[0].js[0]",
       "not one of the mod's files"},
      {"a content script's css goes up",
       With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"css\": [\"../a.css\"]}], \"side_panel\""), ModProblemCode::kEntry, "content_scripts[0].css[0]",
       "goes up"},
      {"content_security_policy a text", With("\"side_panel\"", "\"content_security_policy\": \"script-src 'self'\", \"side_panel\""), ModProblemCode::kManifest,
       "content_security_policy", "must be an object"},
      {"extension_pages a number", With("\"side_panel\"", "\"content_security_policy\": {\"extension_pages\": 1}, \"side_panel\""), ModProblemCode::kManifest,
       "content_security_policy.extension_pages", "must be text"},
      // ID
      {"no v", With("    \"v\": 1,\n", ""), ModProblemCode::kId, "crescent.v", "is missing"},
      {"v a text", With("\"v\": 1", "\"v\": \"1\""), ModProblemCode::kId, "crescent.v", "whole number"},
      {"v 0", With("\"v\": 1", "\"v\": 0"), ModProblemCode::kId, "crescent.v", "whole number"},
      {"v 1.0", With("\"v\": 1", "\"v\": 1.0"), ModProblemCode::kId, "crescent.v", "whole number"},
      {"v negative", With("\"v\": 1", "\"v\": -1"), ModProblemCode::kId, "crescent.v", "whole number"},
      {"no id", With("    \"id\": \"alex.pomodoro\",\n", ""), ModProblemCode::kId, "crescent.id", "is missing"},
      {"id a number", With("\"id\": \"alex.pomodoro\"", "\"id\": 7"), ModProblemCode::kId, "crescent.id", "must be text"},
      {"id with one part", With("\"id\": \"alex.pomodoro\"", "\"id\": \"pomodoro\""), ModProblemCode::kId, "crescent.id", "not a mod id"},
      {"id with capitals", With("\"id\": \"alex.pomodoro\"", "\"id\": \"Alex.pomodoro\""), ModProblemCode::kId, "crescent.id", "not a mod id"},
      {"id with a part of 33", With("\"id\": \"alex.pomodoro\"", "\"id\": \"alex." + std::string(33, 'a') + "\""), ModProblemCode::kId, "crescent.id", "not a mod id"},
      {"id is not the folder's", With("\"id\": \"alex.pomodoro\"", "\"id\": \"alex.other\""), ModProblemCode::kId, "crescent.id", "must be the name of the mod's folder"},
      {"id with a zero-width space", With("\"id\": \"alex.pomodoro\"", "\"id\": \"alex.pomo\\u200bdoro\""), ModProblemCode::kId, "crescent.id", "invisible"},
      // ENTRY: kinds
      {"kinds a text", With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": \"panel\""), ModProblemCode::kEntry, "crescent.kinds", "must be a list"},
      {"an unknown kind", With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\", \"theme\"]"),
       ModProblemCode::kEntry, "crescent.kinds[4]", "must be one of panel"},
      {"a kind that is a number", With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", 3]"),
       ModProblemCode::kEntry, "crescent.kinds[3]", "must be one of panel"},
      {"a kind twice", With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\", \"panel\"]"),
       ModProblemCode::kEntry, "crescent.kinds[4]", "a second time"},
      {"a kind without its entry", With("      \"start_page\": { \"path\": \"start.html\" },\n", ""), ModProblemCode::kEntry, "crescent.entries.start_page", "has to be there"},
      {"an entry without its kind", With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": [\"panel\", \"sidebar_widget\", \"page\"]"),
       ModProblemCode::kEntry, "crescent.kinds", "has to name start_page"},
      {"an unknown entry", With("      \"start_page\":", "      \"theme\": {},\n      \"start_page\":"), ModProblemCode::kEntry, "crescent.entries.theme", "is not a kind"},
      // ENTRY: the panel
      {"panel a text", With("\"panel\": { \"title\": \"Pomodoro\", \"icon\": \"icons/timer.svg\" }", "\"panel\": \"Pomodoro\""), ModProblemCode::kEntry, "crescent.entries.panel",
       "must be an object"},
      {"panel with no title", With("\"title\": \"Pomodoro\", \"icon\"", "\"icon\""), ModProblemCode::kEntry, "crescent.entries.panel.title", "is missing"},
      {"panel title too long", With("\"panel\": { \"title\": \"Pomodoro\"", "\"panel\": { \"title\": \"" + std::string(101, 't') + "\""), ModProblemCode::kEntry,
       "crescent.entries.panel.title", "longer than 100"},
      {"panel icon is a text file", With("\"icon\": \"icons/timer.svg\"", "\"icon\": \"icons/timer.txt\""), ModProblemCode::kEntry, "crescent.entries.panel.icon", ".svg or .png"},
      {"panel icon is hidden", With("\"icon\": \"icons/timer.svg\"", "\"icon\": \".timer.svg\""), ModProblemCode::kEntry, "crescent.entries.panel.icon", "starts with a dot"},
      {"panel icon is not there", With("\"icon\": \"icons/timer.svg\"", "\"icon\": \"icons/other.svg\""), ModProblemCode::kEntry, "crescent.entries.panel.icon",
       "not one of the mod's files"},
      {"panel with an unknown key", With("\"title\": \"Pomodoro\", \"icon\"", "\"title\": \"Pomodoro\", \"color\": 1, \"icon\""), ModProblemCode::kEntry, "crescent.entries.panel.color",
       "is not a key"},
      {"panel without side_panel", With("  \"side_panel\": { \"default_path\": \"panel.html\" },\n", ""), ModProblemCode::kEntry, "side_panel.default_path", "has to name the panel's page"},
      {"panel without sidePanel", With("\"sidePanel\", ", ""), ModProblemCode::kEntry, "permissions", "\"sidePanel\""},
      {"side_panel page is not there", With("\"default_path\": \"panel.html\"", "\"default_path\": \"other.html\""), ModProblemCode::kEntry, "side_panel.default_path",
       "not one of the mod's files"},
      // ENTRY: widgets
      {"widgets an object", With("\"sidebar_widget\": [{ \"id\": \"timer\", \"title\": \"Pomodoro\", \"on_click\": \"panel\" }]", "\"sidebar_widget\": {}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget", "must be a list"},
      {"no widgets", With("\"sidebar_widget\": [{ \"id\": \"timer\", \"title\": \"Pomodoro\", \"on_click\": \"panel\" }]", "\"sidebar_widget\": []"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget", "1 to 8 widgets"},
      {"a widget a text", With("{ \"id\": \"timer\", \"title\": \"Pomodoro\", \"on_click\": \"panel\" }", "\"timer\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0]",
       "must be an object"},
      {"a widget with no id", With("\"id\": \"timer\", ", ""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].id", "is missing"},
      {"a widget id with capitals", With("\"id\": \"timer\"", "\"id\": \"Timer\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].id", "1 to 32 of a-z"},
      {"a widget id with a dot", With("\"id\": \"timer\"", "\"id\": \"a.b\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].id", "1 to 32 of a-z"},
      {"a widget id of 33", With("\"id\": \"timer\"", "\"id\": \"" + std::string(33, 'a') + "\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].id", "longer than 32"},
      {"a widget id used twice",
       With("[{ \"id\": \"timer\", \"title\": \"Pomodoro\", \"on_click\": \"panel\" }]",
            "[{ \"id\": \"timer\", \"title\": \"Pomodoro\" }, { \"id\": \"timer\", \"title\": \"Two\" }]"),
       ModProblemCode::kEntry, "crescent.entries.sidebar_widget[1].id", "used by another widget"},
      {"a widget with no title", With("\"title\": \"Pomodoro\", \"on_click\"", "\"on_click\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].title", "is missing"},
      {"a widget with an unknown key", With("\"on_click\": \"panel\"", "\"on_click\": \"panel\", \"size\": 1"), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].size",
       "is not a key"},
      {"on_click unknown", With("\"on_click\": \"panel\"", "\"on_click\": \"open\""), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].on_click", "\"event\", \"panel\""},
      {"on_click a number", With("\"on_click\": \"panel\"", "\"on_click\": 1"), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].on_click", "\"event\", \"panel\""},
      {"on_click an object without open", With("\"on_click\": \"panel\"", "\"on_click\": {}"), ModProblemCode::kEntry, "crescent.entries.sidebar_widget[0].on_click", "{\"open\""},
      {"on_click an object with two keys", With("\"on_click\": \"panel\"", "\"on_click\": {\"open\": \"https://a.com/\", \"x\": 1}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget[0].on_click", "{\"open\""},
      {"on_click open a script", With("\"on_click\": \"panel\"", "\"on_click\": {\"open\": \"javascript:alert(1)\"}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget[0].on_click.open", "an https address"},
      {"on_click open http", With("\"on_click\": \"panel\"", "\"on_click\": {\"open\": \"http://a.com/\"}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget[0].on_click.open", "an https address"},
      {"on_click open a file", With("\"on_click\": \"panel\"", "\"on_click\": {\"open\": \"file:///etc/passwd\"}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget[0].on_click.open", "an https address"},
      {"on_click open too long", With("\"on_click\": \"panel\"", "\"on_click\": {\"open\": \"https://a.com/" + std::string(2100, 'a') + "\"}"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget[0].on_click.open", "2048"},
      {"on_click panel with no panel",
       With("\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", "\"kinds\": [\"sidebar_widget\", \"start_page\", \"page\"]"), ModProblemCode::kEntry,
       "crescent.entries.sidebar_widget", "does not name panel"},
      // ENTRY: the start page and the pages
      {"start page a list", With("\"start_page\": { \"path\": \"start.html\" }", "\"start_page\": []"), ModProblemCode::kEntry, "crescent.entries.start_page", "must be an object"},
      {"start page with no path", With("\"start_page\": { \"path\": \"start.html\" }", "\"start_page\": {}"), ModProblemCode::kEntry, "crescent.entries.start_page.path", "is missing"},
      {"start page that is not html", With("\"path\": \"start.html\"", "\"path\": \"start.js\""), ModProblemCode::kEntry, "crescent.entries.start_page.path", ".html"},
      {"start page that goes up", With("\"path\": \"start.html\"", "\"path\": \"../start.html\""), ModProblemCode::kEntry, "crescent.entries.start_page.path", "goes up"},
      {"start page with a backslash", With("\"path\": \"start.html\"", "\"path\": \"a\\\\start.html\""), ModProblemCode::kEntry, "crescent.entries.start_page.path", "backslash"},
      {"start page with a ? in its name", With("\"path\": \"start.html\"", "\"path\": \"start?a.html\""), ModProblemCode::kEntry, "crescent.entries.start_page.path",
       "name another file"},
      {"start page that is not there", With("\"path\": \"start.html\"", "\"path\": \"nostart.html\""), ModProblemCode::kEntry, "crescent.entries.start_page.path",
       "not one of the mod's files"},
      {"start page with a long title", With("\"path\": \"start.html\"", "\"path\": \"start.html\", \"title\": \"" + std::string(101, 't') + "\""), ModProblemCode::kEntry,
       "crescent.entries.start_page.title", "longer than 100"},
      {"start page with an unknown key", With("\"path\": \"start.html\"", "\"path\": \"start.html\", \"icon\": \"x\""), ModProblemCode::kEntry, "crescent.entries.start_page.icon",
       "is not a key"},
      {"pages an object", With("\"page\": [{ \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"Focus stats\" }]", "\"page\": {}"), ModProblemCode::kEntry,
       "crescent.entries.page", "must be a list"},
      {"no pages", With("\"page\": [{ \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"Focus stats\" }]", "\"page\": []"), ModProblemCode::kEntry, "crescent.entries.page",
       "1 to 16 pages"},
      {"a page with no id", With("\"id\": \"stats\", ", ""), ModProblemCode::kEntry, "crescent.entries.page[0].id", "is missing"},
      {"a page id with a space", With("\"id\": \"stats\"", "\"id\": \"my stats\""), ModProblemCode::kEntry, "crescent.entries.page[0].id", "1 to 32 of a-z"},
      {"a page id twice",
       With("[{ \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"Focus stats\" }]",
            "[{ \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"A\" }, { \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"B\" }]"),
       ModProblemCode::kEntry, "crescent.entries.page[1].id", "used by another page"},
      {"a page with no path", With("\"path\": \"stats.html\", ", ""), ModProblemCode::kEntry, "crescent.entries.page[0].path", "is missing"},
      {"a page that is not html", With("\"path\": \"stats.html\"", "\"path\": \"stats.txt\""), ModProblemCode::kEntry, "crescent.entries.page[0].path", ".html"},
      {"a page that is not there", With("\"path\": \"stats.html\"", "\"path\": \"nostats.html\""), ModProblemCode::kEntry, "crescent.entries.page[0].path", "not one of the mod's files"},
      {"a page with no title", With(", \"title\": \"Focus stats\"", ""), ModProblemCode::kEntry, "crescent.entries.page[0].title", "is missing"},
      {"a page with an unknown key", With("\"title\": \"Focus stats\"", "\"title\": \"Focus stats\", \"pin\": true"), ModProblemCode::kEntry, "crescent.entries.page[0].pin", "is not a key"},
      {"the service worker is not there", With("\"service_worker\": \"worker.js\"", "\"service_worker\": \"other.js\""), ModProblemCode::kEntry, "background.service_worker",
       "not one of the mod's files"},
      {"the service worker a number", With("\"service_worker\": \"worker.js\"", "\"service_worker\": 1"), ModProblemCode::kEntry, "background.service_worker", "must be text"},
      {"the popup is not there", With("\"side_panel\"", "\"action\": {\"default_popup\": \"popup.html\"}, \"side_panel\""), ModProblemCode::kEntry, "action.default_popup",
       "not one of the mod's files"},
      {"the options page is not there", With("\"side_panel\"", "\"options_ui\": {\"page\": \"options.html\"}, \"side_panel\""), ModProblemCode::kEntry, "options_ui.page",
       "not one of the mod's files"},
      {"the old options page is not there", With("\"side_panel\"", "\"options_page\": \"options.html\", \"side_panel\""), ModProblemCode::kEntry, "options_page",
       "not one of the mod's files"},
      // PERMISSION
      {"permissions without crescent", With("\"crescent\", \"sidePanel\"", "\"sidePanel\""), ModProblemCode::kPermission, "permissions", "must hold \"crescent\""},
      {"crescent only in optional_permissions",
       With("\"permissions\": [\"crescent\", \"sidePanel\", \"storage\", \"alarms\"]", "\"permissions\": [\"sidePanel\"], \"optional_permissions\": [\"crescent\"]"),
       ModProblemCode::kPermission, "permissions", "must hold \"crescent\""},
      {"crescent in optional_permissions too",
       With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"crescent\"]"), ModProblemCode::kPermission, "optional_permissions", "may not hold \"crescent\""},
      {"permissions a text", With("\"permissions\": [\"crescent\", \"sidePanel\", \"storage\", \"alarms\"]", "\"permissions\": \"crescent\""), ModProblemCode::kPermission, "permissions",
       "must be a list"},
      {"a permission a number", With("\"storage\"", "5"), ModProblemCode::kPermission, "permissions[2]", "must be text"},
      {"a permission empty", With("\"storage\"", "\"\""), ModProblemCode::kPermission, "permissions[2]", "1 to 512 bytes"},
      {"a host pattern in permissions", With("\"storage\"", "\"https://a.com/*\""), ModProblemCode::kPermission, "permissions[2]", "host_permissions"},
      {"all_urls in permissions", With("\"storage\"", "\"<all_urls>\""), ModProblemCode::kPermission, "permissions[2]", "host_permissions"},
      {"a host pattern in optional_permissions", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"*://a.com/*\"]"), ModProblemCode::kPermission,
       "optional_permissions[0]", "optional_host_permissions"},
      {"a permission with a space", With("\"storage\"", "\"stor age\""), ModProblemCode::kPermission, "permissions[2]", "not the name of a permission"},
      {"a permission that starts with a digit", With("\"storage\"", "\"1storage\""), ModProblemCode::kPermission, "permissions[2]", "not the name of a permission"},
      {"a permission with a dot", With("\"storage\"", "\"spaces.read\""), ModProblemCode::kPermission, "permissions[2]", "not the name of a permission"},
      {"crescent.permissions a text", With("\"permissions\": [\"spaces.read\", \"spaces.switch\", \"widgets\"]", "\"permissions\": \"spaces.read\""), ModProblemCode::kPermission,
       "crescent.permissions", "must be a list"},
      {"an unknown crescent permission", With("\"spaces.read\"", "\"spaces.hide\""), ModProblemCode::kPermission, "crescent.permissions[0]", "does not know"},
      {"the table is listed with an unknown permission", With("\"spaces.read\"", "\"nothing\""), ModProblemCode::kPermission, "crescent.permissions[0]", "history.search"},
      {"a crescent permission with capitals", With("\"spaces.read\"", "\"Spaces.read\""), ModProblemCode::kPermission, "crescent.permissions[0]", "does not know"},
      {"history.visited asked in the open", With("\"widgets\"]", "\"widgets\", \"history.visited\"], \"history_hosts\": [\"youtube.com\"]"), ModProblemCode::kPermission,
       "crescent.permissions[3]", "can only be asked for later"},
      {"history.search asked in the open", With("\"widgets\"]", "\"widgets\", \"history.search\"], \"history_hosts\": [\"youtube.com\"]"), ModProblemCode::kPermission,
       "crescent.permissions[3]", "can only be asked for later"},
      {"a permission in both lists", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"spaces.read\"]"), ModProblemCode::kPermission,
       "crescent.optional_permissions", "also in crescent.permissions"},
      {"an unknown optional permission", With("\"pins.read\"", "\"pins.erase\""), ModProblemCode::kPermission, "crescent.optional_permissions[0]", "does not know"},
      // REFUSED_KEY
      {"chrome_url_overrides", With("\"side_panel\"", "\"chrome_url_overrides\": {\"newtab\": \"start.html\"}, \"side_panel\""), ModProblemCode::kRefusedKey, "chrome_url_overrides",
       "start page slot"},
      {"externally_connectable", With("\"side_panel\"", "\"externally_connectable\": {\"matches\": [\"https://a.com/*\"]}, \"side_panel\""), ModProblemCode::kRefusedKey,
       "externally_connectable", "not allowed in a mod"},
      {"update_url", With("\"side_panel\"", "\"update_url\": \"https://a.com/u.xml\", \"side_panel\""), ModProblemCode::kRefusedKey, "update_url", "from its folder"},
      {"key", With("\"side_panel\"", "\"key\": \"MIIB\", \"side_panel\""), ModProblemCode::kRefusedKey, "key", "its own key"},
      {"oauth2", With("\"side_panel\"", "\"oauth2\": {\"client_id\": \"x\"}, \"side_panel\""), ModProblemCode::kRefusedKey, "oauth2", "sign in"},
      {"sandbox", With("\"side_panel\"", "\"sandbox\": {\"pages\": [\"s.html\"]}, \"side_panel\""), ModProblemCode::kRefusedKey, "sandbox", "eval"},
      {"nativeMessaging", With("\"storage\"", "\"nativeMessaging\""), ModProblemCode::kRefusedKey, "permissions[2]", "may not have"},
      {"debugger", With("\"storage\"", "\"debugger\""), ModProblemCode::kRefusedKey, "permissions[2]", "may not have"},
      {"nativeMessaging, optional", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"nativeMessaging\"]"), ModProblemCode::kRefusedKey, "optional_permissions[0]",
       "may not have"},
      {"debugger, optional", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"debugger\"]"), ModProblemCode::kRefusedKey, "optional_permissions[0]", "may not have"},
      {"windows", With("\"storage\"", "\"windows\""), ModProblemCode::kPermission, "permissions[2]", "Chromium treats \"windows\" as \"tabs\""},
      {"windows, optional", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"windows\"]"), ModProblemCode::kPermission, "optional_permissions[0]", "Chromium treats \"windows\" as \"tabs\""},
      {"an unlisted permission: management", With("\"storage\"", "\"management\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: history", With("\"storage\"", "\"history\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: downloads", With("\"storage\"", "\"downloads\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: bookmarks", With("\"storage\"", "\"bookmarks\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: cookies", With("\"storage\"", "\"cookies\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: webNavigation", With("\"storage\"", "\"webNavigation\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: proxy", With("\"storage\"", "\"proxy\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: tabCapture", With("\"storage\"", "\"tabCapture\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: webRequestBlocking", With("\"storage\"", "\"webRequestBlocking\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: webRequestAuthProvider", With("\"storage\"", "\"webRequestAuthProvider\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: declarativeNetRequestFeedback", With("\"storage\"", "\"declarativeNetRequestFeedback\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: Tabs", With("\"storage\"", "\"Tabs\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission: TABS", With("\"storage\"", "\"TABS\""), ModProblemCode::kPermission, "permissions[2]", "not available to mods yet"},
      {"an unlisted permission, optional", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"management\"]"), ModProblemCode::kPermission, "optional_permissions[0]", "not available to mods yet"},
      {"a remote script", With("\"side_panel\"", "\"content_security_policy\": {\"extension_pages\": \"script-src 'self' https://cdn.example.com\"}, \"side_panel\""),
       ModProblemCode::kRefusedKey, "content_security_policy.extension_pages", "https://cdn.example.com"},
      {"eval", With("\"side_panel\"", "\"content_security_policy\": {\"extension_pages\": \"script-src 'self' 'unsafe-eval'\"}, \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_security_policy.extension_pages", "'unsafe-eval'"},
      {"a sandbox policy", With("\"side_panel\"", "\"content_security_policy\": {\"sandbox\": \"sandbox allow-scripts\"}, \"side_panel\""), ModProblemCode::kRefusedKey,
       "content_security_policy.sandbox", "eval"},
      {"a policy that is not extension_pages", With("\"side_panel\"", "\"content_security_policy\": {\"extension_pages\": \"script-src 'self'\", \"other\": \"x\"}, \"side_panel\""),
       ModProblemCode::kManifest, "content_security_policy.other", "the only one is extension_pages"},
      // HISTORY
      {"history_hosts a text", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"pins.read\"], \"history_hosts\": \"youtube.com\""),
       ModProblemCode::kHistory, "crescent.history_hosts", "must be a list"},
      {"history_hosts of *", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"*\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "\"*\" is not allowed"},
      {"history_hosts of a wildcard host", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"*.youtube.com\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "wildcard"},
      {"history_hosts of an address", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"https://youtube.com/\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "not a host name"},
      {"history_hosts of an ip", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"10.0.0.1\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "address of the internet"},
      {"history_hosts of one word", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"localhost\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "at least two parts"},
      {"history_hosts with capitals", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"YouTube.com\"]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "small letters"},
      {"history_hosts a number", With("\"optional_permissions\": [\"pins.read\"]", "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [1]"),
       ModProblemCode::kHistory, "crescent.history_hosts[0]", "must be text"},
  };
  for (const Case& each : cases) Refused(Base(each.manifest).Read(), each.code, each.key, each.part, each.what);
}


// ---- Text that is not a manifest ----

void NotJson() {
  const std::vector<std::pair<std::string, std::string>> texts = {
      {"empty", ""},
      {"an open brace", "{"},
      {"a list", "[]"},
      {"null", "null"},
      {"a number", "7"},
      {"a comment before", "// a mod\n" + kBase},
      {"a block comment", "/* a mod */" + kBase},
      {"a comma after the last member", With("\"alarms\"]", "\"alarms\"],").substr(0, With("\"alarms\"]", "\"alarms\"],").rfind('}')) + ",}\n"},
      {"text after the closing brace", kBase + "x"},
      {"a second object", kBase + kBase},
      {"a repeated key", With("\"manifest_version\": 3,", "\"manifest_version\": 3, \"name\": \"x\",")},
      {"a repeated key in crescent", With("\"v\": 1,", "\"v\": 1, \"v\": 1,")},
      {"a byte that is not UTF-8", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\xff\"")},
      {"a NUL byte", With("\"name\": \"Pomodoro\"", std::string("\"name\": \"Pomo\0doro\"", 20))},
      {"a raw line break in a string", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\ndoro\"")},
      {"a lone surrogate", With("\"name\": \"Pomodoro\"", "\"name\": \"Pomo\\ud800\"")},
      {"a number with a leading zero", With("\"v\": 1", "\"v\": 01")},
      {"single quotes", "{'manifest_version': 3}"},
      {"nested too deep", std::string(200, '[') + std::string(200, ']')},
      {"nested too deep in an object", With("\"alarms\"]", "\"alarms\"], \"x\": " + std::string(100, '[') + std::string(100, ']'))},
      {"too many values", With("\"alarms\"]", "\"alarms\"], \"x\": [" + Repeated("1,", 25000) + "1]")},
      {"larger than 256 KiB", With("\"alarms\"]", "\"alarms\"], \"x\": \"" + std::string(300 * 1024, 'x') + "\"")},
  };
  for (const auto& [what, text] : texts) {
    const ModReading reading = Base(text).Read();
    Check(!reading.ok && !reading.item && reading.HasErrors(), what + ": refused");
    const ModProblem* found = Find(reading.problems, ModProblemCode::kManifest, "manifest.json");
    Check(found != nullptr, what + ": says so against manifest.json:" + Dump(reading.problems));
    if (found != nullptr) Check(found->message.size() < 400, what + ": and does not echo the whole text");
  }
  const ModReading big = Base(With("\"alarms\"]", "\"alarms\"], \"x\": \"" + std::string(300 * 1024, 'x') + "\"")).Read();
  Check(Find(big.problems, ModProblemCode::kManifest, "manifest.json") && Find(big.problems, ModProblemCode::kManifest, "manifest.json")->message.find("larger than 256 KiB") != std::string::npos,
        "a manifest over the limit says the limit");
  const ModReading exactly = Base(kBase + std::string(kMaxModManifestBytes - kBase.size(), ' ')).Read();
  Check(exactly.ok, "a manifest of exactly 256 KiB is read: " + Dump(exactly.problems));
  const ModReading over = Base(kBase + std::string(kMaxModManifestBytes - kBase.size() + 1, ' ')).Read();
  Check(!over.ok, "one byte more is not");
  const ModParse parsed = ParseModManifest(kBase, "alex.pomodoro");
  Check(parsed.ok && parsed.manifest && !parsed.HasErrors(), "ParseModManifest reads the base");
  Check(!ParseModManifest(kBase, "alex.other").ok, "ParseModManifest holds the id to the folder's name");
}

// ---- A later version ----

void NewerVersion() {
  // Nothing else is read: a later version may have other keys of any shape.
  const std::string later = R"({"manifest_version": 9, "name": 1, "crescent": {"v": 2, "id": 7, "kinds": {"a": 1}, "entries": [], "permissions": "all", "future": null}})";
  const ModReading reading = Base(later).Read();
  Check(reading.needs_newer && !reading.ok && !reading.item && !reading.manifest, "a later crescent.v is \"needs a newer Crescent\"");
  Check(reading.problems.size() == 1 && Find(reading.problems, ModProblemCode::kId, "crescent.v") != nullptr, "and it is the only problem: " + Dump(reading.problems));
  if (!reading.problems.empty()) Check(reading.problems[0].message.find("needs a newer Crescent") != std::string::npos, "its words: " + reading.problems[0].message);
  Check(reading.HasErrors(), "it is an error, so the loader does not load it");
  for (const char* number : {"3", "100", "9007199254740991", "4294967296"}) {
    const ModReading other = Base(With("\"v\": 1", std::string("\"v\": ") + number)).Read();
    Check(other.needs_newer && !other.ok, std::string("crescent.v ") + number + " needs a newer Crescent");
  }
  const ModParse parse = ParseModManifest(later, "alex.pomodoro");
  Check(parse.needs_newer && !parse.ok && !parse.manifest, "ParseModManifest says it too");
  Check(!Base().Read().needs_newer, "a good mod does not need a newer Crescent");
  Check(!Base(With("\"v\": 1", "\"v\": 0")).Read().needs_newer, "a v below 1 is a mistake, not a later version");
}

// ---- History ----

const std::string kHistoryMod = With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["history.visited"], "history_hosts": ["youtube.com"])");

void History() {
  for (const char* good : {"youtube.com", "www.youtube.com", "a-b.example.co.uk", "xn--80ak6aa92e.com", "1a.com", "a.b", "x9-9.io"}) {
    Check(CheckModHistoryHost(good).empty(), std::string(good) + " is a host history_hosts may name: " + CheckModHistoryHost(good));
  }
  const std::vector<std::pair<std::string, std::string>> bad = {
      {"", "is empty"},
      {"youtube", "at least two parts"},
      {".com", "empty part"},
      {"a..com", "empty part"},
      {"a.com.", "empty part"},
      {"-a.com", "starts or ends with -"},
      {"a-.com", "starts or ends with -"},
      {"a b.com", "not a host name"},
      {"a.com:80", "not a host name"},
      {"a.com/x", "not a host name"},
      {"https://a.com", "not a host name"},
      {"*.a.com", "wildcard"},
      {"*", "wildcard"},
      {"A.com", "small letters"},
      {std::string(64, 'a') + ".com", "longer than 63"},
      {std::string(60, 'a') + "." + std::string(60, 'a') + "." + std::string(60, 'a') + "." + std::string(60, 'a') + "." + std::string(60, 'a') + ".com", "longer than 253"},
      {"1.2.3.4", "address of the internet"},
      {"a.123", "address of the internet"},
      {"\xc3\xa9.com", "not a host name"},
      {"a_b.com", "not a host name"},
      {"[::1].com", "not a host name"},
  };
  for (const auto& [host, why] : bad) {
    const std::string got = CheckModHistoryHost(host);
    Check(!got.empty() && got.find(why) != std::string::npos, "\"" + host.substr(0, 40) + "\" is refused (" + why + "): " + got);
  }
  Check(CheckModHistoryHost(std::string(63, 'a') + ".com").empty(), "a part of 63 is allowed");

  const ModReading good = Base(kHistoryMod).Read();
  Check(good.ok && good.problems.empty(), "a mod that asks about history, with its sites and nothing else, reads: " + Dump(good.problems));
  Check(good.manifest && ModAsksAboutHistory(*good.manifest) && good.manifest->history_hosts == std::vector<std::string>{"youtube.com"}, "it asks about history");
  Check(good.item && good.item->permissions.history_hosts == std::vector<std::string>{"youtube.com"} && good.item->permissions.optional == std::vector<std::string>{"history.visited"},
        "and the code item has the sites and the optional permission");
  Check(!ModAsksAboutHistory(*Base().Read().manifest), "an ordinary mod does not");

  // The combination limits, each on its own.
  const auto limited = [&](const std::string& from, const std::string& to, const std::string& key, const std::string& what) {
    std::string text = kHistoryMod;
    const size_t at = text.find(from);
    Check(at != std::string::npos, what + ": the history mod has \"" + from + "\"");
    if (at == std::string::npos) return;
    text.replace(at, from.size(), to);
    Refused(Base(text).Read(), ModProblemCode::kHistory, key, "", what);
  };
  limited("\"alarms\"]", "\"alarms\"], \"host_permissions\": [\"https://a.com/*\"]", "host_permissions", "host permissions");
  limited("\"alarms\"]", "\"alarms\"], \"optional_host_permissions\": [\"https://a.com/*\"]", "optional_host_permissions", "optional host permissions");
  limited("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"]}], \"side_panel\"", "content_scripts", "content scripts");
  limited("\"spaces.switch\"", "\"tabs.open\"", "crescent.permissions", "tabs.open");
  limited("\"spaces.switch\"", "\"pins.write\"", "crescent.permissions", "pins.write");
  limited("\"history.visited\"", "\"history.visited\", \"tabs.open\"", "crescent.optional_permissions", "optional tabs.open");
  limited("\"history.visited\"", "\"history.visited\", \"pins.write\"", "crescent.optional_permissions", "optional pins.write");
  // A site named without a permission asks about history too, as far as the limits go.
  const std::string sites_only = Replace(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["pins.read"], "history_hosts": ["youtube.com"])"), "\"alarms\"]",
                                         "\"alarms\"], \"host_permissions\": [\"https://a.com/*\"]");
  Refused(Base(sites_only).Read(), ModProblemCode::kHistory, "host_permissions", "names history_hosts", "history_hosts alone");
  // These are fine for a mod that does not ask about history.
  Check(Base(With("\"alarms\"]", "\"alarms\", \"tabs\"], \"host_permissions\": [\"https://a.com/*\"]")).Read().ok, "the same permissions are allowed in a mod that does not ask about history");
  // Warnings.
  const ModReading no_sites = Base(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["history.visited"])")).Read();
  Warned(no_sites, ModProblemCode::kHistory, "crescent.history_hosts", "refused until it names the sites", "a history permission with no site");
  const ModReading no_permission = Base(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["pins.read"], "history_hosts": ["youtube.com"])")).Read();
  Warned(no_permission, ModProblemCode::kHistory, "crescent.history_hosts", "no history permission is asked for", "sites with no history permission");
  const ModReading own_csp = Base(With("\"side_panel\"", "\"content_security_policy\": {\"extension_pages\": \"script-src 'self'\"}, \"side_panel\"")).Read();
  Check(own_csp.ok && own_csp.problems.empty(), "a mod's own policy is fine when it asks about nothing");
  {
    std::string text = kHistoryMod;
    text.replace(text.find("\"side_panel\""), 12, "\"content_security_policy\": {\"extension_pages\": \"script-src 'self'\"}, \"side_panel\"");
    Warned(Base(text).Read(), ModProblemCode::kHistory, "content_security_policy.extension_pages", "replaced by Crescent's own", "a policy of its own");
  }
  // The most sites there may be.
  std::string twenty = "\"youtube.com\"";
  for (int i = 1; i < 20; ++i) twenty += ", \"site" + std::to_string(i) + ".com\"";
  Check(Base(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["history.visited"], "history_hosts": [)" + twenty + "]")).Read().ok, "20 sites are allowed");
  Refused(Base(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["history.visited"], "history_hosts": [)" + twenty + R"(, "one-more.com"])")).Read(),
          ModProblemCode::kHistory, "crescent.history_hosts", "limit is 20", "21 sites");
}

// ---- The security policy ----

void Csp() {
  for (const char* good : {"", "script-src 'self'", "script-src 'self' 'wasm-unsafe-eval'; object-src 'self'", "SCRIPT-SRC 'SELF'", "object-src 'none'", "default-src 'self'",
                           "script-src 'none'", "script-src", "connect-src https://api.example.com; img-src *; style-src 'unsafe-inline'", "font-src https://x.com; frame-src https:",
                           "  script-src   'self'  ;  ", ";;;", "script-src\t'self'\n; worker-src 'self'"}) {
    Check(CheckModCsp(good).empty(), std::string("\"") + good + "\" is a policy a mod may have: " + CheckModCsp(good));
  }
  Equal(std::string(kModHistoryCsp), "default-src 'self'; connect-src 'none'; img-src 'self' data:; frame-src 'none'; form-action 'none'", "the history mods' policy is the plan's");
  Check(CheckModCsp(kModHistoryCsp).empty(), "and a mod may have it");
  for (const char* bad : {"script-src 'self' https://cdn.example.com", "script-src 'unsafe-eval'", "script-src 'self' 'unsafe-eval'", "script-src 'unsafe-inline'", "script-src *",
                          "script-src https:", "script-src data:", "script-src blob:", "script-src http://localhost:8080", "script-src localhost", "script-src 'self' 'unsafe-hashes'",
                          "script-src 'nonce-abc'", "script-src 'sha256-abc='", "script-src 'strict-dynamic'", "default-src *", "default-src 'self' https://a.com",
                          "script-src-elem 'self' https://a.com", "script-src-attr 'unsafe-inline'", "worker-src blob:", "worker-src https://a.com", "object-src https:",
                          "object-src 'self' data:", "img-src *; script-src 'unsafe-eval'", "object-src 'self'; SCRIPT-SRC https://a.com", "script-src 'self'; script-src https://a.com",
                          "script-src 'SELF' 'UNSAFE-EVAL'"}) {
    const std::string why = CheckModCsp(bad);
    Check(!why.empty(), std::string("\"") + bad + "\" lets a page run remote script or eval");
    Check(why.size() < 600, "and the reason is short");
  }
  Check(!CheckModCsp(std::string(5000, ' ')).empty(), "a policy of 5000 bytes is refused whatever it says");
  Check(!CheckModCsp(Repeated("script-src 'self'; ", 400)).empty(), "a policy of 7,600 bytes is refused");
  Check(CheckModCsp(Repeated("img-src 'self'; ", 200)).empty(), "a policy of 3,200 bytes is read");
  Check(!CheckModCsp("script-src 'self' " + std::string(100, '\x01')).empty(), "a source of control characters is not a safe one");
  const std::string escaped = CheckModCsp("script-src https://a\xe2\x80\xae.com");
  Check(!escaped.empty() && escaped.find("\xe2\x80\xae") == std::string::npos, "an invisible character in a source is shown escaped: " + escaped);
}

// ---- Files ----

void Files() {
  const ModReading base = Base().Read();
  {
    Dir dir = Base();
    dir.files["old.js"] = "// x";
    dir.links = {"old.js"};
    const ModReading reading = dir.Read();
    Check(!reading.ok && Find(reading.problems, ModProblemCode::kFiles, "old.js") != nullptr, "a link in the mod is a FILES problem: " + Dump(reading.problems));
  }
  {
    Dir dir = Base();
    dir.files["other.js"] = "// x";
    dir.hard_links = {"other.js"};
    Check(!dir.Read().ok && Find(dir.Read().problems, ModProblemCode::kFiles, "other.js") != nullptr, "a file with a second name is a FILES problem");
  }
  {
    Dir dir = Base();
    dir.files["node_modules/a/index.js"] = "// x";
    const ModReading reading = dir.Read();
    Check(!reading.ok && Find(reading.problems, ModProblemCode::kFiles, "node_modules/a/index.js") != nullptr, "node_modules is a FILES problem: " + Dump(reading.problems));
  }
  for (const std::string& head : {std::string("\x7f" "ELF\x02\x01\x01\0", 8), std::string("\xcf\xfa\xed\xfe\x07\0\0\x01", 8), std::string("\xca\xfe\xba\xbe\0\0\0\x02", 8),
                                 std::string("MZ\x90\0\x03\0\0\0", 8)}) {
    Dir dir = Base();
    dir.files["tool.bin"] = head + std::string(100, 'x');
    const ModReading reading = dir.Read();
    Check(!reading.ok && Find(reading.problems, ModProblemCode::kFiles, "tool.bin") != nullptr, "a compiled program is a FILES problem: " + Dump(reading.problems));
  }
  {
    Dir dir = Base();
    dir.files["Panel.html"] = "<p>x</p>";
    const ModReading reading = dir.Read();
    Check(!reading.ok && std::any_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& p) { return p.code == ModProblemCode::kFiles; }),
          "two names that differ only by capitals are a FILES problem: " + Dump(reading.problems));
  }
  for (const char* path : {"a\\b.js", "con.js", "a:b.js", "ends.in.space.js ", "/abs.js", "dir//x.js", "e\xcc\x81.js"}) {
    Dir dir = Base();
    dir.files[path] = "// x";
    const ModReading reading = dir.Read();
    Check(!reading.ok && std::any_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& p) { return p.code == ModProblemCode::kFiles; }),
          std::string("the path \"") + path + "\" is a FILES problem: " + Dump(reading.problems));
  }
  {
    Dir dir = Base();
    dir.files[std::string(300, 'a') + ".js"] = "// x";
    dir.files[Repeated("d/", 300) + "x.js"] = "// x";
    const ModReading reading = dir.Read();
    Check(!reading.ok && reading.problems.size() >= 2, "a path past the limits is a problem: " + std::to_string(reading.problems.size()));
    for (const ModProblem& problem : reading.problems) Check(problem.message.size() < 700, "and the problem does not echo it whole: " + std::to_string(problem.message.size()));
  }
  {
    Dir dir = Base();
    for (int i = 0; i < 2000; ++i) dir.files["f" + std::to_string(i) + ".js"] = "";
    const ModReading reading = dir.Read();
    Check(!reading.ok && std::any_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& p) { return p.code == ModProblemCode::kFiles && p.message.find("2000") != std::string::npos; }),
          "more than 2,000 files is a FILES problem: " + Dump(reading.problems).substr(0, 300));
  }
  {
    Dir dir = Base();
    for (int i = 0; i < 1990; ++i) dir.files["f" + std::to_string(i) + ".js"] = "";
    Check(dir.Read().ok, "2,000 files are allowed");
  }
  {
    // Past 20 MiB, said from the sizes alone: the caller need not have read the bytes.
    Dir dir = Base();
    std::vector<CodeFileInput> inputs = dir.Inputs();
    CodeFileInput big;
    big.path = "big.dat";
    big.sha256 = std::string(64, '0');
    big.size = kMaxModBytes;
    inputs.push_back(big);
    const ModReading reading = ReadModFolder({dir.name, inputs});
    Check(!reading.ok && Find(reading.problems, ModProblemCode::kFiles, "") != nullptr, "more than 20 MiB is a FILES problem: " + Dump(reading.problems));
    inputs.back().size = kMaxModBytes - 10000;
    Check(ReadModFolder({dir.name, inputs}).ok, "just under 20 MiB is not");
  }
  {
    // The manifest has to be there, and an ordinary file whose bytes were read.
    Dir dir = Base();
    dir.files.erase("manifest.json");
    const ModReading none = dir.Read();
    Check(!none.ok && Find(none.problems, ModProblemCode::kManifest, "manifest.json") != nullptr && none.problems.size() == 1, "no manifest.json: " + Dump(none.problems));
    dir = Base();
    dir.links = {"manifest.json"};
    Check(!dir.Read().ok && Find(dir.Read().problems, ModProblemCode::kManifest, "manifest.json") != nullptr, "a manifest.json that is a link");
    dir = Base();
    std::vector<CodeFileInput> inputs = dir.Inputs();
    for (CodeFileInput& input : inputs) {
      if (input.path == "manifest.json") {
        input.bytes.reset();
        input.sha256 = std::string(64, 'a');
        input.size = 100;
      }
    }
    Check(!ReadModFolder({dir.name, inputs}).ok, "a manifest.json that was not read");
  }
  {
    // Hidden files are not part of the mod, so they change nothing.
    Dir dir = Base();
    dir.files[".DS_Store"] = "x";
    dir.files[".git/config"] = "x";
    dir.files["icons/.hidden.svg"] = "x";
    const ModReading reading = dir.Read();
    Check(reading.ok && reading.hidden_files == 3, "hidden files are left out and counted: " + std::to_string(reading.hidden_files) + Dump(reading.problems));
    Check(reading.hash == base.hash, "and they are not in the hash");
    Check(reading.item && reading.item->files.size() == 6, "the item holds six files");
    // A hidden link, a hidden binary and a hidden folder with a link in it are all left out.
    dir.files[".git/hook"] = std::string("\x7f" "ELF", 4) + "xxxx";
    dir.files[".cache/x"] = "x";
    dir.links = {".cache/x", ".git/hook"};
    Check(dir.Read().ok, "a hidden link and a hidden program are left out too");
    // The manifest cannot name one.
    const ModReading named = Base(With("\"service_worker\": \"worker.js\"", "\"service_worker\": \".worker.js\"")).Read();
    Check(!named.ok && Find(named.problems, ModProblemCode::kEntry, "background.service_worker") != nullptr, "the manifest cannot name a hidden file");
  }
  {
    // Where the files came from does not matter: the order, the bits, the digests given in place of the bytes.
    Dir dir = Base();
    std::vector<CodeFileInput> inputs = dir.Inputs();
    std::reverse(inputs.begin(), inputs.end());
    const ModReading reversed = ReadModFolder({dir.name, inputs});
    Check(reversed.ok && reversed.hash == base.hash, "the order the files come in does not change the hash");
    // A file given by digest.
    std::vector<CodeFileInput> by_digest = dir.Inputs();
    const CodeItem& item = *base.item;
    for (CodeFileInput& input : by_digest) {
      if (input.path == "manifest.json") continue;
      const auto found = std::find_if(item.files.begin(), item.files.end(), [&](const CodeFile& file) { return file.path == input.path; });
      input.bytes.reset();
      input.sha256 = found->sha256;
      input.size = found->bytes;
    }
    const ModReading digests = ReadModFolder({dir.name, by_digest});
    Check(digests.ok && digests.hash == base.hash, "digests in place of bytes give the same hash: " + Dump(digests.problems));
  }
  {
    // What the manifest names has to be an ordinary file of the mod, and a link is not.
    Dir dir = Base();
    dir.links = {"worker.js"};
    const ModReading reading = dir.Read();
    Check(!reading.ok && Find(reading.problems, ModProblemCode::kEntry, "background.service_worker") != nullptr && Find(reading.problems, ModProblemCode::kFiles, "worker.js") != nullptr,
          "a link the manifest names is refused twice over: " + Dump(reading.problems));
  }
  {
    // Patterns Chromium would drop without a word are refused by name.
    for (const char* pattern : {"nonsense", "https://*", "https://a.com:x/*", "ftp//a.com/*", "HTTPS://a.com/*", "https://[::1]/*"}) {
      const ModReading reading = Base(With("\"alarms\"]", std::string("\"alarms\"], \"host_permissions\": [\"") + pattern + "\"]")).Read();
      Check(!reading.ok && std::any_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& p) { return p.code == ModProblemCode::kPermission; }),
            std::string("the host permission \"") + pattern + "\" is a PERMISSION problem: " + Dump(reading.problems));
    }
    Check(Base(With("\"alarms\"]", "\"alarms\"], \"host_permissions\": [\"https://*.example.com/*\", \"https://a.com/*\"]")).Read().ok, "good host permissions read");
    const ModReading scripts = Base(With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"nonsense\"], \"js\": [\"worker.js\"]}], \"side_panel\"")).Read();
    Check(!scripts.ok && std::any_of(scripts.problems.begin(), scripts.problems.end(), [](const ModProblem& p) { return p.code == ModProblemCode::kPermission; }),
          "a content script's bad pattern is a PERMISSION problem: " + Dump(scripts.problems));
  }
  {
    // One problem is not said twice.
    Dir dir = Base(With("\"id\": \"alex.pomodoro\"", "\"id\": \"Alex.pomodoro\""));
    const ModReading reading = dir.Read();
    size_t ids = 0;
    for (const ModProblem& problem : reading.problems) ids += problem.code == ModProblemCode::kId ? 1 : 0;
    Check(ids == 1, "a bad id is said once: " + Dump(reading.problems));
  }
}

// ---- The conversion into a code item ----

// The hash of the base mod: it must not change unless the item's rules do. Printed by the test when it differs.
constexpr char kBaseHash[] = "1212db2c6f85d95810d4654c2bef17ec133fcbcb11af52dfdb626d2377152610";

void Conversion() {
  const ModReading base = Base().Read();
  Check(base.ok && base.item, "the base reads");
  if (!base.item) return;
  Equal(base.hash, kBaseHash, "the hash of the base mod (changing it is a change of the format, which breaks every approval)");
  Check(Base().Read().hash == base.hash, "the same folder, read again, has the same hash");
  const CodePermissions& permissions = base.item->permissions;
  Equal(permissions.chrome, {"alarms", "crescent", "sidePanel", "storage"}, "the item's chrome list: manifest.json's permissions, with crescent, sorted");
  Equal(permissions.crescent, {"spaces.read", "spaces.switch", "widgets"}, "the item's crescent list");
  Equal(permissions.optional, {"pins.read"}, "the item's optional list");
  Check(permissions.hosts.empty() && permissions.optional_chrome.empty() && permissions.optional_hosts.empty() && permissions.history_hosts.empty() && permissions.content_scripts.empty(),
        "and nothing else");
  Check(ParseCodeItem(CodeItemManifest(*base.item)).item == base.item, "the item's manifest reads back as the same item");
  Equal(CodeItemKey(*base.item), "mod.alex.pomodoro", "the item's key");

  // Each list ends up where the item has it.
  const std::string lists = With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"tabs\"], \"host_permissions\": [\"https://b.com/*\", \"https://a.com/*\"], \"optional_host_permissions\": [\"https://c.com/*\"], "
                                              "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"exclude_matches\": [\"https://a.com/x/*\"], \"include_globs\": [\"*a*\"], \"exclude_globs\": [\"*b*\"], \"all_frames\": true, \"world\": \"MAIN\", \"run_at\": \"document_start\", \"js\": [\"worker.js\"], \"css\": [\"icons/timer.svg\"]}, {\"matches\": [\"https://d.com/*\"]}]");
  const ModReading listed = Base(lists).Read();
  Check(listed.ok && listed.item, "a mod with every list reads: " + Dump(listed.problems));
  if (listed.item) {
    const CodePermissions& got = listed.item->permissions;
    Equal(got.optional_chrome, {"tabs"}, "optional_permissions are the item's optional_chrome");
    Equal(got.hosts, {"https://a.com/*", "https://b.com/*"}, "host_permissions are the item's hosts, sorted");
    Equal(got.optional_hosts, {"https://c.com/*"}, "optional_host_permissions are the item's optional_hosts");
    Check(got.content_scripts.size() == 2, "two content scripts");
    if (got.content_scripts.size() == 2) {
      const ContentScript* first = &got.content_scripts[0];
      const ContentScript* second = &got.content_scripts[1];
      if (first->matches != std::vector<std::string>{"https://a.com/*"}) std::swap(first, second);
      Check(first->exclude_matches == std::vector<std::string>{"https://a.com/x/*"} && first->include_globs == std::vector<std::string>{"*a*"} && first->exclude_globs == std::vector<std::string>{"*b*"},
            "the patterns and globs");
      Check(first->all_frames && !first->match_about_blank && !first->match_origin_as_fallback, "all_frames is read, and the two switches for frames without an address are never set");
      Check(first->world == "main" && first->run_at == "start", "MAIN and document_start are main and start");
      Check(second->matches == std::vector<std::string>{"https://d.com/*"} && !second->all_frames && !second->match_about_blank && !second->match_origin_as_fallback &&
                second->world == "isolated" && second->run_at == "idle",
            "a script with none of them is isolated and idle");
    }
  }
  for (const auto& [word, world, run_at] : std::vector<std::tuple<std::string, std::string, std::string>>{{"document_start", "isolated", "start"}, {"document_end", "isolated", "end"},
                                                                                                             {"document_idle", "isolated", "idle"}}) {
    const ModReading one = Base(With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"run_at\": \"" + word + "\"}], \"side_panel\"")).Read();
    Check(one.ok && one.item && one.item->permissions.content_scripts.size() == 1 && one.item->permissions.content_scripts[0].run_at == run_at &&
              one.item->permissions.content_scripts[0].world == world,
          word + " is " + run_at);
  }
  {
    const ModReading isolated = Base(With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"world\": \"ISOLATED\"}], \"side_panel\"")).Read();
    Check(isolated.ok && isolated.item->permissions.content_scripts[0].world == "isolated", "ISOLATED is isolated");
  }

  // A change shows in the summary the prompt is made of.
  const auto changed = [&](const std::string& manifest) { return Base(manifest).Read(); };
  const ModReading more = changed(With("\"widgets\"]", "\"widgets\", \"pins.write\"]"));
  Check(more.ok && more.item && more.hash != base.hash, "another permission is another hash");
  if (more.item) {
    const CodeChange change = CompareCodeItems(&*base.item, *more.item);
    Check(!change.same && change.permissions_grew, "a permission added is a growth: approval is asked again");
    Equal(change.gained.crescent, {"pins.write"}, "and the summary names it");
    const CodePrompt prompt = DescribeCodeItem(&*base.item, *more.item);
    const auto ask = std::find_if(prompt.asks.begin(), prompt.asks.end(), [](const CodeAsk& each) { return each.name == "pins.write"; });
    Check(ask != prompt.asks.end() && ask->is_new && ask->text == "Pin tabs", "the prompt says \"Pin tabs\", marked new");
    for (const CodeAsk& each : prompt.asks) {
      if (each.name != "pins.write" && each.kind == CodeAskKind::kCrescent) Check(!each.is_new, each.name + " is not marked new");
    }
    const CodeChange back = CompareCodeItems(&*more.item, *base.item);
    Check(!back.permissions_grew && back.lost.crescent == std::vector<std::string>{"pins.write"}, "taking it away is no growth, and is listed as lost");
    const CodePrompt gone = DescribeCodeItem(&*more.item, *base.item);
    Check(std::any_of(gone.no_longer.begin(), gone.no_longer.end(), [](const CodeAsk& each) { return each.name == "pins.write"; }), "and the prompt says it is no longer asked");
  }
  const std::vector<std::pair<std::string, std::string>> grows = {
      {"a permission of Chromium's", With("\"alarms\"]", "\"alarms\", \"tabs\"]")},
      {"a host permission", With("\"alarms\"]", "\"alarms\"], \"host_permissions\": [\"https://a.com/*\"]")},
      {"an optional permission of Chromium's", With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"tabs\"]")},
      {"an optional host", With("\"alarms\"]", "\"alarms\"], \"optional_host_permissions\": [\"https://a.com/*\"]")},
      {"a content script", With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"]}], \"side_panel\"")},
      {"an optional crescent permission", With("[\"pins.read\"]", "[\"pins.read\", \"tabs.open\"]")},
      {"an optional crescent permission made required", Replace(With("[\"pins.read\"]", "[]"), "\"widgets\"]", "\"widgets\", \"pins.read\"]")},
      {"a history site", With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["pins.read"], "history_hosts": ["youtube.com"])")},
  };
  for (const auto& [what, manifest] : grows) {
    const ModReading next = Base(manifest).Read();
    Check(next.ok && next.item, what + ": reads: " + Dump(next.problems));
    if (!next.item) continue;
    Check(next.hash != base.hash, what + ": is another hash");
    Check(CompareCodeItems(&*base.item, *next.item).permissions_grew, what + ": is a growth");
  }
  // These are not.
  const std::vector<std::pair<std::string, std::string>> same_set = {
      {"the description", With("A timer in a side panel.", "Another words.")},
      {"the version", With("\"version\": \"0.1.0\"", "\"version\": \"0.2.0\"")},
      {"the name", With("\"name\": \"Pomodoro\"", "\"name\": \"Tomato\"")},
      {"the panel's title", With("\"panel\": { \"title\": \"Pomodoro\"", "\"panel\": { \"title\": \"Tomato\"")},
  };
  for (const auto& [what, manifest] : same_set) {
    const ModReading next = Base(manifest).Read();
    Check(next.ok && next.item, what + ": reads");
    if (!next.item) continue;
    Check(next.hash != base.hash, what + ": is still another hash, because manifest.json is another file");
    Check(!CompareCodeItems(&*base.item, *next.item).permissions_grew, what + ": is no growth");
    Check(CodePermissionsHash(*next.item) == CodePermissionsHash(*base.item), what + ": leaves the permissions' hash");
  }
  {
    Dir dir = Base();
    dir.files["worker.js"] = "// another worker";
    const ModReading next = dir.Read();
    Check(next.ok && next.hash != base.hash, "a changed byte of a file is another hash");
    Check(next.ok && !CompareCodeItems(&*base.item, *next.item).permissions_grew && CodePermissionsHash(*next.item) == CodePermissionsHash(*base.item), "but no growth");
  }
  {
    Dir dir = Base();
    dir.files["new.js"] = "// a new file";
    const ModReading next = dir.Read();
    Check(next.ok && next.hash != base.hash, "a new file is another hash");
    const CodeChange change = CompareCodeItems(&*base.item, *next.item);
    Check(change.files.size() == 1 && change.files[0].change == CodeFileDelta::Change::kAdded && change.files[0].path == "new.js", "and the summary lists it");
  }

  // The permissions are the table's: a mod that holds every permission shows each one's sentence.
  {
    ModManifest all;
    all.id = "alex.all";
    all.permissions = {"crescent"};
    for (const CrescentPermission& permission : kCrescentPermissions) {
      (permission.optional_only ? all.crescent_optional_permissions : all.crescent_permissions).push_back(std::string(permission.name));
    }
    all.history_hosts = {"youtube.com"};
    CodeFileInput file;
    file.path = "manifest.json";
    const std::string text = "{}";
    file.bytes = std::string_view(text);
    const CodeItemResult built = BuildModCodeItem(all, {file});
    Check(built.item.has_value(), "a manifest with every permission builds: " + (built.problems.empty() ? std::string() : built.problems[0].message));
    if (built.item) {
      const CodePrompt prompt = DescribeCodeItem(nullptr, *built.item);
      for (const CrescentPermission& permission : kCrescentPermissions) {
        std::string sentence(permission.sentence);
        if (const size_t at = sentence.find("%s"); at != std::string::npos) sentence.replace(at, 2, "youtube.com");
        const auto found = std::find_if(prompt.asks.begin(), prompt.asks.end(), [&](const CodeAsk& each) { return each.name == permission.name; });
        Check(found != prompt.asks.end() && found->text.find(sentence) == 0, std::string(permission.name) + ": the prompt says \"" + sentence + "\"");
        Check(found != prompt.asks.end() && found->later == permission.optional_only, std::string(permission.name) + ": asked later exactly when it is optional only");
      }
    }
  }
  // The exec bit of what the caller found is not in the hash, and a mod's files are never run.
  Check(base.item->files.size() == 6 && std::none_of(base.item->files.begin(), base.item->files.end(), [](const CodeFile& file) { return file.exec; }), "no file of a mod can run");
}

// ---- What the loader adds ----

void Staging() {
  const ModReading base = Base().Read();
  const std::string key = ModExtensionKey("alex.pomodoro");
  Check(key.size() == 44 && key.back() == '=' && key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") == std::string::npos,
        "the key is the base64 of 32 bytes: " + key);
  Equal(key, "d+eG3/inVPltknfVqb/adporuJfoZJxnYQIXkFuEOT4=", "the key of alex.pomodoro (it fixes the extension's id on every computer)");
  Check(ModExtensionKey("alex.pomodoro") == key, "the same id gives the same key");
  Check(ModExtensionKey("alex.pomodoro2") != key && ModExtensionKey("Alex.pomodoro") != key && ModExtensionKey("alex.pomodoro ") != key && ModExtensionKey("") != key,
        "another id another key");
  Check(ModExtensionKey("").size() == 44, "even an empty id gives one that is well formed");
  if (!base.manifest) return;
  ModStageAdditions additions = StageAdditionsFor(*base.manifest);
  Check(additions.key == key && additions.extension_pages_csp.empty(), "an ordinary mod gets a key and no policy");
  const ModReading history = Base(kHistoryMod).Read();
  Check(history.manifest.has_value(), "the history mod reads");
  if (history.manifest) {
    additions = StageAdditionsFor(*history.manifest);
    Check(additions.extension_pages_csp == kModHistoryCsp && additions.key == key, "a mod that asks about history gets its policy");
  }
  const ModReading sites = Base(With(R"("optional_permissions": ["pins.read"])", R"("optional_permissions": ["pins.read"], "history_hosts": ["youtube.com"])")).Read();
  Check(sites.manifest && StageAdditionsFor(*sites.manifest).extension_pages_csp == kModHistoryCsp, "and so does one that only names sites");
  Check(additions.incognito == "not_allowed" && StageAdditionsFor(*history.manifest).incognito == "not_allowed" && StageAdditionsFor(*sites.manifest).incognito == "not_allowed",
        "every mod is not allowed in a private window");

  // What staging writes always has both: no private window and nobody who may connect, whatever the manifest said, and the key; a mod with the history policy has that.
  const auto staged_of = [](const std::string& text) -> std::optional<Value> {
    const ModParse parse = ParseModManifest(text, "alex.pomodoro");
    if (!parse.manifest) return std::nullopt;
    const std::optional<std::string> written = StagedManifestText(text, *parse.manifest);
    if (!written) return std::nullopt;
    ParseResult again = ParseJsonc(*written, {});
    if (!again.ok) return std::nullopt;
    return std::move(again.value);
  };
  const auto has_both = [](const Value& root, const std::string& what) {
    const Value* incognito = root.Find("incognito");
    Check(incognito != nullptr && incognito->IsString() && incognito->string_value() == "not_allowed", what + ": incognito is not_allowed");
    const Value* connectable = root.Find("externally_connectable");
    const Value* ids = connectable != nullptr && connectable->IsTable() ? connectable->Find("ids") : nullptr;
    const Value* matches = connectable != nullptr && connectable->IsTable() ? connectable->Find("matches") : nullptr;
    Check(ids != nullptr && ids->IsArray() && ids->size() == 0 && matches != nullptr && matches->IsArray() && matches->size() == 0 && connectable->size() == 2,
          what + ": externally_connectable is {\"ids\": [], \"matches\": []}, and nothing else");
    const Value* key = root.Find("key");
    Check(key != nullptr && key->IsString() && key->string_value() == ModExtensionKey("alex.pomodoro"), what + ": the key is the mod's");
  };
  const std::optional<Value> plain = staged_of(kBase);
  Check(plain.has_value(), "the base manifest is staged");
  if (plain) has_both(*plain, "an ordinary mod");
  // The manifest cannot say otherwise (both keys are refused), but the text staging is given may: it is overwritten, not trusted.
  const std::string hostile = With("\"side_panel\"", "\"incognito\": \"spanning\", \"externally_connectable\": {\"ids\": [\"*\"], \"matches\": [\"https://*/*\"]}, \"key\": \"x\", \"side_panel\"");
  Check(!Base(hostile).Read().ok, "a manifest that says either is refused by the check");
  const ModParse hostile_parse = ParseModManifest(hostile, "alex.pomodoro");
  if (hostile_parse.manifest) {
    const std::optional<std::string> text = StagedManifestText(hostile, *hostile_parse.manifest);
    Check(text.has_value(), "staging is given such a text");
    if (text) {
      ParseResult again = ParseJsonc(*text, {});
      if (again.ok) has_both(again.value, "a text that says otherwise");
      Check(text->find("spanning") == std::string::npos && text->find("\"*\"") == std::string::npos && text->find("https://*/*") == std::string::npos, "and none of what it said is left");
    }
  }
  const std::optional<Value> with_history = staged_of(kHistoryMod);
  Check(with_history.has_value(), "the history mod is staged");
  if (with_history) {
    has_both(*with_history, "a history mod");
    const Value* csp = with_history->Find("content_security_policy");
    const Value* pages = csp != nullptr && csp->IsTable() ? csp->Find("extension_pages") : nullptr;
    Check(pages != nullptr && pages->IsString() && pages->string_value() == kModHistoryCsp, "and has its policy");
  }
  // Not an object, or not JSON: nothing is staged.
  Check(!StagedManifestText("[]", *base.manifest).has_value() && !StagedManifestText("{ not json", *base.manifest).has_value(), "a text that is not an object is not staged");
}

// ---- A staged copy's manifest, as Chromium loads it ----

// ParseStagedModManifest reads what StagedManifestText wrote and nothing that was written by anyone else: the browser's manifest handler uses it, so a folder that is not
// a staged mod never reads as one.
void StagedReading() {
  const std::string id = "alex.pomodoro";
  // Every kind of mod, and the history mod: what staging writes reads back, to the same lists.
  std::vector<std::pair<std::string, std::string>> texts = {{"the base mod", kBase}, {"the history mod", kHistoryMod}};
  for (const ModKind kind : {ModKind::kPanel, ModKind::kSidebarWidget, ModKind::kStartPage, ModKind::kPage}) {
    for (const ModSkeletonFile& file : ModSkeleton("alex.hello", kind)) {
      if (file.path == "manifest.json") texts.push_back({std::string("a ") + std::string(ModKindName(kind)) + " skeleton", file.text});
    }
  }
  for (const auto& [what, text] : texts) {
    const std::string folder = what.find("skeleton") != std::string::npos ? "alex.hello" : id;
    const ModParse source = ParseModManifest(text, folder);
    Check(source.ok && source.manifest.has_value(), what + ": the source reads");
    if (!source.manifest) continue;
    const std::optional<std::string> staged = StagedManifestText(text, *source.manifest);
    Check(staged.has_value(), what + ": it stages");
    if (!staged) continue;
    const ModParse read = ParseStagedModManifest(*staged, folder);
    Check(read.ok && read.manifest.has_value() && read.error_count == 0, what + ": the staged copy reads as a mod: " + Dump(read.problems));
    // The staged copy read as a mod is not the source read as a mod: the source is refused for `key` and `externally_connectable`, and the copy is not.
    if (!read.manifest) continue;
    Equal(read.manifest->id, source.manifest->id, what + ": the same id");
    Equal(read.manifest->crescent_permissions, source.manifest->crescent_permissions, what + ": the same permissions");
    Equal(read.manifest->crescent_optional_permissions, source.manifest->crescent_optional_permissions, what + ": the same optional permissions");
    Equal(read.manifest->history_hosts, source.manifest->history_hosts, what + ": the same sites");
    Equal(read.manifest->permissions, source.manifest->permissions, what + ": the same Chromium permissions");
  }
  // The source text is not a staged copy: no key of Crescent's, no empty list of who may connect.
  const ModParse not_staged = ParseStagedModManifest(kBase, id);
  Check(!not_staged.ok && not_staged.error_count >= 2, "the source manifest is not a staged copy: " + Dump(not_staged.problems));
  Check(ParseModManifest(kBase, id).ok, "and still reads as a source");

  // Each part of what staging writes, changed: the copy is refused.
  const ModParse base = ParseModManifest(kBase, id);
  const std::string good = base.manifest ? StagedManifestText(kBase, *base.manifest).value_or("") : "";
  Check(!good.empty() && ParseStagedModManifest(good, id).ok, "the staged base reads");
  const auto replaced = [&good](const std::string& from, const std::string& to) {
    std::string text = good;
    const size_t at = text.find(from);
    if (at == std::string::npos) return std::string("(missing: ") + from + ")";
    text.replace(at, from.size(), to);
    return text;
  };
  const std::string key = ModExtensionKey(id);
  Check(good.find("\"key\":\"" + key + "\"") != std::string::npos, "the staged text has the key where the test looks for it");
  const std::vector<std::pair<std::string, std::string>> changed = {
      {"another key", replaced("\"key\":\"" + key + "\"", "\"key\":\"" + ModExtensionKey("alex.other") + "\"")},
      {"no key", replaced("\"key\":\"" + key + "\",", "")},
      {"a key that is not text", replaced("\"key\":\"" + key + "\"", "\"key\":1")},
      {"somebody allowed to connect", replaced("\"externally_connectable\":{\"ids\":[],\"matches\":[]}", "\"externally_connectable\":{\"ids\":[\"*\"],\"matches\":[]}")},
      {"a page allowed to connect", replaced("\"externally_connectable\":{\"ids\":[],\"matches\":[]}", "\"externally_connectable\":{\"ids\":[],\"matches\":[\"https://*/*\"]}")},
      {"another key in externally_connectable", replaced("\"externally_connectable\":{\"ids\":[],\"matches\":[]}", "\"externally_connectable\":{\"accepts_tls_channel_id\":true,\"ids\":[],\"matches\":[]}")},
      {"no externally_connectable", replaced("\"externally_connectable\":{\"ids\":[],\"matches\":[]},", "")},
      {"incognito spanning", replaced("\"incognito\":\"not_allowed\"", "\"incognito\":\"spanning\"")},
      {"another id inside", replaced("\"id\":\"alex.pomodoro\"", "\"id\":\"alex.other\"")},
      {"a refused key", replaced("\"manifest_version\":3", "\"manifest_version\":3,\"update_url\":\"https://example.com/u\"")},
      {"a permission that is not allowed", replaced("\"sidePanel\"", "\"nativeMessaging\"")},
  };
  for (const auto& [what, text] : changed) {
    const ModParse read = ParseStagedModManifest(text, id);
    Check(!read.ok && read.error_count > 0, what + ": a staged copy that says it is refused: " + text.substr(0, 120));
  }
  // The folder says which mod it is: a copy in another mod's folder is refused (its key and its id are not that mod's).
  Check(!ParseStagedModManifest(good, "alex.other").ok, "a staged copy in another mod's folder is refused");
  Check(!ParseStagedModManifest(good, "").ok, "and in no folder");
  // Not JSON, not an object, too big.
  Check(!ParseStagedModManifest("", id).ok && !ParseStagedModManifest("{ nope", id).ok && !ParseStagedModManifest("[]", id).ok, "text that is not a manifest is refused");
  Check(!ParseStagedModManifest(std::string(kMaxModManifestBytes + 1, ' '), id).ok, "and a manifest over the limit");
  // A newer crescent.v is "needs a newer Crescent" here too, with nothing read.
  const ModParse newer = ParseStagedModManifest(replaced("\"v\":1", "\"v\":2"), id);
  Check(newer.needs_newer && !newer.manifest.has_value(), "a later crescent.v is not read");
}

// ---- A new mod ----

void Skeletons() {
  Equal(ModNameFromId("alex.pomodoro"), "Pomodoro", "a name from an id");
  Equal(ModNameFromId("alex.pomodoro-timer"), "Pomodoro timer", "a name from an id with a hyphen");
  Equal(ModNameFromId("a.9lives"), "9lives", "a name that starts with a digit");
  for (const ModKind kind : {ModKind::kPanel, ModKind::kSidebarWidget, ModKind::kStartPage, ModKind::kPage}) {
    for (const char* id : {"alex.hello", "a.b", "alex-b.pomodoro-timer"}) {
      const std::string what = std::string(ModKindName(kind)) + " " + id;
      const std::vector<ModSkeletonFile> files = ModSkeleton(id, kind);
      Check(files.size() >= 2 && files[0].path == "manifest.json", what + ": a manifest first");
      Dir dir;
      dir.name = id;
      for (const ModSkeletonFile& file : files) {
        Check(dir.files.emplace(file.path, file.text).second, what + ": " + file.path + " once");
        Check(file.path.find("..") == std::string::npos && file.path.front() != '/' && CheckCodePath(file.path).empty(), what + ": " + file.path + " is a good path");
      }
      const ModReading reading = dir.Read();
      Check(reading.ok && reading.problems.empty(), what + ": the skeleton reads without a problem or a warning: " + Dump(reading.problems));
      Check(reading.manifest && reading.manifest->id == id && reading.manifest->kinds == std::vector<ModKind>{kind}, what + ": it fills the slot");
      Check(reading.manifest && reading.manifest->name == ModNameFromId(id), what + ": it is named from its id");
      const bool has_page = kind != ModKind::kSidebarWidget;
      Check(dir.files.contains("crescent-theme.js") == has_page, what + ": crescent-theme.js is with the pages");
      if (has_page) {
        std::string html;
        for (const auto& [path, text] : dir.files) {
          if (path.ends_with(".html")) html = text;
        }
        Check(html.find("crescent-theme.js") != std::string::npos && html.find("--crescent-") != std::string::npos, what + ": its page uses the theme");
        Check(html.find("@") == std::string::npos, what + ": nothing of the template is left");
        // The event has no argument: the script asks theme.get() each time, and the answer of the last ask wins.
        const std::string& script = dir.files["crescent-theme.js"];
        Check(script.find("chrome.crescent.theme.onChanged.addListener(refresh)") != std::string::npos && script.find("chrome.crescent.theme.get()") != std::string::npos &&
                  script.find("if (ask === latest) apply(theme)") != std::string::npos,
              what + ": its theme script asks theme.get() for each event, and the last ask wins");
      } else {
        Check(dir.files["worker.js"].find("widgets.set") != std::string::npos && dir.files["worker.js"].find('@') == std::string::npos, what + ": its worker fills the widget");
      }
      Check(reading.item && reading.item->permissions.chrome.front() == "crescent", what + ": it asks for crescent");
    }
  }
  Check(ModSkeleton("alex", ModKind::kPanel).empty() && ModSkeleton("Alex.hello", ModKind::kPanel).empty() && ModSkeleton("", ModKind::kPanel).empty() &&
            ModSkeleton("../x.y", ModKind::kPanel).empty() && ModSkeleton("alex.hello\"", ModKind::kPanel).empty() && ModSkeleton("crescent.hello", ModKind::kPanel).empty(),
        "a bad or reserved id gives no files");
  Check(ModSkeleton("alex.hello", ModKind::kPanel) == ModSkeleton("alex.hello", ModKind::kPanel), "and the same files each time");
}

// ---- Things made to hurt ----

void Hostile() {
  // A very long id, in the manifest and as the folder's name.
  for (const size_t length : {100u, 600u, 5000u, 100000u}) {
    const std::string id = std::string(length, 'a') + ".b";
    Dir dir = Base(With("\"id\": \"alex.pomodoro\"", "\"id\": \"" + id + "\""));
    dir.name = id;
    const ModReading reading = dir.Read();
    Check(!reading.ok, "an id of " + std::to_string(length) + " bytes is refused");
    for (const ModProblem& problem : reading.problems) Check(problem.message.size() < 1500 && problem.key.size() < 300, "and no problem echoes it whole: " + std::to_string(problem.message.size()));
    Check(!IsModId(id), "IsModId refuses it");
    Check(ModSkeleton(id, ModKind::kPanel).empty(), "and a new mod is not made");
    ModFolders folders = SelectModFolders({id});
    Check(folders.read.empty() && folders.skipped.size() == 1 && folders.skipped[0].name.size() < 400, "and mods/ skips it without echoing it whole");
  }
  // Very many problems: a few are listed, the rest are counted.
  {
    std::string scripts = "\"content_scripts\": [";
    for (int i = 0; i < 40; ++i) scripts += std::string(i ? "," : "") + "{}";
    scripts += "], ";
    std::string many_kinds = "\"kinds\": [";
    for (int i = 0; i < 3000; ++i) many_kinds += std::string(i ? "," : "") + "\"x\"";
    many_kinds += "]";
    const std::string kinds_line = "\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]";
    const ModReading reading = Base(Replace(With("\"side_panel\"", scripts + "\"side_panel\""), kinds_line, many_kinds)).Read();
    Check(!reading.ok && reading.problems.size() == kMaxCodeProblems && reading.more_problems > 0, "a flood of problems is cut at 50 and the rest counted: " + std::to_string(reading.problems.size()) + " + " +
                                                                                                    std::to_string(reading.more_problems));
  }
  // Long lists.
  {
    std::string list = "[";
    for (int i = 0; i < 60000; ++i) list += std::string(i ? "," : "") + "\"a\"";
    list += "]";
    const ModReading reading = Base(With("\"permissions\": [\"crescent\", \"sidePanel\", \"storage\", \"alarms\"]", "\"permissions\": " + list)).Read();
    Check(!reading.ok, "a list past the manifest's size is refused");
    std::string items = "[\"crescent\"";
    for (int i = 0; i < 600; ++i) items += ", \"p" + std::to_string(i) + "\"";
    items += "]";
    const ModReading limited = Base(With("\"permissions\": [\"crescent\", \"sidePanel\", \"storage\", \"alarms\"]", "\"permissions\": " + items)).Read();
    Check(!limited.ok && Find(limited.problems, ModProblemCode::kPermission, "permissions") != nullptr, "more than 500 permissions is a PERMISSION problem: " + Dump(limited.problems).substr(0, 200));
    Check(limited.problems.size() < 5, "said once");
  }
  // Text with every kind of awkward character in each place that shows it.
  for (const char* awkward : {"\\u0000", "\\u001b[31m", "\\u0085", "\\u2028", "\\u2029", "\\u061c", "\\u2066", "\\ufeff", "\\u206a", "\\u200f", "\\u202a"}) {
    for (const char* key : {"name", "description"}) {
      const std::string text = key == std::string("name") ? With("\"name\": \"Pomodoro\"", std::string("\"name\": \"A") + awkward + "B\"")
                                                          : With("\"description\": \"A timer in a side panel.\"", std::string("\"description\": \"A") + awkward + "B\"");
      Check(!Base(text).Read().ok, std::string(key) + " with " + awkward + " is refused");
    }
    Check(!Base(With("\"title\": \"Focus stats\"", std::string("\"title\": \"A") + awkward + "B\"")).Read().ok, std::string("a page's title with ") + awkward + " is refused");
    Check(!Base(With("\"id\": \"alex.pomodoro\"", std::string("\"id\": \"alex.a") + awkward + "b\"")).Read().ok, std::string("an id with ") + awkward + " is refused");
  }
  // Keys of an object that are not what they look like.
  Check(!Base(With("\"v\": 1,", "\"v\": 1, \"i\\u0000d\": 1,")).Read().ok, "a key with a NUL is an unknown key");
  const ModReading odd_key = Base(With("\"v\": 1,", "\"v\": 1, \"x\\u202ey\": 1,")).Read();
  Check(!odd_key.ok, "a key with an override is an unknown key");
  for (const ModProblem& problem : odd_key.problems) Check(problem.message.find("\xe2\x80\xae") == std::string::npos, "and it is shown escaped: " + problem.message);
  // Every string of a manifest is printed with its invisible characters escaped.
  const ModReading shown = Base(With("\"spaces.read\"", "\"spaces.\\u202eread\"")).Read();
  Check(!shown.ok, "an unknown permission with an override is refused");
  for (const ModProblem& problem : shown.problems) Check(problem.message.find("\xe2\x80\xae") == std::string::npos && problem.key.find("\xe2\x80\xae") == std::string::npos, "and it is shown escaped");
  // A million bytes of manifest, and files of enormous names, are cut before they cost anything.
  {
    const std::string huge(2 * 1024 * 1024, 'x');
    Dir dir = Base();
    dir.files["manifest.json"] = huge;
    Check(!dir.Read().ok, "a manifest of 2 MiB is refused");
  }
  Check(!ParseModManifest(std::string(10 * 1024 * 1024, '{'), "alex.pomodoro").ok, "ten million braces are refused");
  Check(!ParseModManifest(std::string(1000, '\0'), "alex.pomodoro").ok, "a thousand NULs are refused");
  // A folder name that is not UTF-8, or that holds a control character.
  {
    Dir dir = Base();
    dir.name = "alex.pomo\xff";
    const ModReading reading = dir.Read();
    Check(!reading.ok, "a folder name that is not UTF-8 is refused");
    for (const ModProblem& problem : reading.problems) Check(problem.message.find('\xff') == std::string::npos, "and shown escaped");
  }
}

// ---- Each limit at its edge, and what the gate says of each method ----

bool SaysNotJson(const ModReading& reading) {
  for (const ModProblem& problem : reading.problems) {
    if (problem.message.find("is not JSON this Crescent reads") != std::string::npos) return true;
  }
  return false;
}

void Edges() {
  const std::string widget_line = "\"sidebar_widget\": [{ \"id\": \"timer\", \"title\": \"Pomodoro\", \"on_click\": \"panel\" }],";
  const auto widgets = [&](size_t count) {
    std::string list = "\"sidebar_widget\": [";
    for (size_t i = 0; i < count; ++i) list += std::string(i ? ", " : "") + "{ \"id\": \"w" + std::to_string(i) + "\", \"title\": \"W\", \"on_click\": \"event\" }";
    return Base(Replace(kBase, widget_line, list + "],")).Read();
  };
  Check(widgets(kMaxModWidgets).ok, "8 widgets are read");
  Refused(widgets(kMaxModWidgets + 1), ModProblemCode::kEntry, "crescent.entries.sidebar_widget", "1 to 8", "9 widgets");
  const std::string page_line = "\"page\": [{ \"id\": \"stats\", \"path\": \"stats.html\", \"title\": \"Focus stats\" }]";
  const auto pages = [&](size_t count) {
    std::string list = "\"page\": [";
    for (size_t i = 0; i < count; ++i) list += std::string(i ? ", " : "") + "{ \"id\": \"p" + std::to_string(i) + "\", \"path\": \"stats.html\", \"title\": \"P\" }";
    return Base(Replace(kBase, page_line, list + "]")).Read();
  };
  Check(pages(kMaxModPages).ok, "16 pages are read");
  Refused(pages(kMaxModPages + 1), ModProblemCode::kEntry, "crescent.entries.page", "1 to 16", "17 pages");
  const auto scripts = [&](size_t count) {
    std::string list = "\"content_scripts\": [";
    for (size_t i = 0; i < count; ++i) list += std::string(i ? ", " : "") + "{\"matches\": [\"https://a.com/*\"]}";
    return Base(With("\"side_panel\"", list + "], \"side_panel\"")).Read();
  };
  Check(scripts(kMaxContentScripts).ok, "50 content scripts are read: " + Dump(scripts(kMaxContentScripts).problems));
  Refused(scripts(kMaxContentScripts + 1), ModProblemCode::kManifest, "content_scripts", "limit is 50", "51 content scripts");

  // The manifest may be 32 levels deep, the root included.
  const auto nested = [&](size_t levels) { return Base(With("\"alarms\"]", "\"alarms\"], \"x\": " + std::string(levels, '[') + std::string(levels, ']'))).Read(); };
  Check(!SaysNotJson(nested(31)), "31 arrays inside the root are 32 levels, and read");
  Check(SaysNotJson(nested(32)), "32 arrays inside the root are 33 levels, and not");

  // A manifest without an id is told so once: the id of the item is not complained about again.
  const ModReading no_id = Base(With("\"id\": \"alex.pomodoro\",", "")).Read();
  size_t id_problems = 0;
  for (const ModProblem& problem : no_id.problems) id_problems += problem.code == ModProblemCode::kId ? 1 : 0;
  Check(!no_id.ok && id_problems == 1, "a missing id is one ID problem: " + Dump(no_id.problems));

  // A manifest with no crescent key is not a mod, and is told so once: the empty id the item would complain about is not another problem.
  {
    Dir dir = Base(R"({"manifest_version": 3, "name": "Plain", "version": "1"})");
    const ModReading plain = dir.Read();
    Check(!plain.ok && Find(plain.problems, ModProblemCode::kManifest, "crescent") != nullptr && plain.problems.size() == 1, "no crescent key is one problem: " + Dump(plain.problems));
  }

  // Every method of chrome.crescent and the permission it needs, written out: the table is not checked against itself.
  const std::vector<std::pair<std::string, std::string>> gate = {
      {"spaces.list", "spaces.read"},        {"spaces.getActive", "spaces.read"}, {"spaces.onChanged", "spaces.read"}, {"spaces.onActiveChanged", "spaces.read"},
      {"tabs.list", "tabs.read"},            {"tabs.getSpace", "tabs.read"},      {"pins.list", "pins.read"},          {"folders.list", "folders.read"},
      {"tabs.open", "tabs.open"},            {"pins.add", "pins.write"},          {"spaces.switch", "spaces.switch"},  {"widgets.set", "widgets"},
      {"widgets.onClicked", "widgets"},      {"pages.list", "pages"},             {"pages.setSection", "pages"},       {"pages.onShown", "pages"},
      {"history.visited", "history.visited"}, {"history.search", "history.search"},
  };
  Check(gate.size() == 18, "eighteen methods are written out");
  for (const auto& [method, permission] : gate) {
    const std::optional<std::string_view> needs = ModApiPermissionFor(method);
    Check(needs && *needs == permission, method + " needs " + permission);
  }
}

// ---- Which keys a mod may use ----

// A manifest with `extra` members before side_panel.
std::string WithKey(const std::string& extra) { return With("\"side_panel\"", extra + ", \"side_panel\""); }

void Keys() {
  // Each key that a mod may not use is an error that names it, with the reason where there is one.
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"chrome_url_overrides", "{\"newtab\": \"start.html\"}"}, {"externally_connectable", "{\"ids\": [\"*\"]}"},         {"update_url", "\"https://a.com/u.xml\""},
      {"key", "\"MIIB\""},                                      {"oauth2", "{\"client_id\": \"x\"}"},                      {"sandbox", "{\"pages\": [\"s.html\"]}"},
      {"devtools_page", "\"devtools.html\""},                   {"chrome_settings_overrides", "{\"homepage\": \"https://a.com\"}"},
      {"web_accessible_resources", "[{\"resources\": [\"panel.html\"], \"matches\": [\"https://a.com/*\"]}]"},
      {"commands", "{\"run\": {\"suggested_key\": {\"default\": \"Ctrl+Shift+Y\"}}}"}, {"omnibox", "{\"keyword\": \"pomo\"}"},
      {"declarative_net_request", "{\"rule_resources\": []}"},   {"storage", "{\"managed_schema\": \"schema.json\"}"},   {"file_browser_handlers", "[]"},
  };
  Check(refused.size() == 14, "fourteen keys are refused by name");
  for (const auto& [name, value] : refused) {
    const ModReading reading = Base(WithKey("\"" + name + "\": " + value)).Read();
    Refused(reading, ModProblemCode::kRefusedKey, name, "is not allowed in a mod: ", name + " is refused");
    const ModProblem* found = Find(reading.problems, ModProblemCode::kRefusedKey, name);
    Check(found != nullptr && found->message.find(name + " is not allowed") == 0 && found->message.size() > name.size() + 30, name + " is refused with a reason: " + (found ? found->message : ""));
    // Nothing else is wrong with the mod, so this is the only error.
    Check(reading.error_count == 1, name + " is the only error: " + Dump(reading.problems));
  }
  // Every other key is refused too, by name: Chromium's that it does not read, ones that look like keys and ones that are only misspelt.
  for (const char* name : {"permission", "Name", "background_page", "content_security_policies", "app", "automation", "chrome_url_override", "theme", "tts_engine", "sidebar_action",
                           "browser_action", "page_action", "manifest_v2", "x-test", "differential_fingerprint", "requirements", "system_indicator", "input_components", "ime"}) {
    const ModReading reading = Base(WithKey(std::string("\"") + name + "\": 1")).Read();
    Refused(reading, ModProblemCode::kRefusedKey, name, "is not a key a mod may use", std::string("an unknown key: ") + name);
    Check(reading.error_count == 1, std::string(name) + " is the only error");
  }
  const ModReading odd = Base(WithKey("\"x\\u202ey\": 1")).Read();
  Check(!odd.ok, "an unknown key with an override is refused");
  for (const ModProblem& problem : odd.problems) Check(problem.message.find("\xe2\x80\xae") == std::string::npos, "and shown escaped");

  // The keys it may use, written out, read without a problem.
  Dir all = Base(With("\"description\": \"A timer in a side panel.\",",
                      "\"description\": \"A timer in a side panel.\", \"version_name\": \"first\", \"short_name\": \"Pomo\", \"homepage_url\": \"https://a.com\", "
                      "\"minimum_chrome_version\": \"120\", \"icons\": {\"16\": \"icons/i.png\", \"48\": \"icons/j.webp\"}, \"incognito\": \"not_allowed\", "
                      "\"options_ui\": {\"page\": \"options.html\", \"open_in_tab\": true}, \"options_page\": \"options.html\", "
                      "\"action\": {\"default_popup\": \"popup.html\", \"default_title\": \"Pomodoro\", \"default_icon\": \"icons/i.png\"},"));
  all.files["icons/i.png"] = "x";
  all.files["icons/j.webp"] = "x";
  all.files["options.html"] = "x";
  all.files["popup.html"] = "x";
  const ModReading allowed = all.Read();
  Check(allowed.ok && allowed.problems.empty(), "every key a mod may use is read: " + Dump(allowed.problems));
  Check(allowed.manifest && allowed.manifest->file_refs.size() >= 8, "and the files they name are checked");
  // Their nested keys are only the ones it knows.
  struct Nested {
    const char* what;
    std::string text;
    const char* key;
  };
  const std::vector<Nested> nested = {
      {"background.scripts", With("\"service_worker\": \"worker.js\"", "\"service_worker\": \"worker.js\", \"scripts\": [\"worker.js\"]"), "background.scripts"},
      {"background.persistent", With("\"service_worker\": \"worker.js\"", "\"service_worker\": \"worker.js\", \"persistent\": true"), "background.persistent"},
      {"background.page", With("\"service_worker\": \"worker.js\"", "\"service_worker\": \"worker.js\", \"page\": \"b.html\""), "background.page"},
      {"side_panel.other", With("\"default_path\": \"panel.html\"", "\"default_path\": \"panel.html\", \"x\": 1"), "side_panel.x"},
      {"action.other", WithKey("\"action\": {\"default_popup\": \"panel.html\", \"x\": 1}"), "action.x"},
      {"options_ui.chrome_style", WithKey("\"options_ui\": {\"page\": \"panel.html\", \"chrome_style\": true}"), "options_ui.chrome_style"},
  };
  for (const Nested& each : nested) {
    const ModReading reading = Base(each.text).Read();
    Refused(reading, ModProblemCode::kManifest, each.key, "is not a key of version 1", each.what);
  }
  // Icons are pictures that are files of the mod.
  Refused(Base(WithKey("\"icons\": {\"16\": \"icons/i.txt\"}")).Read(), ModProblemCode::kEntry, "icons.16", ".png", "an icon that is not a picture");
  Refused(Base(WithKey("\"icons\": {\"16\": \"icons/i.png\"}")).Read(), ModProblemCode::kEntry, "icons.16", "not one of the mod's files", "an icon that is not there");
  Refused(Base(WithKey("\"icons\": [\"a.png\"]")).Read(), ModProblemCode::kManifest, "icons", "must be a file or an object", "icons a list");
  Refused(Base(WithKey("\"icons\": {\"16\": 16}")).Read(), ModProblemCode::kManifest, "icons.16", "must be text", "an icon a number");
  Refused(Base(WithKey("\"action\": {\"default_icon\": 3}")).Read(), ModProblemCode::kManifest, "action.default_icon", "must be a file or an object", "a default icon a number");
  Refused(Base(WithKey("\"options_page\": \"missing.html\"")).Read(), ModProblemCode::kEntry, "options_page", "not one of the mod's files", "an options page that is not there");
  Refused(Base(WithKey("\"options_ui\": {\"page\": \"missing.html\"}")).Read(), ModProblemCode::kEntry, "options_ui.page", "not one of the mod's files", "an options_ui page that is not there");
  Refused(Base(WithKey("\"action\": {\"default_popup\": \"missing.html\"}")).Read(), ModProblemCode::kEntry, "action.default_popup", "not one of the mod's files", "a popup that is not there");
  Refused(Base(WithKey("\"short_name\": 4")).Read(), ModProblemCode::kManifest, "short_name", "must be text", "a short name a number");

  // incognito: only "not_allowed".
  for (const char* value : {"\"spanning\"", "\"split\"", "\"NOT_ALLOWED\"", "true", "{}", "\"\""}) {
    Refused(Base(WithKey(std::string("\"incognito\": ") + value)).Read(), ModProblemCode::kRefusedKey, "incognito", "not_allowed", std::string("incognito ") + value);
  }

  // background.type: classic and module, and nothing else.
  for (const char* type : {"classic", "module"}) {
    const ModReading reading = Base(With("\"service_worker\": \"worker.js\"", std::string("\"service_worker\": \"worker.js\", \"type\": \"") + type + "\"")).Read();
    Check(reading.ok && reading.problems.empty(), std::string("background.type ") + type + " is read: " + Dump(reading.problems));
  }
  for (const char* type : {"\"invalid\"", "\"Module\"", "\"\"", "1", "true", "null", "[]"}) {
    Refused(Base(With("\"service_worker\": \"worker.js\"", std::string("\"service_worker\": \"worker.js\", \"type\": ") + type)).Read(), ModProblemCode::kManifest, "background.type",
            "must be \"classic\" or \"module\"", std::string("background.type ") + type);
  }

  // activeTab (the page a person is on) and the network permissions are not among the permissions a mod may hold, so a mod that asks about history cannot have them
  // either: each is refused by name, however the mod asks.
  const std::string history_perm = "\"optional_permissions\": [\"pins.read\"]";
  const std::string history_sites = "\"optional_permissions\": [\"history.visited\"], \"history_hosts\": [\"youtube.com\"]";
  const auto history_with = [&](const std::string& list_edit) { return Base(Replace(With(history_perm, history_sites), "\"alarms\"]", list_edit)).Read(); };
  for (const char* name : {"activeTab", "webRequest", "declarativeNetRequest", "declarativeNetRequestWithHostAccess"}) {
    Refused(history_with(std::string("\"alarms\", \"") + name + "\"]"), ModProblemCode::kPermission, "permissions[4]", "not available to mods yet", std::string(name) + " beside a history permission");
  }
  const std::string sites_alone = Replace(With(history_perm, history_perm + ", \"history_hosts\": [\"youtube.com\"]"), "\"alarms\"]", "\"alarms\", \"activeTab\"]");
  Refused(Base(sites_alone).Read(), ModProblemCode::kPermission, "permissions[4]", "not available to mods yet", "activeTab beside history_hosts");
  // "tabs" is no limit of history.
  const ModReading with_tabs = history_with("\"alarms\", \"tabs\"]");
  Check(with_tabs.ok, "tabs beside a history permission reads: " + Dump(with_tabs.problems));
}

// ---- The list of problems is not what decides ----

void Capped() {
  // 60 warnings come first, and an error after them: the list keeps 50 warnings and not the error, and the mod is still invalid.
  std::string keys;
  for (int i = 0; i < 60; ++i) keys += ", \"k" + std::to_string(i) + "\": 1";
  const std::string scripts = "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"]" + keys + "}]";
  const std::string no_title = Replace(With("\"side_panel\"", scripts + ", \"side_panel\""), "\"panel\": { \"title\": \"Pomodoro\", \"icon\"", "\"panel\": { \"icon\"");
  const ModReading reading = Base(no_title).Read();
  Check(reading.problems.size() == kMaxCodeProblems, "the list is full: " + std::to_string(reading.problems.size()));
  Check(std::all_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& problem) { return problem.warning; }), "and holds warnings only");
  Check(reading.warning_count == 60 && reading.error_count == 1, "but the counts are of all of them: " + std::to_string(reading.warning_count) + " warnings, " + std::to_string(reading.error_count) + " errors");
  Check(reading.more_problems == 11, "eleven are not listed: " + std::to_string(reading.more_problems));
  Check(!reading.ok && reading.HasErrors() && !reading.item && reading.hash.empty(), "the mod is invalid, whatever the list holds");
  const ModParse parse = ParseModManifest(no_title, "alex.pomodoro");
  Check(!parse.ok && parse.HasErrors() && parse.error_count == 1 && parse.warning_count == 60, "the parse says so too");
  // Warnings alone, past the list, leave a valid mod.
  const ModReading only = Base(With("\"side_panel\"", scripts + ", \"side_panel\"")).Read();
  Check(only.ok && only.item && !only.HasErrors() && only.warning_count == 60 && only.error_count == 0 && only.more_problems == 10, "60 warnings and no error is a valid mod: " + std::to_string(only.more_problems));
  // The error that comes after them may be one of the code item's: a link.
  Dir linked = Base(With("\"side_panel\"", scripts + ", \"side_panel\""));
  linked.files["l"] = "x";
  linked.links = {"l"};
  const ModReading link = linked.Read();
  Check(!link.ok && link.HasErrors() && link.error_count == 1 && link.warning_count == 60 && !link.item, "a link after 60 warnings is invalid: " + std::to_string(link.error_count));
  // More errors of the item than the list can hold are all counted.
  Dir many_links = Base();
  for (int i = 0; i < 60; ++i) {
    many_links.files["l" + std::to_string(i)] = "x";
    many_links.links.push_back("l" + std::to_string(i));
  }
  const ModReading links = many_links.Read();
  Check(!links.ok && links.error_count == 60 && links.problems.size() == kMaxCodeProblems && links.more_problems == 10, "sixty links are sixty errors, fifty listed: " + std::to_string(links.error_count) + ", " + std::to_string(links.more_problems));
  // And one that is a missing file of the manifest.
  Dir missing = Base(With("\"side_panel\"", scripts + ", \"side_panel\""));
  missing.files.erase("panel.html");
  const ModReading gone = missing.Read();
  Check(!gone.ok && gone.error_count >= 1 && gone.warning_count == 60, "a missing file after 60 warnings is invalid");
  // Errors beyond the list count too: the sum of both.
  std::string many_kinds = "\"kinds\": [";
  for (int i = 0; i < 3000; ++i) many_kinds += std::string(i ? "," : "") + "\"x\"";
  many_kinds += "]";
  const ModReading flood = Base(Replace(With("\"side_panel\"", scripts + ", \"side_panel\""), "\"kinds\": [\"panel\", \"sidebar_widget\", \"start_page\", \"page\"]", many_kinds)).Read();
  Check(!flood.ok && flood.error_count > 3000 && flood.warning_count == 60 && flood.problems.size() + flood.more_problems == flood.error_count + flood.warning_count, "every problem is counted once, listed or not");
}

// ---- Warnings ----

void Warnings() {
  Warned(Base(With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"bogus\": 1}], \"side_panel\"")).Read(), ModProblemCode::kManifest, "content_scripts[0].bogus",
         "Chromium ignores it", "an unknown key of a content script");
  Warned(Base(With("\"spaces.switch\", \"widgets\"", "\"spaces.switch\"")).Read(), ModProblemCode::kPermission, "crescent.permissions", "without the \"widgets\" permission",
         "widgets with nothing to fill them");
  Check(Base(With("\"spaces.switch\", \"widgets\"", "\"spaces.switch\", \"widgets\"")).Read().problems.empty(), "and none with it");
  // A warning is not an error: the mod still reads and has its item.
  const ModReading reading = Base(With("\"spaces.switch\", \"widgets\"", "\"spaces.switch\"")).Read();
  Check(reading.ok && reading.item && !reading.hash.empty() && !reading.HasErrors(), "a mod with only warnings has its hash");
}

// ---- Round three: what the permission table lets through, a manifest with two names, ports ----

void ChromiumPermissions() {
  // The list is this one: a name taken out or put in is a decision, so it is written here too.
  std::vector<std::string> names;
  for (const ChromiumPermission& permission : kChromiumPermissions) names.emplace_back(permission.name);
  Equal(names, {"crescent", "sidePanel", "storage", "alarms", "idle", "notifications", "clipboardWrite", "tabs"}, "the permissions of Chromium's that a mod may hold");
  // The sentences are these, word for word.
  const std::vector<std::pair<std::string, std::string>> sentences = {
      {"crescent", "Use Crescent's API for mods"},
      {"sidePanel", "Show a panel beside your page"},
      {"storage", "Keep its own data"},
      {"alarms", "Run on a timer"},
      {"idle", "Know when you are away"},
      {"notifications", "Show notifications"},
      {"clipboardWrite", "Put text on your clipboard"},
      {"tabs", "See the addresses, titles and icons of your open tabs, also while they load"},
  };
  for (const auto& [name, sentence] : sentences) {
    const ChromiumPermission* found = FindChromiumPermission(name);
    Check(found != nullptr && found->sentence == sentence, name + ": its sentence is \"" + sentence + "\"");
  }
  // Each name in the table reads, required (and optional where it is not in the base's list already), and the approval prompt says its sentence.
  for (const ChromiumPermission& permission : kChromiumPermissions) {
    const std::string name(permission.name);
    const bool in_base = name == "crescent" || name == "sidePanel" || name == "storage" || name == "alarms";
    const ModReading read = Base(in_base ? kBase : With("\"alarms\"]", "\"alarms\", \"" + name + "\"]")).Read();
    Check(read.ok && read.item, name + ": reads: " + Dump(read.problems));
    if (!read.item) continue;
    Check(FindChromiumPermission(name) == &permission, name + ": is found by its name");
    // "crescent" is no line of its own in a first version (the mod's own permissions say what it does), so the prompt is asked as a later version of a mod without it.
    CodeItem before = *read.item;
    std::erase(before.permissions.chrome, name);
    const CodePrompt prompt = DescribeCodeItem(&before, *read.item);
    const auto ask = std::find_if(prompt.asks.begin(), prompt.asks.end(), [&](const CodeAsk& each) { return each.kind == CodeAskKind::kBrowser && each.name == name; });
    Check(ask != prompt.asks.end() && ask->text == permission.sentence, name + ": the prompt says \"" + std::string(permission.sentence) + "\"");
    // Only "tabs" may be asked for later; "crescent" has its own rule, and every other is refused in optional_permissions by name.
    const ModReading optional = Base(With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"" + name + "\"]")).Read();
    if (name != "tabs") {
      Check(!optional.ok && !optional.item, name + ": is refused in optional_permissions");
      if (name != "crescent") {
        const ModProblem* refused = Find(optional.problems, ModProblemCode::kPermission, "optional_permissions[0]");
        Check(refused != nullptr && refused->message.find("may not be in optional_permissions") != std::string::npos && refused->message.find(name) != std::string::npos,
              name + ": and the message says so: " + Dump(optional.problems));
      }
    } else {
      Check(optional.ok && optional.item, name + ": reads as optional: " + Dump(optional.problems));
      if (optional.item) {
        const CodePrompt later = DescribeCodeItem(nullptr, *optional.item);
        const auto found = std::find_if(later.asks.begin(), later.asks.end(), [&](const CodeAsk& each) { return each.kind == CodeAskKind::kBrowser && each.name == name; });
        Check(found != later.asks.end() && found->later && found->text == std::string(permission.sentence) + ", may ask for later", name + ": optional says the same sentence, as one it asks for later");
      }
    }
  }
  // Nothing else is a name of a permission: each of these is an error that names it, in either list, and the mod makes no item. The table's names are exact.
  for (const char* const word : {"windows", "Windows", "management", "history", "downloads", "bookmarks", "cookies", "webNavigation", "proxy", "tabCapture", "tabs ", "TABS", "Tabs",
                                  "webRequestBlocking", "webRequestAuthProvider", "declarativeNetRequestFeedback", "declarativeNetRequestFeedback2", "pageCapture", "privacy",
                                  "system.cpu", "unknownThing", "contextMenus", "activeTab", "webRequest", "scripting", "declarativeNetRequest", "declarativeNetRequestWithHostAccess",
                                  "unlimitedStorage"}) {
    const std::string name(word);
    for (const bool optional : {false, true}) {
      const ModReading read = Base(optional ? With("\"alarms\"]", "\"alarms\"], \"optional_permissions\": [\"" + name + "\"]") : With("\"alarms\"]", "\"alarms\", \"" + name + "\"]")).Read();
      const std::string key = optional ? "optional_permissions[0]" : "permissions[4]";
      const ModProblem* found = Find(read.problems, ModProblemCode::kPermission, key);
      Check(found != nullptr && !read.ok && !read.item && read.hash.empty(), name + (optional ? " (optional)" : "") + ": refused with a PERMISSION problem naming it: " + Dump(read.problems));
      if (found != nullptr && name != "tabs ") Check(found->message.find(name) != std::string::npos, name + ": the message names it: " + found->message);
    }
  }
  // The one message, for every name that is not in the table.
  for (const char* const word : {"contextMenus", "activeTab", "webRequest", "scripting", "declarativeNetRequest", "declarativeNetRequestWithHostAccess", "unlimitedStorage"}) {
    const ModReading cut = Base(With("\"alarms\"]", std::string("\"alarms\", \"") + word + "\"]")).Read();
    const ModProblem* found = Find(cut.problems, ModProblemCode::kPermission, "permissions[4]");
    Check(found != nullptr && found->message.find(std::string("“") + word + "”, which is not available to mods yet") != std::string::npos, std::string(word) + ": not available to mods yet: " + Dump(cut.problems));
  }
  // "windows" is Chromium's own name for "tabs": the message says so.
  const ModReading windows = Base(With("\"alarms\"]", "\"alarms\", \"windows\"]")).Read();
  const ModProblem* said = Find(windows.problems, ModProblemCode::kPermission, "permissions[4]");
  Check(said != nullptr && said->message.find("\"tabs\"") != std::string::npos, "windows is refused with \"use tabs\": " + Dump(windows.problems));
  // Two of them: both are counted and named.
  const ModReading two = Base(With("\"alarms\"]", "\"alarms\", \"management\", \"cookies\"]")).Read();
  Check(two.error_count == 2 && Find(two.problems, ModProblemCode::kPermission, "permissions[4]") != nullptr && Find(two.problems, ModProblemCode::kPermission, "permissions[5]") != nullptr,
        "each is an error of its own: " + Dump(two.problems));
}

void HardLinkedManifest() {
  Dir dir = Base();
  dir.hard_links = {"manifest.json"};
  const ModReading reading = dir.Read();
  Check(!reading.ok && !reading.item && reading.hash.empty(), "a manifest with a second name makes no item");
  Check(Find(reading.problems, ModProblemCode::kManifest, "manifest.json") != nullptr && reading.problems.size() == 1 && reading.error_count == 1,
        "and says so once, and nothing else of it: " + Dump(reading.problems));
  // Nothing in it was read: not the name, the id, the description, and not a problem it would have had.
  Check(!reading.manifest, "no name or description of it is parsed");
  Dir broken = Base("{ not json");
  broken.hard_links = {"manifest.json"};
  const ModReading unparsed = broken.Read();
  Check(unparsed.problems.size() == 1 && unparsed.problems[0].message.find("more than one name") != std::string::npos, "a hard-linked manifest is not even parsed: " + Dump(unparsed.problems));
  // Without bytes too.
  Dir bare = Base();
  bare.hard_links = {"manifest.json"};
  std::vector<CodeFileInput> inputs = bare.Inputs();
  for (CodeFileInput& input : inputs) {
    if (input.path == "manifest.json") input.bytes.reset();
  }
  const ModReading none = ReadModFolder({bare.name, inputs});
  Check(none.problems.size() == 1 && none.problems[0].message.find("more than one name") != std::string::npos, "the same without its bytes: " + Dump(none.problems));
}

void Ports() {
  // A mod names a site without a port: an explicit port and ":*" are refused in every list that names sites, by name, and a site without one reads.
  const std::vector<std::pair<std::string, std::function<std::string(const std::string&)>>> places = {
      {"host_permissions", [](const std::string& pattern) { return With("\"alarms\"]", "\"alarms\"], \"host_permissions\": [\"" + pattern + "\"]"); }},
      {"optional_host_permissions", [](const std::string& pattern) { return With("\"alarms\"]", "\"alarms\"], \"optional_host_permissions\": [\"" + pattern + "\"]"); }},
      {"content_scripts[0].matches",
       [](const std::string& pattern) { return With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"" + pattern + "\"]}], \"side_panel\""); }},
      {"content_scripts[0].exclude_matches",
       [](const std::string& pattern) {
         return With("\"side_panel\"", "\"content_scripts\": [{\"matches\": [\"https://a.com/*\"], \"exclude_matches\": [\"" + pattern + "\"]}], \"side_panel\"");
       }},
  };
  for (const auto& [place, make] : places) {
    const bool script = place.starts_with("content_scripts");
    const ModProblemCode code = script ? ModProblemCode::kManifest : ModProblemCode::kPermission;
    for (const char* const pattern : {"https://example.test:8443/*", "https://example.test:*/*", "https://example.test:443/*", "http://example.test:80/x", "*://example.test:1/*",
                                      "https://*.example.test:8443/*", "https://EXAMPLE.test:8443/*"}) {
      Refused(Base(make(pattern)).Read(), code, place + "[0]", "names a port", place + ": " + pattern);
    }
    for (const char* const pattern : {"https://example.test/*", "https://*.example.test/*", "*://example.test/*", "https://example.test/a:b/*"}) {
      const ModReading read = Base(make(pattern)).Read();
      Check(read.ok && read.item, place + ": " + pattern + " reads: " + Dump(read.problems));
    }
  }
  // A port in the second pattern is the one named.
  const ModReading second = Base(With("\"alarms\"]", "\"alarms\"], \"host_permissions\": [\"https://a.com/*\", \"https://b.com:99/*\"]")).Read();
  Refused(second, ModProblemCode::kPermission, "host_permissions[1]", "https://b.com:99/*", "a port in the second pattern");
  Check(second.error_count == 1, "and it is the only error");
  // What the comparison of the code item does with ports is left as it is: another string is a gain, wider or narrower, which is the safe side.
}


}  // namespace

int main() {
  PermissionTable();
  Ids();
  GoodMod();
  Refusals();
  NotJson();
  NewerVersion();
  History();
  Csp();
  Files();
  Conversion();
  Staging();
  StagedReading();
  Skeletons();
  Hostile();
  Edges();
  Keys();
  Capped();
  Warnings();
  ChromiumPermissions();
  HardLinkedManifest();
  Ports();
  std::printf("mod_manifest: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
