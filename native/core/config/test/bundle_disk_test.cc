// Copyright 2026 Crescent Authors. MIT License.
// Tests for bundle_disk.h, in temporary folders: what is here as the files have it (and what cannot be read is "not known"), a file saved on one computer and opened on another,
// each write and each refusal, a change between the look and the write and right before the last step, a stop after each step and what the next run removes, a hidden folder that no
// record names, and every call of the file layer failing once. The argument is the folder of what ships with Crescent.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "native/core/config/bundle_disk.h"
#include "native/core/config/code_quarantine.h"
#include "native/core/config/internal.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/fs/fs.h"

using namespace crescent::config;
namespace fs = crescent::fs;

namespace {

int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok && ++g_failures <= 60) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 1200).c_str());
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
void CheckHas(const std::string& text, const std::string& part, const std::string& what) { Check(Has(text, part), what + ": \"" + text + "\" has no \"" + part + "\""); }

std::string g_defaults;

void Put(const std::string& path, const std::string& text) {
  std::error_code error;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
  std::ofstream(path, std::ios::binary) << text;
}
std::string Read(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}
bool There(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}
unsigned ModeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
}
// Every file and folder below `root`, with the bytes of the files.
std::map<std::string, std::string> Tree(const std::string& root) {
  std::map<std::string, std::string> tree;
  std::error_code error;
  for (auto it = std::filesystem::recursive_directory_iterator(root, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
    const std::string name = it->path().string().substr(root.size() + 1);
    tree[name] = it->is_symlink() ? "link" : it->is_directory() ? "folder" : "file " + Read(it->path().string());
  }
  return tree;
}
std::vector<std::string> HiddenIn(const std::string& root) {
  std::vector<std::string> hidden;
  for (const auto& [name, what] : Tree(root)) {
    const std::string last = name.substr(name.rfind('/') + 1);
    if (last.starts_with(".crescent-")) hidden.push_back(name);
  }
  return hidden;
}

const char kThemeText[] = "name = \"Harbor\"\nbase = \"prism\"\n";
const char kDockText[] = "name = \"Dock\"\nbase = \"harbor\"\n";
const char kBoostText[] = "name = \"Wide mail\"\nenabled = true\nsites = [\"mail.example.com\"]\n";
const char kCommandsText[] =
    "{\n  // mine\n  \"commands\": [\n    {\"id\": \"user.standup\", \"title\": \"Standup\", \"aliases\": [\"standup\"], \"url\": \"https://example.com/standup\"}\n  ]\n}\n";
const char kKeysText[] = "[all]\n\"Mod+Shift+U\" = \"user.standup\"\n";

// One computer: its folders, all below a temporary one.
struct Computer {
  Computer() {
    std::string name = (std::filesystem::temp_directory_path() / "crescent-bundle-disk-XXXXXX").string();
    if (!mkdtemp(name.data())) std::exit(2);
    root = std::filesystem::canonical(name).string();
    home = root + "/home";
    config = home + "/.config/crescent";
    data = root + "/data";
    std::filesystem::create_directories(home);
    std::filesystem::create_directories(data);
  }
  Computer(const Computer&) = delete;
  Computer& operator=(const Computer&) = delete;
  ~Computer() {
    std::error_code error;
    std::filesystem::remove_all(root, error);
  }

  // Everything that can be shared, once.
  void Fill() const {
    Put(config + "/themes/harbor/crescent.toml", kThemeText);
    Put(config + "/themes/dock/crescent.toml", kDockText);
    Put(config + "/superboosts/mail.example.com/boost.toml", kBoostText);
    Put(config + "/superboosts/mail.example.com/style.css", "body { color: red }\n");
    for (const ModSkeletonFile& file : ModSkeleton("example.tidy", ModKind::kPanel)) Put(config + "/mods/example.tidy/" + file.path, file.text);
    Put(config + "/mods/example.tidy/parts/deep/one.js", "// one\n");
    Put(config + "/commands.jsonc", kCommandsText);
    Put(config + "/keybindings.toml", kKeysText);
  }

  BundlePlaces Places() const {
    BundlePlaces places;
    places.config_folder = config;
    places.home_folder = home;
    places.defaults_folder = g_defaults;
    places.data_folder = data;
    places.may_write = true;
    return places;
  }
  static BundleFacts Facts() {
    static const std::map<std::string, ThemeFile, std::less<>> shipped = [] {
      std::map<std::string, ThemeFile, std::less<>> themes;
      for (const std::string id : {"prism", "afterglow", "lumen", "eclipse", "meridian"}) themes[id] = ReadThemeFile(Read(g_defaults + "/themes/" + id + "/crescent.toml"));
      return themes;
    }();
    BundleFacts facts;
    facts.command_context.emplace();
    facts.themes_in_use.emplace();
    facts.search_keywords.emplace();
    facts.keys_in_use.emplace();
    facts.saved_keys.emplace();
    facts.shipped_themes = shipped;
    return facts;
  }
  BundleHere Look(const std::optional<std::vector<BundleName>>& look_for = std::nullopt) const {
    BundleFacts facts = Facts();
    facts.homes = std::vector<std::string>{home};
    return LookForBundle(Places(), facts, look_for);
  }

  // A stand-in for KeepConfigCopy: a copy that can be compared.
  bool Keep(const std::string& file) const {
    Put(config + "/config-backups/" + file, Read(config + "/" + file));
    return true;
  }
  // As CodeTrust::PutFromSharedFile asks the quarantine.
  std::string Quarantine(const BundleReview& review, const std::string& folder) const {
    CodeOrigin origin;
    origin.from = OriginFrom::kBundle;
    origin.file = "work.crescent-bundle";
    QuarantinePutRules rules;
    rules.may_evict = false;
    rules.expected_hash = review.hash;
    const QuarantinePut put = PutFolderInQuarantine(data, review.kind, review.id, folder, origin, 1790000000, {}, rules);
    return put.ok ? std::string() : put.problems.empty() ? std::string("no reason") : put.problems.front();
  }
  BundleHands Hands() const {
    BundleHands hands;
    hands.keep_copy = [this](const std::string& file) { return Keep(file); };
    hands.put = [this](const BundleReview& review, const std::string& folder) { return Quarantine(review, folder); };
    return hands;
  }

  std::string root, home, config, data;
};

std::string Share(const Computer& from) {
  const BundleHere here = from.Look();
  std::vector<BundleName> all;
  for (const BundleShareRow& row : ListShareable(here).rows) all.push_back(row.name);
  const MadeBundle made = MakeBundle(here, all);
  Check(made.ok, "a file is made");
  for (const BundleLeftOut& one : made.left_out) Check(false, "left out: " + one.name.id + " " + one.reason);
  return made.text;
}

// A shared file opened on `computer`, everything ticked.
struct Opened {
  explicit Opened(const Computer& computer, const std::string& text) : to(computer) {
    const std::string path = computer.root + "/work.crescent-bundle";
    Put(path, text);
    BundleRead read = ReadBundleFile(path);
    Check(read.bundle.has_value(), "the shared file reads: " + read.problem);
    if (!read.bundle) return;
    look_for = read.bundle->FoldersToRead();
    plan = PlanBundle(*std::move(read.bundle), to.Look(look_for));
    std::set<size_t> all;
    for (size_t i = 0; i < plan.items().size(); ++i) all.insert(i);
    writes = plan.Choose(all, to.Look(look_for));
  }
  size_t NumberOf(const std::string& what) const {
    for (size_t i = 0; i < writes.folders.size(); ++i) {
      if (writes.folders[i].folder == what) return i;
    }
    if (what == "commands") return writes.folders.size();
    if (what == "keys") return writes.folders.size() + (writes.commands ? 1 : 0);
    return BundleWriteCount(writes) - 1;  // the mod
  }
  BundleWritten Write(size_t number, const BundleHands& hands) const { return WriteOfBundle(to.Places(), Computer::Facts(), look_for, writes, number, hands); }
  BundleWritten Write(const std::string& what, const BundleHands& hands) const { return Write(NumberOf(what), hands); }
  BundleWritten Write(const std::string& what) const { return Write(what, to.Hands()); }

  const Computer& to;
  std::vector<BundleName> look_for;
  BundlePlan plan;
  BundleWrites writes;
};

const std::string& Work() {
  static const std::string text = [] {
    Computer mine;
    mine.Fill();
    return Share(mine);
  }();
  return text;
}

// ---- What is here ----

void WhatIsHere() {
  Computer one;
  BundleHere here = one.Look();
  Check(here.commands.state == BundleHereText::State::kAbsent && here.local_layout.state == BundleHereText::State::kAbsent, "with no config folder there is no file");
  Check(here.theme_names.whole && here.theme_names.names.empty() && here.mod_names.whole && here.folders.empty(), "and every folder is known and empty");
  Check(here.boost_sites && here.boost_sites->empty() && here.themes_in_use && here.keys_in_use && here.command_context && here.saved_keys && here.search_keywords, "nothing is left unknown");
  Check(!There(one.config), "and looking makes nothing");
  Check(here.shipped_commands.size() > 0 && here.shipped_themes.size() == 5, "what ships with Crescent is read");

  one.Fill();
  Put(one.config + "/themes/.hidden/crescent.toml", kThemeText);
  Put(one.config + "/themes/README.md", "notes\n");
  Put(one.config + "/mods/example.tidy/.git/objects/aa", "x");
  Put(one.config + "/mods/example.tidy/.note", "x");
  Put(one.config + "/superboosts/mail.example.com/boost.toml", std::string(kBoostText) + "[command.wide]\ntitle = \"Wide\"\nkey = \"Mod+Shift+M\"\n");
  Put(one.config + "/superboosts/www.example.org/style.css", "a {}\n");
  Put(one.config + "/local/commands.jsonc", "{}");
  here = one.Look();
  Check(here.commands.state == BundleHereText::State::kRead && here.commands.text == kCommandsText, "commands.jsonc is read");
  Check(here.local_commands.state == BundleHereText::State::kRead && here.local_commands.text == "{}", "local/commands.jsonc too");
  const std::set<std::string> themes(here.theme_names.names.begin(), here.theme_names.names.end());
  Check(themes == std::set<std::string>{".hidden", "README.md", "dock", "harbor"}, "every name of themes/ is there, hidden ones and files too");
  Check(here.folders.size() == 5, "and only the folders are items");
  const auto mod = std::find_if(here.folders.begin(), here.folders.end(), [](const BundleHereFolder& folder) { return folder.kind == BundleKind::kMod; });
  Check(mod != here.folders.end() && mod->problem.empty(), "the mod is read");
  if (mod != here.folders.end()) {
    const auto file = [&](const std::string& path) { return std::any_of(mod->files.begin(), mod->files.end(), [&](const BundleFile& f) { return f.path == path; }); };
    Check(file("manifest.json") && file("parts/deep/one.js") && file(".note"), "with the files in its folders");
    Check(!file(".git/objects/aa"), "and without what is in a hidden folder");
  }
  Check(here.boost_sites && here.boost_sites->size() == 2, "the sites of every SuperBoost, of one without a boost.toml its folder's name");
  Check(here.keys_in_use && here.keys_in_use->size() == 1, "and their keys");
  Check(here.themes_in_use && std::set<std::string>(here.themes_in_use->begin(), here.themes_in_use->end()) == std::set<std::string>{"harbor", "prism"}, "the bases of the themes are in use");
  Check(here.homes == std::vector<std::string>{one.home}, "the home folder is known");
  Check(one.Look(std::vector<BundleName>{{BundleKind::kTheme, "dock"}}).folders.size() == 1, "only the folders that were asked for are read");

  // What a file asks for.
  Put(one.config + "/settings.toml", "[appearance]\nlight_theme = \"day\"\n");
  Put(one.config + "/local/settings.toml", "[appearance.theme]\ndark = \"night\"\n");
  Put(one.config + "/modes/focus.toml", "[settings.appearance]\ntheme = \"calm\"\nmode = \"mono\"\n");
  here = one.Look();
  const std::set<std::string> used = here.themes_in_use ? std::set<std::string>(here.themes_in_use->begin(), here.themes_in_use->end()) : std::set<std::string>();
  Check(used == std::set<std::string>{"calm", "day", "harbor", "night", "prism"}, "settings.toml, local/settings.toml and every mode are asked for their themes");
}

void WhatCannotBeRead() {
  const auto broken = [](const std::string& what, const std::function<void(const Computer&)>& change, const std::function<bool(const BundleHere&)>& check) {
    Computer one;
    one.Fill();
    change(one);
    Check(check(one.Look()), what);
  };
  const auto linked = [](const std::string& path) {
    std::filesystem::rename(path, path + ".real");
    std::filesystem::create_symlink(path + ".real", path);
  };
  broken("a link is no file that may be replaced", [&](const Computer& c) { linked(c.config + "/commands.jsonc"); },
         [](const BundleHere& h) { return h.commands.state == BundleHereText::State::kProblem && h.commands.problem == "is a link"; });
  broken("a file with a second name neither", [](const Computer& c) { std::filesystem::create_hard_link(c.config + "/commands.jsonc", c.root + "/two"); },
         [](const BundleHere& h) { return h.commands.state == BundleHereText::State::kProblem && h.commands.text.empty(); });
  broken("a file over 1 MB is not read", [](const Computer& c) { Put(c.config + "/keybindings.toml", std::string((1u << 20) + 1, '#')); },
         [](const BundleHere& h) { return h.keybindings.state == BundleHereText::State::kProblem; });
  broken("a folder in a file's place is a problem", [](const Computer& c) { std::filesystem::create_directory(c.config + "/menus.toml"); },
         [](const BundleHere& h) { return h.menus.state == BundleHereText::State::kProblem; });
  broken("local/ that is a link", [](const Computer& c) {
    std::filesystem::create_directory(c.root + "/elsewhere");
    std::filesystem::create_symlink(c.root + "/elsewhere", c.config + "/local");
  }, [](const BundleHere& h) { return h.local_menus.state == BundleHereText::State::kProblem && h.local_commands.state == BundleHereText::State::kProblem; });
  broken("themes/ that is a link has no whole list", [&](const Computer& c) { linked(c.config + "/themes"); }, [](const BundleHere& h) { return !h.theme_names.whole && h.boost_names.whole; });
  broken("an item that is a link has a problem", [&](const Computer& c) { linked(c.config + "/themes/harbor"); }, [](const BundleHere& h) {
    return std::any_of(h.folders.begin(), h.folders.end(), [](const BundleHereFolder& f) { return f.id == "harbor" && f.problem == "is a link" && f.files.empty(); });
  });
  broken("and one with a link in it", [](const Computer& c) { std::filesystem::create_symlink("/", c.config + "/mods/example.tidy/root"); }, [](const BundleHere& h) {
    return std::any_of(h.folders.begin(), h.folders.end(), [](const BundleHereFolder& f) { return f.id == "example.tidy" && f.problem == "has a link in it" && f.files.empty(); });
  });
  broken("a SuperBoost that does not read: its sites are not known", [](const Computer& c) { Put(c.config + "/superboosts/mail.example.com/boost.toml", "sites = ["); },
         [](const BundleHere& h) { return !h.boost_sites && !h.keys_in_use && h.themes_in_use; });
  broken("nor one with a stylesheet that is refused", [](const Computer& c) { Put(c.config + "/superboosts/mail.example.com/style.css", "body { color: \xff }\n"); },
         [](const BundleHere& h) { return !h.boost_sites && !h.keys_in_use; });
  broken("nor one with a zap.css that is too large", [](const Computer& c) { Put(c.config + "/superboosts/mail.example.com/zap.css", std::string(kMaxBoostCssBytes + 1, ' ')); },
         [](const BundleHere& h) { return !h.boost_sites; });
  broken("a script that is refused does not count: the browser loads the rest", [](const Computer& c) { Put(c.config + "/superboosts/mail.example.com/script.js", "\xff"); },
         [](const BundleHere& h) { return h.boost_sites && h.boost_sites->size() == 1; });
  broken("nor of one that leads nowhere now", [](const Computer& c) { std::filesystem::create_symlink(c.root + "/gone", c.config + "/superboosts/other"); },
         [](const BundleHere& h) { return !h.boost_sites; });
  broken("but one by a name that no SuperBoost has is not asked for", [](const Computer& c) { std::filesystem::create_symlink(c.root + "/gone", c.config + "/superboosts/Not mine"); },
         [](const BundleHere& h) { return h.boost_sites && h.boost_sites->size() == 1; });
  // The browser takes the first ones by name, and no more.
  const auto many = [](const Computer& c, const std::string& is_broken) {
    std::filesystem::remove_all(c.config + "/superboosts");
    for (size_t i = 0; i <= kMaxSuperBoosts; ++i) {
      const std::string id = "b" + std::to_string(1000 + i);
      Put(c.config + "/superboosts/" + id + "/boost.toml", id == is_broken ? "sites = [" : "sites = [\"" + id + ".example.com\"]\n");
    }
  };
  broken("one too many that does not read says nothing", [&](const Computer& c) { many(c, "b" + std::to_string(1000 + kMaxSuperBoosts)); },
         [](const BundleHere& h) { return h.boost_sites && h.boost_sites->size() == kMaxSuperBoosts && h.keys_in_use; });
  broken("the last one that the browser takes does", [&](const Computer& c) { many(c, "b" + std::to_string(999 + kMaxSuperBoosts)); },
         [](const BundleHere& h) { return !h.boost_sites && !h.keys_in_use; });
  broken("a theme that does not read: its base is not known", [](const Computer& c) { Put(c.config + "/themes/dock/crescent.toml", "base = "); },
         [](const BundleHere& h) { return !h.themes_in_use && h.boost_sites; });
  broken("nor what a settings.toml with a mistake asks for", [](const Computer& c) { Put(c.config + "/settings.toml", "[appearance"); }, [](const BundleHere& h) { return !h.themes_in_use; });
  broken("nor a mode", [](const Computer& c) { Put(c.config + "/modes/focus.toml", "x ="); }, [](const BundleHere& h) { return !h.themes_in_use; });
  if (geteuid() != 0) {
    broken("a file that may not be read is no file that is not there", [](const Computer& c) { chmod((c.config + "/commands.jsonc").c_str(), 0); },
           [](const BundleHere& h) { return h.commands.state == BundleHereText::State::kProblem; });
    broken("a folder that may not be listed neither", [](const Computer& c) { chmod((c.config + "/superboosts").c_str(), 0); },
           [](const BundleHere& h) { return !h.boost_names.whole && !h.boost_sites; });
  }
  {
    Computer c;
    c.Fill();
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "readdir" && path == c.config + "/themes" ? EIO : 0; };
    const fs::ScopedFaults faults(&hook);
    const BundleHere here = c.Look();
    Check(!here.theme_names.whole && here.mod_names.whole && !here.themes_in_use, "a folder whose list ends with an error has no whole list");
  }
  Computer one;
  one.Fill();
  // What the caller does not know stays unknown, one by one.
  const auto without = [&](const std::function<void(BundleFacts&)>& forget) {
    BundleFacts facts = Computer::Facts();
    facts.homes = std::vector<std::string>{one.home};
    forget(facts);
    return LookForBundle(one.Places(), facts, std::nullopt);
  };
  Check(!without([](BundleFacts& f) { f.themes_in_use.reset(); }).themes_in_use, "themes in use");
  Check(!without([](BundleFacts& f) { f.keys_in_use.reset(); }).keys_in_use, "keys in use");
  Check(!without([](BundleFacts& f) { f.search_keywords.reset(); }).search_keywords, "the words of search engines");
  Check(!without([](BundleFacts& f) { f.saved_keys.reset(); }).saved_keys, "saved keys");
  Check(!without([](BundleFacts& f) { f.command_context.reset(); }).command_context, "the context of commands");
  const BundleHere no_home = without([](BundleFacts& f) { f.homes.reset(); });
  Check(no_home.homes.empty() && no_home.problem.empty(), "the home folder");
  const BundleShareList none_leaves = ListShareable(no_home);
  Check(!none_leaves.rows.empty() && std::all_of(none_leaves.rows.begin(), none_leaves.rows.end(), [](const BundleShareRow& row) { return Has(row.left_out, "does not know where the home folder is"); }),
        "without it nothing can be shared, and every row says why");
  const auto homes = [&](std::vector<std::string> paths) { return without([&](BundleFacts& f) { f.homes = std::move(paths); }).homes; };
  const std::string gone = one.root + "/gone";
  Check(homes({gone, one.home}) == std::vector<std::string>{gone, one.home}, "a home folder that is not there is looked for as it is written, beside the one that is");
  Check(homes({gone}).empty() && homes({}).empty() && homes({one.home, ""}).empty(), "none that is there, or one without a name: nothing may leave");
  {
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "realpath" && path == gone ? EACCES : 0; };
    const fs::ScopedFaults faults(&hook);
    Check(homes({one.home, gone}).empty(), "nor when one could not be looked at");
  }
  std::filesystem::create_symlink(one.home, one.root + "/link");
  Check(without([&](BundleFacts& f) { f.homes = std::vector<std::string>{one.root + "/link"}; }).homes == std::vector<std::string>{one.root + "/link", one.home}, "a home folder by a link counts by both paths");
  BundlePlaces damaged = one.Places();
  damaged.defaults_folder = one.root + "/nothing";
  const BundleHere here = LookForBundle(damaged, Computer::Facts(), std::nullopt);
  Check(here.commands.state == BundleHereText::State::kProblem && here.menus.state == BundleHereText::State::kProblem && here.layout.state == BundleHereText::State::kProblem,
        "without what ships with Crescent nothing can be compared");
}

void TheSharedFile() {
  Computer one;
  const std::string path = one.root + "/x.crescent-bundle";
  Equal(ReadBundleFile(path).problem, "It is not there any more", "no file");
  Equal(ReadBundleFile(one.root).problem, "It is no file", "a folder");
  mkfifo(path.c_str(), 0600);
  Equal(ReadBundleFile(path).problem, "It is no file", "a pipe is not waited on");
  unlink(path.c_str());
  Put(path, Work() + std::string(kMaxBundleBytes - Work().size(), ' '));
  Check(ReadBundleFile(path).bundle.has_value(), "16 MiB");
  Put(path, Work() + std::string(kMaxBundleBytes - Work().size() + 1, ' '));
  Equal(ReadBundleFile(path).problem, "It is larger than 16 MB", "and one byte more");
  Put(path, "x");
  Check(!ReadBundleFile(path).bundle && !ReadBundleFile(path).problem.empty(), "something else");
}

// ---- The writes ----

void AllOfItArrives() {
  Computer other;
  Opened open(other, Work());
  Check(open.writes.folders.size() == 3 && open.writes.commands && open.writes.keybindings && open.writes.review.size() == 1 && open.writes.not_written.empty(), "everything is to be written");
  std::vector<std::string> noted;
  BundleHands hands = other.Hands();
  hands.note = [&](const std::string& path, const std::string& bytes) {
    Check(Read(other.config + "/" + path) == bytes && !bytes.empty(), path + " is noted when it is there");
    noted.push_back(path);
  };
  for (size_t i = 0; i < BundleWriteCount(open.writes); ++i) {
    const BundleWritten written = open.Write(i, hands);
    Equal(written.problem + written.note, "", "write " + std::to_string(i));
    Check(BundleWriteIsReview(open.writes, i) == (i + 1 == BundleWriteCount(open.writes)), "the reviews are last");
  }
  Check(!BundleWriteIsReview(open.writes, 99), "there is no write 99");
  Equal(Read(other.config + "/themes/harbor/crescent.toml"), kThemeText, "the theme is there");
  Equal(Read(other.config + "/themes/dock/crescent.toml"), kDockText, "and the one that is built on it");
  Check(Has(Read(other.config + "/superboosts/mail.example.com/boost.toml"), "enabled = false"), "the SuperBoost is there and off");
  CheckHas(Read(other.config + "/commands.jsonc"), "user.standup", "the command");
  CheckHas(Read(other.config + "/keybindings.toml"), "Mod+Shift+U", "the key");
  Check(!There(other.config + "/mods"), "the mod is not in the config folder");
  const QuarantineListing waits = ListQuarantine(other.data);
  Check(waits.versions.size() == 1 && waits.versions.front().item == "mod.example.tidy", "it waits");
  Check(ModeOf(other.config + "/themes/harbor") == 0755 && ModeOf(other.config + "/themes/harbor/crescent.toml") == 0644, "folders and files are as others make them");
  Check(HiddenIn(other.root).empty() && Tree(other.data + "/" + kBundleRecordsFolder).empty() && Tree(other.data + "/Crescent Sync/fetch").empty(), "nothing is left over");
  Check(noted == std::vector<std::string>{"themes/harbor/crescent.toml", "themes/dock/crescent.toml", "superboosts/mail.example.com/boost.toml",
                                          "superboosts/mail.example.com/style.css", "commands.jsonc", "keybindings.toml"}, "the history hears of every file of the config folder, once");
  // Once more: it is all here.
  const std::map<std::string, std::string> before = Tree(other.config);
  Opened again(other, Work());
  Check(BundleWriteCount(again.writes) == 1 && !again.writes.review.empty(), "the second time only the mod may be put aside again");
  Check(again.Write(size_t{0}, other.Hands()).problem.empty() && ListQuarantine(other.data).versions.size() == 1 && Tree(other.config) == before, "which changes nothing");
  // What was there is kept, and stays around what is added.
  Computer third;
  Put(third.config + "/commands.jsonc", "{\n  // my own\n  \"commands\": [{\"id\": \"user.mine\", \"title\": \"Mine\", \"url\": \"https://example.net/\"}]\n}\n");
  chmod((third.config + "/commands.jsonc").c_str(), 0600);
  const std::string mine = Read(third.config + "/commands.jsonc");
  Opened add(third, Work());
  Equal(add.Write("commands").problem, "", "a command beside another");
  Equal(Read(third.config + "/config-backups/commands.jsonc"), mine, "a copy was kept first");
  const std::string now = Read(third.config + "/commands.jsonc");
  Check(Has(now, "// my own") && Has(now, "user.mine") && Has(now, "user.standup") && ModeOf(third.config + "/commands.jsonc") == 0600, "the comment, the other entry and the mode are as they were");
}

void Refusals() {
  const auto refuse = [](const std::string& what, const std::string& write, const std::string& why, const std::function<void(const Computer&)>& change,
                         const std::function<void(const Computer&)>& first = nullptr) {
    Computer other;
    Put(other.config + "/commands.jsonc", "{}\n");
    if (first) first(other);
    Opened open(other, Work());
    if (write == "themes/dock" || write == "keys") open.Write(write == "keys" ? "commands" : "themes/harbor");
    change(other);
    const std::map<std::string, std::string> before = Tree(other.root);
    const BundleWritten written = open.Write(write);
    Check(written.problem.starts_with("was not written: ") && written.problem.rfind("was not written: ") == 0 && !written.problem.ends_with("."), what + " is refused: " + written.problem);
    CheckHas(written.problem, why, what);
    std::map<std::string, std::string> after = Tree(other.root);
    std::erase_if(after, [](const auto& one) { return Has(one.first, kBundleRecordsFolder) || Has(one.first, "config-backups") || Has(one.first, "Crescent Sync"); });
    std::map<std::string, std::string> want = before;
    std::erase_if(want, [](const auto& one) { return Has(one.first, kBundleRecordsFolder) || Has(one.first, "config-backups") || Has(one.first, "Crescent Sync"); });
    Check(after == want, what + ": nothing is changed");
    Check(ListQuarantine(other.data).versions.empty(), what + ": and nothing waits");
  };
  refuse("a theme whose name came", "themes/harbor", "", [](const Computer& c) { Put(c.config + "/themes/harbor/mine", "x"); });
  refuse("a theme whose name came in capitals", "themes/harbor", "", [](const Computer& c) { Put(c.config + "/themes/Harbor/mine", "x"); });
  refuse("any new theme", "themes/harbor", "themes", [](const Computer& c) { Put(c.config + "/themes/other/crescent.toml", kThemeText); });
  refuse("a theme that something asks for by now", "themes/harbor", "", [](const Computer& c) { Put(c.config + "/settings.toml", "theme = \"harbor\"\n"); });
  refuse("a theme whose base was changed", "themes/dock", "themes/harbor", [](const Computer& c) { Put(c.config + "/themes/harbor/crescent.toml", "name = \"Other\"\nbase = \"prism\"\n"); });
  refuse("a theme whose base is gone", "themes/dock", "themes/harbor", [](const Computer& c) { std::filesystem::remove_all(c.config + "/themes/harbor"); });
  refuse("a SuperBoost beside a new one", "superboosts/mail.example.com", "superboosts", [](const Computer& c) { Put(c.config + "/superboosts/new.example/style.css", ""); });
  refuse("a SuperBoost for a site that another one is for by now", "superboosts/mail.example.com", "the sites of the SuperBoosts have changed", [](const Computer& c) {
    Put(c.config + "/superboosts/here.example/boost.toml", "sites = [\"mail.example.com\"]\n");
  }, [](const Computer& c) { Put(c.config + "/superboosts/here.example/boost.toml", "sites = [\"other.example.com\"]\n"); });
  refuse("one beside another that is for its site no more", "superboosts/mail.example.com", "the sites of the SuperBoosts have changed", [](const Computer& c) {
    Put(c.config + "/superboosts/here.example/boost.toml", "sites = [\"other.example.com\"]\n");
  }, [](const Computer& c) { Put(c.config + "/superboosts/here.example/boost.toml", "sites = [\"mail.example.com\"]\n"); });
  refuse("one beside another that does not load any more", "superboosts/mail.example.com", "the sites of the SuperBoosts have changed", [](const Computer& c) {
    Put(c.config + "/superboosts/here.example/style.css", "\xff");
  }, [](const Computer& c) { Put(c.config + "/superboosts/here.example/style.css", "a {}\n"); });
  refuse("a file that was saved", "commands", "commands.jsonc has changed", [](const Computer& c) { Put(c.config + "/commands.jsonc", "{ }\n"); });
  refuse("a file that went", "commands", "commands.jsonc", [](const Computer& c) { std::filesystem::remove(c.config + "/commands.jsonc"); });
  refuse("a file that came", "keys", "keybindings.toml", [](const Computer& c) { Put(c.config + "/keybindings.toml", "# new\n"); });
  refuse("the keys when the commands were changed", "keys", "commands.jsonc", [](const Computer& c) { Put(c.config + "/commands.jsonc", "{}\n"); });
  refuse("a file that is a link now", "commands", "commands.jsonc", [](const Computer& c) {
    std::filesystem::rename(c.config + "/commands.jsonc", c.root + "/real");
    std::filesystem::create_symlink(c.root + "/real", c.config + "/commands.jsonc");
  });
  refuse("a file that may not be written to", "commands", "may not be written to", [](const Computer& c) { chmod((c.config + "/commands.jsonc").c_str(), 0400); });
  refuse("a mod whose name came", "mod", "mods", [](const Computer& c) { Put(c.config + "/mods/example.tidy/manifest.json", "{}"); });
  refuse("a config folder that is a link now", "themes/harbor", "is a link", [](const Computer& c) {
    std::filesystem::rename(c.config, c.root + "/real");
    std::filesystem::create_symlink(c.root + "/real", c.config);
  });
  refuse("one below a link", "commands", "is a link", [](const Computer& c) {
    std::filesystem::rename(c.home + "/.config", c.root + "/real");
    std::filesystem::create_symlink(c.root + "/real", c.home + "/.config");
  });
  refuse("themes/ that is a link now", "themes/harbor", "themes", [](const Computer& c) {
    std::filesystem::create_directory(c.root + "/real");
    std::filesystem::create_symlink(c.root + "/real", c.config + "/themes");
  });

  // The keys when the commands were not written at all.
  Computer other;
  Opened open(other, Work());
  CheckHas(open.Write("keys").problem, "commands.jsonc", "a key without its command");
  Check(!There(other.config + "/keybindings.toml"), "is not written");
  // Nobody kept a copy.
  Put(other.config + "/commands.jsonc", "{}\n");
  Opened copy(other, Work());
  BundleHands hands = other.Hands();
  hands.keep_copy = [](const std::string&) { return false; };
  CheckHas(copy.Write("commands", hands).problem, "no copy", "without a copy nothing is replaced");
  Equal(Read(other.config + "/commands.jsonc"), "{}\n", "and the file is as it was");
  hands.put = nullptr;
  CheckHas(copy.Write("mod", hands).problem, "nowhere", "no review without the quarantine");
  hands.put = [](const BundleReview&, const std::string&) { return std::string("There is no room."); };
  Equal(copy.Write("mod", hands).problem, "was not written: There is no room", "what the quarantine says is passed on");
  // Safe mode, and a run that does not change the person's files.
  BundlePlaces places = other.Places();
  places.may_write = false;
  Check(!BundleCannotWrite(places).empty() && BundleCannotWrite(other.Places()).empty(), "a run that may not write says so");
  for (size_t i = 0; i < BundleWriteCount(copy.writes); ++i) {
    CheckHas(WriteOfBundle(places, Computer::Facts(), copy.look_for, copy.writes, i, other.Hands()).problem, "This run does not change", "and writes nothing");
  }
  Check(Tree(other.data).empty() || ListQuarantine(other.data).versions.empty(), "not to the quarantine either");
  // What the caller cannot say any more.
  BundleFacts facts = Computer::Facts();
  facts.themes_in_use.reset();
  Check(!WriteOfBundle(other.Places(), facts, copy.look_for, copy.writes, copy.NumberOf("themes/harbor"), other.Hands()).problem.empty(), "a fact that is not known any more stops the write");
}

// Something comes between the last look and the last step.
void AtTheLastMoment() {
  const auto at = [](const Computer& c, BundleStep when, const std::function<void()>& change) {
    BundleHands hands = c.Hands();
    hands.go_on = [when, change](BundleStep step) {
      if (step == when) change();
      return true;
    };
    return hands;
  };
  {
    Computer other;
    Opened open(other, Work());
    const BundleWritten written = open.Write("themes/harbor", at(other, BundleStep::kFilesFlushed, [&] { std::filesystem::create_directory(other.config + "/themes/harbor"); }));
    CheckHas(written.problem, "something with its name came", "an empty folder of that name is not replaced");
    Check(There(other.config + "/themes/harbor") && Tree(other.config + "/themes/harbor").empty(), "it is as it was");
    Check(HiddenIn(other.root).empty() && Tree(other.data + "/" + kBundleRecordsFolder).empty(), "and nothing is left over");
  }
  {
    Computer other;
    Opened open(other, Work());
    CheckHas(open.Write("superboosts/mail.example.com", at(other, BundleStep::kFilesFlushed, [&] { Put(other.config + "/superboosts/mail.example.com", "a file"); })).problem, "came", "nor a file");
    Equal(Read(other.config + "/superboosts/mail.example.com"), "a file", "which is as it was");
  }
  {
    Computer other;
    Opened open(other, Work());
    const BundleWritten written = open.Write("themes/harbor", at(other, BundleStep::kFileWritten, [&] { Put(other.config + "/" + HiddenIn(other.config).front() + "/mine.txt", "x"); }));
    CheckHas(written.problem, "does not hold what Crescent wrote any more", "a file that somebody puts in the hidden folder does not go along");
    CheckHas(written.note, "so it stays", "the folder is left, which is said");
    Check(!There(other.config + "/themes/harbor") && Read(other.config + "/" + HiddenIn(other.config).front() + "/mine.txt") == "x", "with the file in it");
    Computer third;
    Opened again(third, Work());
    const BundleWritten kept = again.Write("themes/harbor", at(third, BundleStep::kFilesFlushed, [&] {
      Put(third.config + "/" + HiddenIn(third.config).front() + "/mine.txt", "x");
      std::filesystem::create_directory(third.config + "/themes/harbor");
    }));
    CheckHas(kept.problem, "does not hold what Crescent wrote any more", "and when the name is taken too");
    Check(HiddenIn(third.config).size() == 1 && Read(third.config + "/" + HiddenIn(third.config).front() + "/mine.txt") == "x" &&
              There(third.config + "/" + HiddenIn(third.config).front() + "/crescent.toml"), "nothing of it is removed");
    CheckHas(kept.note, HiddenIn(third.config).front() + " is left in your config folder", "which is said");
  }
  // What gets the name is all that was written and nothing else. Without its boost.toml a SuperBoost would be on.
  for (const std::string change : {"gone", "changed", "a link", "one more"}) {
    Computer other;
    Opened open(other, Work());
    const BundleWritten written = open.Write("superboosts/mail.example.com", at(other, BundleStep::kFilesFlushed, [&] {
      const std::string hidden = other.config + "/" + HiddenIn(other.config).front(), file = hidden + "/boost.toml";
      Check(Has(Read(file), "enabled = false"), "it is written off");
      if (change == "one more") return Put(hidden + "/zap.css", "p { display: none }\n");
      std::filesystem::rename(file, other.root + "/taken");
      if (change == "changed") Put(file, kBoostText);
      if (change == "a link") std::filesystem::create_symlink(other.root + "/taken", file);
    }));
    CheckHas(written.problem, "does not hold what Crescent wrote any more", "a SuperBoost with a file that is " + change);
    Check(!There(other.config + "/superboosts/mail.example.com"), change + ": it does not get its name");
    Check(HiddenIn(other.config).size() == (change == "gone" ? 0u : 1u) && written.note.empty() == (change == "gone"), change + ": what may be somebody's stays, and is named");
  }
  {
    // The hidden name leads to another folder at the last moment.
    Computer other;
    Opened open(other, Work());
    std::string hidden;
    const BundleWritten written = open.Write("themes/harbor", at(other, BundleStep::kFilesFlushed, [&] {
      hidden = other.config + "/" + HiddenIn(other.config).front();
      std::filesystem::rename(hidden, other.root + "/moved");
      Put(hidden + "/crescent.toml", "name = \"Mine\"\n");
    }));
    CheckHas(written.problem, "is another one by now", "another folder does not get the name of the theme");
    Check(!There(other.config + "/themes/harbor") && Read(hidden + "/crescent.toml") == "name = \"Mine\"\n", "and stays as it was");
    CheckHas(written.note, "so it stays", "which is said");
    Check(Tree(other.data + "/" + kBundleRecordsFolder).size() == 1, "and the record stays with it");
  }
  {
    // So does the private folder of a mod: what has its name by the end is not removed.
    Computer other;
    Opened open(other, Work());
    std::string mine;
    open.Write("mod", at(other, BundleStep::kInPlace, [&] {
      const std::string fetch = other.data + "/Crescent Sync/fetch";
      for (const auto& entry : std::filesystem::directory_iterator(fetch)) mine = entry.path().string();
      std::filesystem::rename(mine, other.root + "/moved");
      Put(mine + "/notes.txt", "mine");
    }));
    Equal(Read(mine + "/notes.txt"), "mine", "a folder that has the name of the private one is not removed");
  }
  {
    Computer other;
    Put(other.config + "/commands.jsonc", "{}\n");
    Opened open(other, Work());
    CheckHas(open.Write("commands", at(other, BundleStep::kCopyKept, [&] { Put(other.config + "/commands.jsonc", "{ \"commands\": [] }\n"); })).problem, "commands.jsonc has changed",
             "a save after the copy is not written over");
    Equal(Read(other.config + "/commands.jsonc"), "{ \"commands\": [] }\n", "it is there");
  }
  {
    Computer other;
    Opened open(other, Work());
    CheckHas(open.Write("mod", at(other, BundleStep::kFilesFlushed, [&] {
      for (const auto& [name, what] : Tree(other.data)) {
        if (name.ends_with("/manifest.json")) Put(other.data + "/" + name, what.substr(5) + " ");
      }
    })).problem, "was not written", "a mod whose files are others by now does not wait");
    Check(ListQuarantine(other.data).versions.empty(), "nothing waits");
  }
}

// The disk does not confirm the new name of a folder: that is said, and the record stays until somebody can tell how it went.
void NotConfirmed() {
  for (const int error : {EIO, ENOTSUP}) {
    for (const bool came_back : {false, true}) {
      Computer other;
      Opened open(other, Work());
      bool in_place = false;
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return in_place && op == "fsync" && path == other.config + "/themes" ? error : 0; };
      BundleHands hands = other.Hands();
      hands.go_on = [&](BundleStep step) {
        in_place = in_place || step == BundleStep::kInPlace;
        return true;
      };
      const std::string records = other.data + "/" + kBundleRecordsFolder, theme = other.config + "/themes/harbor";
      {
        const fs::ScopedFaults faults(&hook);
        const BundleWritten written = open.Write("themes/harbor", hands);
        Equal(written.problem, "", "a theme that is in place is not said to be refused");
        Check(Read(theme + "/crescent.toml") == kThemeText, "it is there");
        if (error == ENOTSUP) {
          Check(written.note.empty() && Tree(records).empty(), "a disk that has no such call has nothing to confirm");
          break;
        }
        CheckHas(written.note, "themes/harbor is in place, but the disk did not confirm", "which is said");
        Check(Tree(records).size() == 1, "the record stays");
        Check(RemoveBundleLeftovers(other.Places()).empty() && Tree(records).size() == 1 && There(theme), "also in a next run, while the disk does not confirm it");
      }
      if (came_back) {
        // As after a crash that took the last step back.
        const std::string record = Tree(records).begin()->first;
        std::filesystem::rename(theme, other.config + "/themes/." + record.substr(0, record.rfind('.')));
      }
      Check(RemoveBundleLeftovers(other.Places()).empty() && Tree(records).empty(), "the next run has nothing to say, and ends the record");
      Check(HiddenIn(other.config).empty() && There(theme) == !came_back, "a hidden folder that came back goes, and a theme in its place stays");
      if (!came_back) Equal(Read(theme + "/crescent.toml"), kThemeText, "whole");
    }
  }
}

// A run with a data folder of its own, and the config folder that the person's own runs use: told by which folder it is, at each call that opens it.
void ThePersonsOwnFolder() {
  const std::string kNot = "This run has a data folder of its own";
  const auto places_of = [](const Computer& c) {
    BundlePlaces places = c.Places();
    places.persons_folder = c.root + "/own";
    return places;
  };
  const auto linked = [](const Computer& c) {
    // The path of this run leads to the person's folder, without a link in its last part.
    std::filesystem::rename(c.config, c.root + "/own/crescent");
    std::filesystem::remove(c.home + "/.config");
    std::filesystem::create_symlink(c.root + "/own", c.home + "/.config");
  };
  {
    Computer c;
    c.Fill();
    BundleFacts facts = Computer::Facts();
    facts.homes = std::vector<std::string>{c.home};
    BundlePlaces places = places_of(c);
    Check(BundleCannotWrite(places).empty() && LookForBundle(places, facts, std::nullopt).problem.empty(), "a person's folder that is not there is not this one");
    std::filesystem::create_directories(c.root + "/own/crescent");
    places.persons_folder = c.root + "/own/crescent";
    Check(BundleCannotWrite(places).empty(), "another one is not this one");
    const BundleHere mine = LookForBundle(places, facts, std::nullopt);
    Check(mine.problem.empty() && !mine.homes.empty() && !mine.folders.empty(), "and this one is read");
    std::filesystem::remove(c.root + "/own/crescent");
    std::filesystem::create_symlink(c.config, c.root + "/own/crescent");
    CheckHas(BundleCannotWrite(places), kNot, "a link of the person's to this folder");
    places.persons_folder = c.home + "/../home/.config//crescent/";
    CheckHas(BundleCannotWrite(places), kNot, "the same folder by another path");
    const BundleHere here = LookForBundle(places, facts, std::nullopt);
    CheckHas(here.problem, kNot, "is not read either");
    Check(here.folders.empty() && !here.theme_names.whole && here.homes.empty() && !here.boost_sites && !here.themes_in_use && here.commands.state == BundleHereText::State::kProblem,
          "and nothing of it is known");
    const BundleShareList rows = ListShareable(here);
    Check(std::none_of(rows.rows.begin(), rows.rows.end(), [](const BundleShareRow& row) { return row.left_out.empty(); }), "so nothing can be shared");
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "stat" && path == places.persons_folder ? EACCES : 0; };
    const fs::ScopedFaults faults(&hook);
    CheckHas(BundleCannotWrite(places), "could not tell", "one that cannot be looked at may be this one");
    CheckHas(LookForBundle(places, facts, std::nullopt).problem, "could not tell", "for reading too");
  }
  {
    // To share, a link to the config folder is followed, also when it leads to the person's.
    Computer c;
    c.Fill();
    BundlePlaces places = c.Places();
    places.persons_folder = c.root + "/own";
    std::filesystem::rename(c.config, places.persons_folder);
    std::filesystem::create_symlink(places.persons_folder, c.config);
    CheckHas(LookForBundle(places, Computer::Facts(), std::nullopt).problem, kNot, "a link that leads to it");
  }
  // After each step of a write the path leads to the person's folder: nothing is written there.
  for (const std::string write : {"themes/harbor", "commands", "mod"}) {
    Computer c;
    Put(c.config + "/commands.jsonc", "{}\n");
    Opened open(c, Work());
    std::filesystem::create_directories(c.root + "/own");
    BundlePlaces places = places_of(c);
    places.persons_folder += "/crescent";
    places.home_folder = c.root + "/elsewhere";  // a link above the config folder is followed then
    places.config_folder = c.config;
    linked(c);
    const std::map<std::string, std::string> before = Tree(c.root);
    CheckHas(WriteOfBundle(places, Computer::Facts(), open.look_for, open.writes, open.NumberOf(write), c.Hands()).problem, kNot, write + " to the person's folder");
    Check(Tree(c.root) == before, write + ": nothing is changed");
  }
  {
    // Neither folder is there: this run does not make the person's.
    Computer c;
    Opened open(c, Work());
    std::filesystem::create_directories(c.root + "/own");
    std::filesystem::create_directories(c.home);
    std::filesystem::create_symlink(c.root + "/own", c.home + "/.config");
    BundlePlaces places = places_of(c);
    places.home_folder = c.root + "/elsewhere";
    places.persons_folder += "/Crescent";
    CheckHas(WriteOfBundle(places, Computer::Facts(), open.look_for, open.writes, open.NumberOf("themes/harbor"), c.Hands()).problem, kNot, "a folder that would be the person's");
    Check(Tree(c.root + "/own").empty(), "is not made");
    places.persons_folder = c.root + "/another";
    Equal(WriteOfBundle(places, Computer::Facts(), open.look_for, open.writes, open.NumberOf("themes/harbor"), c.Hands()).problem, "", "and one that would not is");
  }
  {
    // The copy of commands.jsonc is made by the path. When that leads elsewhere by then, there is no copy of this one.
    Computer c;
    Put(c.config + "/commands.jsonc", "{}\n");
    Opened open(c, Work());
    BundleHands hands = c.Hands();
    hands.keep_copy = [&](const std::string&) {
      std::filesystem::rename(c.config, c.root + "/moved");
      Put(c.config + "/commands.jsonc", "{}\n");
      return true;
    };
    CheckHas(open.Write("commands", hands).problem, "the config folder is another one by now", "a copy in another config folder is none");
    Check(Read(c.root + "/moved/commands.jsonc") == "{}\n" && Read(c.config + "/commands.jsonc") == "{}\n", "and nothing is replaced");
  }
  {
    // What a stop left is not looked for there either.
    Computer c;
    Opened open(c, Work());
    BundleHands hands = c.Hands();
    hands.go_on = [](BundleStep step) { return step != BundleStep::kFilesFlushed; };
    open.Write("themes/harbor", hands);
    BundlePlaces places = c.Places();
    places.persons_folder = c.config;
    const std::map<std::string, std::string> before = Tree(c.root);
    Check(HiddenIn(c.config).size() == 1 && RemoveBundleLeftovers(places).empty() && Tree(c.root) == before, "nothing is cleaned up in the person's folder");
    Check(RemoveBundleLeftovers(c.Places()).empty() && HiddenIn(c.config).empty(), "the person's own run does that");
  }
}

// A stop after every step of every write: whole items only, and the next run ends what was left.
void Stops() {
  for (const std::string write : {"themes/harbor", "superboosts/mail.example.com", "commands", "keys", "mod"}) {
    for (int stop = 0;; ++stop) {
      Computer other;
      Put(other.config + "/commands.jsonc", "{}\n");
      Opened open(other, Work());
      if (write == "keys") open.Write("commands");
      const std::map<std::string, std::string> before = Tree(other.config);
      int seen = 0;
      BundleHands hands = other.Hands();
      hands.go_on = [&](BundleStep) { return seen++ != stop; };
      const BundleWritten written = open.Write(write, hands);
      const std::string what = write + " stopped after step " + std::to_string(stop);
      if (!written.stopped) {
        Check(written.problem.empty() && stop > 0, write + " has " + std::to_string(stop) + " steps");
        break;
      }
      // What has no hidden name is whole: as it was, or as it is when nothing stops.
      const auto shown = [&] {
        std::map<std::string, std::string> tree = Tree(other.config);
        std::erase_if(tree, [](const auto& one) { return Has(one.first, ".crescent-adding-") || Has(one.first, "config-backups"); });
        return tree;
      };
      std::map<std::string, std::string> tree = shown();
      const bool in_place = write == "mod" ? !ListQuarantine(other.data).versions.empty() : There(other.config + "/" + (write == "commands" ? "none" : write == "keys" ? "keybindings.toml" : write));
      if (write.find('/') != std::string::npos && !in_place) {
        tree.erase(write.substr(0, write.find('/')));  // the empty folder above it may be there
        std::map<std::string, std::string> want = before;
        want.erase(write.substr(0, write.find('/')));
        Check(tree == want, what + ": nothing of it is to be seen");
      }
      if (in_place && write == "themes/harbor") Equal(Read(other.config + "/themes/harbor/crescent.toml"), kThemeText, what + ": the whole theme is there");
      if (in_place && write.starts_with("super")) Check(There(other.config + "/superboosts/mail.example.com/boost.toml") && There(other.config + "/superboosts/mail.example.com/style.css"), what + ": the whole of it");
      if (write == "commands") {
        const std::string text = Read(other.config + "/commands.jsonc");
        Check(text == "{}\n" || Has(text, "user.standup"), what + ": the old file or the new one");
      }
      Check(HiddenIn(other.config).size() <= 1, what + ": at most one hidden folder");
      const std::map<std::string, std::string> as_stopped = shown();
      Check(RemoveBundleLeftovers(other.Places()).empty(), what + ": all of it is Crescent's");
      Check(HiddenIn(other.config).empty(), what + ": it is gone after the next run");
      Check(Tree(other.data + "/" + kBundleRecordsFolder).empty(), what + ": and so is the record");
      Check(shown() == as_stopped, what + ": everything else is as it was");
      // And then it can be added like any other time.
      Opened again(other, Work());
      if (write.find('/') != std::string::npos && !in_place) Equal(again.Write(write).problem, "", what + ": the next time it works");
    }
  }
}

// A name proves nothing.
void OnlyWhatIsOnRecord() {
  // The hidden folder that the stopped write made: what is there afterwards and was not before.
  const auto stopped = [](const Computer& c, BundleStep at) {
    Opened open(c, Work());
    BundleHands hands = c.Hands();
    hands.go_on = [at](BundleStep step) { return step != at; };
    const std::vector<std::string> before = HiddenIn(c.config);
    open.Write("themes/harbor", hands);
    std::vector<std::string> made;
    for (const std::string& name : HiddenIn(c.config)) {
      if (std::find(before.begin(), before.end(), name) == before.end()) made.push_back(c.config + "/" + name);
    }
    Check(made.size() == 1, "the stop leaves one hidden folder");
    return made.empty() ? c.root + "/none" : made.front();
  };
  const auto records = [](const Computer& c) { return Tree(c.data + "/" + kBundleRecordsFolder).size(); };
  const auto clean = [](const Computer& c) { return RemoveBundleLeftovers(c.Places()); };
  // All of it stays as it is, with one sentence that names it, for as long as it is there.
  const auto kept = [&](const Computer& c, const std::string& left, const std::string& what, size_t records_after = 0) {
    const std::map<std::string, std::string> before = Tree(c.root);
    for (int again = 0; again < 2; ++again) {
      const std::vector<std::string> said = clean(c);
      Check(said.size() == 1 && said.front().starts_with("themes/" + left.substr(left.rfind('/') + 1) + " is left in your config folder"), what + " is said");
      Check(Tree(c.root) == before, what + ": nothing is touched");
    }
    std::filesystem::remove_all(left);
    Check(clean(c).empty() && records(c) == records_after, what + ": and when it is gone there is nothing to say");
  };
  {
    Computer c;
    const std::string mine = c.config + "/themes/.crescent-adding-0123456789abcdef";
    Put(mine + "/crescent.toml", kThemeText);
    Check(clean(c).empty(), "without a record there is nothing to say");
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    Check(left != mine && There(left) && clean(c).empty(), "a folder on record");
    Check(!There(left) && records(c) == 0, "goes");
    Check(There(mine + "/crescent.toml"), "one with such a name and no record stays");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    std::filesystem::rename(left, c.root + "/moved");
    Put(left + "/crescent.toml", kThemeText);
    kept(c, left, "another folder that has the name by now");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    Put(left + "/mine.txt", "x");
    kept(c, left, "a folder with a file that is not on record");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    Put(left + "/crescent.toml", std::string(kThemeText) + "# mine\n");
    kept(c, left, "a folder with a file that was changed");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    std::filesystem::create_hard_link(left + "/crescent.toml", c.root + "/two");
    kept(c, left, "a folder with a file that has a second name");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFolderMade);
    Put(left + "/crescent.toml", kThemeText);
    kept(c, left, "a folder of which nobody noted which it is, when it is not empty");
  }
  {
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    std::filesystem::rename(c.config, c.root + "/away");
    Check(clean(c).empty() && records(c) == 1, "while the config folder is not there the record stays");
    std::filesystem::rename(c.root + "/away", c.config);
    BundlePlaces places = c.Places();
    places.may_write = false;
    const std::map<std::string, std::string> before = Tree(c.root);
    Check(RemoveBundleLeftovers(places).empty() && Tree(c.root) == before, "a run that does not change the config folder cleans nothing up");
    Check(clean(c).empty() && !There(left) && records(c) == 0, "and is ended when it is back");
  }
  {
    // This run has another config folder.
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    BundlePlaces places = c.Places();
    places.config_folder = c.home + "/.config/second";
    std::filesystem::create_directories(places.config_folder + "/themes");
    const std::map<std::string, std::string> before = Tree(c.root);
    Check(RemoveBundleLeftovers(places).empty() && Tree(c.root) == before, "nothing below another config folder is touched");
    // The same folder under another path is the one on record.
    std::filesystem::remove_all(places.config_folder);
    std::filesystem::rename(c.config, places.config_folder);
    Check(RemoveBundleLeftovers(places).empty() && HiddenIn(places.config_folder).empty() && records(c) == 0, "the config folder is known by what it is, not by its path");
    Check(!There(left), "which is where it was made");
  }
  {
    // Another folder is the config folder by now, with a copy of everything in it.
    Computer c;
    const std::string left = stopped(c, BundleStep::kFilesFlushed);
    std::filesystem::rename(c.config, c.root + "/old");
    std::filesystem::copy(c.root + "/old", c.config, std::filesystem::copy_options::recursive);
    kept(c, left, "a copy of it in another config folder", /*records_after=*/1);  // the one on record may come back
  }
  {
    // A config folder that is a link by now: nothing is written there, so nothing is removed there.
    Computer c;
    stopped(c, BundleStep::kFilesFlushed);
    std::filesystem::rename(c.config, c.root + "/real");
    std::filesystem::create_symlink(c.root + "/real", c.config);
    Check(clean(c).empty() && HiddenIn(c.root + "/real").size() == 1 && records(c) == 1, "through a link nothing is cleaned up");
  }
  {
    // A record that somebody wrote leads to nothing but a folder with one of our names.
    Computer c;
    Put(c.config + "/themes/harbor/crescent.toml", kThemeText);
    const auto which = [](const std::string& path) {
      struct stat info;
      stat(path.c_str(), &info);
      return std::pair(JsonString(std::to_string(info.st_dev)), JsonString(std::to_string(info.st_ino)));
    };
    const auto text = [&](const std::string& folder, const std::string& bytes, const std::string& parent, const std::string& name) {
      const auto config = which(c.config), one = which(folder);
      return "{\"config\":" + JsonString(c.config) + ",\"config_device\":" + config.first + ",\"config_inode\":" + config.second + ",\"device\":" + one.first + ",\"files\":{\"crescent.toml\":" +
             JsonString(Sha256Hex(bytes)) + "},\"inode\":" + one.second + ",\"name\":" + JsonString(name) + ",\"parent\":" + JsonString(parent) + ",\"v\":1}";
    };
    const std::string id = "crescent-adding-0123456789abcdef";
    const auto record = [&](const std::string& parent, const std::string& name, const std::string& file) {
      Put(c.data + "/" + kBundleRecordsFolder + "/" + file, text(c.config + "/themes/harbor", kThemeText, parent, name));
      clean(c);
      Check(There(c.config + "/themes/harbor/crescent.toml"), "the record " + name + " in " + parent + " removes no theme");
    };
    record("themes", "harbor", "harbor.json");
    record("themes", "harbor", "crescent-adding-0123456789abcdef.json");
    record("themes/harbor", ".crescent-adding-0123456789abcdef", "crescent-adding-0123456789abcdef.json");
    record("..", ".crescent-adding-0123456789abcdef", "crescent-adding-0123456789abcdef.json");
    // Shared files make folders in themes/ and superboosts/ only.
    const std::string other = c.config + "/mods/.crescent-adding-0123456789abcdef";
    Put(other + "/crescent.toml", "mine");
    Put(c.data + "/" + kBundleRecordsFolder + "/" + id + ".json", text(other, "mine", "mods", "." + id));
    clean(c);
    Check(Read(other + "/crescent.toml") == "mine", "nor anything in another folder");
    // The same record is a good one for themes/, so it is the words that were refused.
    const std::string third = c.config + "/themes/." + id;
    Put(third + "/crescent.toml", "mine");
    Put(c.data + "/" + kBundleRecordsFolder + "/" + id + ".json", text(third, "mine", "themes", "." + id));
    clean(c);
    Check(!There(third), "one that says how it is does");
    Put(c.data + "/" + kBundleRecordsFolder + "/notes.txt", "x");
    clean(c);
    Check(There(c.data + "/" + kBundleRecordsFolder + "/notes.txt"), "what is no record is left alone");
  }
}

// Every call of the file layer fails once: the write says so or is whole, and nothing is left that the next run does not end.
void EveryCallFails() {
  if (!fs::FaultsAvailable()) return Check(false, "the test has no fault hook");
  for (const std::string write : {"themes/harbor", "commands", "mod"}) {
    for (int fail = 0;; ++fail) {
      Computer other;
      Put(other.config + "/commands.jsonc", "{}\n");
      Opened open(other, Work());
      int calls = 0;
      std::string failed;
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (calls++ != fail) return 0;
        failed = op + " " + path;
        return EIO;
      };
      BundleWritten written;
      {
        const fs::ScopedFaults faults(&hook);
        written = open.Write(write);
      }
      if (calls <= fail) break;
      const bool there = write == "mod" ? !ListQuarantine(other.data).versions.empty()
                         : write == "commands" ? Has(Read(other.config + "/commands.jsonc"), "user.standup")
                                               : There(other.config + "/themes/harbor");
      Check(!written.problem.empty() || there, write + ": a failure that is not said: " + failed);
      if (write == "themes/harbor") {
        Check(!there || Read(other.config + "/themes/harbor/crescent.toml") == kThemeText, "a theme is whole or not there: " + failed);
        Check(written.problem.empty() == there, "a theme that is there is said to be: " + failed + ": " + written.problem);
      }
      if (write == "commands") Check(there || Read(other.config + "/commands.jsonc") == "{}\n", "the file is the old one or the new one: " + failed);
      if (written.note.starts_with("themes/harbor is in place, but")) Check(there && Has(failed, "fsync "), "only what the disk did not confirm is said to be so: " + failed);
      else if (write != "commands") Equal(written.note, "", write + ": nothing of it is anybody else's: " + failed);
      Check(RemoveBundleLeftovers(other.Places()).empty(), write + ": nor in the next run: " + failed);
      Check(HiddenIn(other.config + "/themes").empty(), write + ": nothing is left after the next run: " + failed);
      Check(Tree(other.data + "/" + kBundleRecordsFolder).empty(), write + ": no record either: " + failed);
    }
  }
}

// The file that was made, saved where the person said.
void Saving() {
  const std::string text = Work();
  const auto in = [](const Computer& c) { return c.root + "/Documents/work.crescent-bundle"; };
  const auto only = [](const Computer& c, size_t files) { return Tree(c.root + "/Documents").size() == files; };
  {
    Computer c;
    std::filesystem::create_directories(c.root + "/Documents");
    const BundleSaved saved = SaveBundleFile(in(c), text);
    Check(saved.saved && saved.problem.empty() && saved.note.empty(), "it is saved: " + saved.problem);
    Check(Read(in(c)) == text && ModeOf(in(c)) == 0600 && only(c, 1), "whole, for this user alone, and with nothing beside it");
    Check(!SaveBundleFile(c.root + "/gone/x", text).saved && !There(c.root + "/gone"), "a folder that is not there is not made");
    Check(!SaveBundleFile(c.root + "/", text).saved && !SaveBundleFile("x", text).saved, "a folder is no name for it");
  }
  {
    Computer c;
    std::filesystem::create_directories(c.root + "/Documents");
    const BundleSaved saved = SaveBundleFile(in(c), text, [&] { Put(in(c), "somebody's"); });
    Check(!saved.saved, "a file that came while it was written");
    CheckHas(saved.problem, "came meanwhile", "which is said");
    Check(Read(in(c)) == "somebody's" && only(c, 1), "is not replaced");
  }
  {
    Computer c;
    Put(in(c), "old");
    chmod(in(c).c_str(), 0644);
    Check(SaveBundleFile(in(c), text).saved && Read(in(c)) == text && ModeOf(in(c)) == 0600 && only(c, 1), "a file that the person agreed to replace is replaced, and is for this user alone");
    for (const bool other_file : {false, true}) {
      Put(in(c), "old");
      const BundleSaved saved = SaveBundleFile(in(c), text, [&] {
        if (other_file) std::filesystem::rename(in(c), c.root + "/moved");
        Put(in(c), "newer");
      });
      Check(!saved.saved, "one that was saved again meanwhile");
      CheckHas(saved.problem, "has changed since you chose it", "which is said");
      Check(Read(in(c)) == "newer" && only(c, 1), "is not replaced");
    }
  }
  {
    // A save at the last moment that cannot be put back: the shared file has the name, and the save is beside it.
    Computer c;
    Put(in(c), "old");
    int exchanges = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) { return op == "exchange" && ++exchanges == 2 ? EIO : 0; };
    BundleSaved saved;
    {
      const fs::ScopedFaults faults(&hook);
      saved = SaveBundleFile(in(c), text, [&] { Put(in(c), "newer"); });
    }
    Check(exchanges == 2 && saved.saved && saved.problem.empty(), "the shared file has the name, so it is saved: " + saved.problem);
    std::string other;
    for (const auto& [name, what] : Tree(c.root + "/Documents")) {
      if (name != "work.crescent-bundle") other = name;
    }
    Check(Read(in(c)) == text && only(c, 2) && Read(c.root + "/Documents/" + other) == "newer", "the file that was there is beside it");
    CheckHas(saved.note, "it is called " + other, "by the name that is said");
    // The same for commands.jsonc.
    Computer d;
    Put(d.config + "/commands.jsonc", "{}\n");
    Opened open(d, Work());
    exchanges = 0;
    const fs::FaultHook late = [&](const std::string& op, const std::string&) {
      if (op != "exchange") return 0;
      if (++exchanges == 1) Put(d.config + "/commands.jsonc", "{ }\n");
      return exchanges == 2 ? EIO : 0;
    };
    const fs::ScopedFaults faults(&late);
    const BundleWritten written = open.Write("commands");
    Equal(written.problem, "", "commands.jsonc that is the new one is not said to be refused");
    Check(Has(Read(d.config + "/commands.jsonc"), "user.standup"), "it is the new one");
    CheckHas(written.note, "that save is kept as ", "and the save is named");
  }
  {
    Computer c;
    Put(c.root + "/real", "real");
    std::filesystem::create_directories(c.root + "/Documents");
    std::filesystem::create_symlink(c.root + "/real", in(c));
    CheckHas(SaveBundleFile(in(c), text).problem, "Choose another name", "a link is not replaced");
    Check(std::filesystem::is_symlink(in(c)) && Read(c.root + "/real") == "real" && only(c, 1), "nor followed");
    unlink(in(c).c_str());
    std::filesystem::create_directory(in(c));
    Check(!SaveBundleFile(in(c), text).saved && Tree(in(c)).empty(), "nor is a folder");
    std::filesystem::remove(in(c));
    Put(in(c), "kept");
    chmod(in(c).c_str(), 0400);
    Check(!SaveBundleFile(in(c), text).saved && Read(in(c)) == "kept", "nor a file that may not be written to");
  }
  // A disk without the one step: a new name works all the same, and what is there stays.
  const fs::FaultHook hook = [](const std::string& op, const std::string&) { return op == "rename" || op == "exchange" ? ENOTSUP : 0; };
  Computer c;
  std::filesystem::create_directories(c.root + "/Documents");
  {
    const fs::ScopedFaults faults(&hook);
    Check(SaveBundleFile(in(c), text).saved && Read(in(c)) == text && ModeOf(in(c)) == 0600 && only(c, 1), "a disk that cannot rename without replacing takes a new file");
    CheckHas(SaveBundleFile(in(c), "x").problem, "Choose a name that nothing has", "and replaces none");
    Check(Read(in(c)) == text && only(c, 1), "which is as it was");
  }
  {
    // And when that new file cannot be written whole, no part of it is left.
    Computer full;
    std::filesystem::create_directories(full.root + "/Documents");
    const fs::FaultHook half = [&](const std::string& op, const std::string& path) { return op == "rename" ? ENOTSUP : op == "fsync" && path == in(full) ? ENOSPC : 0; };
    const fs::ScopedFaults faults(&half);
    CheckHas(SaveBundleFile(in(full), text).problem, "could not be saved", "a disk that is full");
    Check(only(full, 0), "leaves no part of a file");
  }
  // Every call failing once: it is said, or it is saved, and nothing is left or lost.
  for (const bool there : {false, true}) {
    for (int fail = 0;; ++fail) {
      Computer d;
      std::filesystem::create_directories(d.root + "/Documents");
      if (there) Put(in(d), "old");
      int calls = 0;
      std::string failed;
      const fs::FaultHook once = [&](const std::string& op, const std::string& path) {
        if (calls++ != fail) return 0;
        failed = op + " " + path;
        return EIO;
      };
      BundleSaved saved;
      {
        const fs::ScopedFaults faults(&once);
        saved = SaveBundleFile(in(d), text);
      }
      if (calls <= fail) break;
      Check(saved.saved == saved.problem.empty(), "a failure is said: " + failed);
      Check(saved.saved ? Read(in(d)) == text : there ? Read(in(d)) == "old" : !There(in(d)), "the old file or the new one: " + failed);
      Check(only(d, there || saved.saved ? 1 : 0) || Has(saved.note + saved.problem, "was left in the same folder"), "what is left is named: " + failed);
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  g_defaults = argv[1];
  WhatIsHere();
  WhatCannotBeRead();
  TheSharedFile();
  AllOfItArrives();
  Refusals();
  AtTheLastMoment();
  NotConfirmed();
  ThePersonsOwnFolder();
  Stops();
  OnlyWhatIsOnRecord();
  EveryCallFails();
  Saving();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
