// Copyright 2026 Crescent Authors. MIT License.
// Tests for SuperBoost folders' portable half (boost_files.h): ids and folder selection, every key of boost.toml with its limits and warnings, hosts, path globs
// and match patterns, what a stylesheet loads, command ids, the key of the Scripts switch, hostile input, and that the shipped example reads cleanly. The
// argument is the shipped example.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/boost_files.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.substr(0, 600).c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += line + " | ";
  return out;
}
void CheckLines(const std::vector<std::string>& got, const std::vector<std::string>& want, const std::string& what) {
  Check(got == want, what + ": got " + Joined(got) + ", want " + Joined(want));
}

std::string Repeated(const std::string& text, size_t count) {
  std::string out;
  out.reserve(text.size() * count);
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

// What the tests take for the browser's answer about public suffixes.
bool TestSuffix(std::string_view host) {
  for (const char* suffix : {"co.uk", "com.au", "co.jp", "github.io", "pages.dev", "netlify.app", "vercel.app", "blogspot.com", "appspot.com", "herokuapp.com",
                             "s3.amazonaws.com", "xn--55qx5d.cn"}) {
    if (host == suffix) return true;
  }
  return false;
}

BoostFile Read(const std::string& text, const std::string& id = "example.com", Os os = Os::kMac) { return ReadBoostFile(id, text, os, TestSuffix); }

std::string Sites(const BoostFile& file) {
  std::string out;
  for (const BoostSite& site : file.sites) out += (site.subdomains ? "*." : "") + site.host + " ";
  return out;
}

const std::string kNowhere = "the boost applies to no page until sites, paths and exclude can be read";

// A file that loads, with exactly these warnings.
BoostFile Warned(const std::string& text, const std::vector<std::string>& warnings, const std::string& id = "example.com") {
  const BoostFile file = Read(text, id);
  Check(file.ok, "loads: " + text.substr(0, 80));
  CheckLines(file.warnings, warnings, text.substr(0, 80));
  return file;
}

// ---- Folders ----

void Ids() {
  g_section = "ids";
  for (const char* id : {"a", "0", "mail.google.com", "github-wide", "a..b", "a-", "a.", "xn--bcher-kva.example"}) Check(IsBoostId(id), std::string("good ") + id);
  for (const char* id : {"", ".a", "-a", "A", "Mail.google.com", "a_b", "a b", "a/b", "a*", "caf\xC3\xA9", "a:80"}) Check(!IsBoostId(id), std::string("bad ") + id);
  Check(!IsBoostId(std::string_view("a\0b", 3)), "NUL");
  Check(IsBoostId(std::string(64, 'a')), "64 bytes");
  Check(!IsBoostId(std::string(65, 'a')), "65 bytes");
}

void Folders() {
  g_section = "folders";
  const BoostFolders f = SelectBoostFolders({"b.com", ".DS_Store", "Bad", "a.com", "-x"});
  CheckLines(f.read, {"a.com", "b.com"}, "read in byte order");
  Check(f.skipped.size() == 2, "two skipped");
  if (f.skipped.size() == 2) {
    CheckEq(f.skipped[0].name, "-x", "first skipped");
    CheckEq(f.skipped[1].name, "Bad", "second skipped");
    CheckEq(f.skipped[0].reason, "its name is not a boost's: 1 to 64 of a-z, 0-9, . and -, starting with a letter or a digit", "reason");
  }
  Check(SelectBoostFolders({}).read.empty() && SelectBoostFolders({""}).skipped.empty(), "nothing");

  std::vector<std::string> many;
  for (int i = 0; i < 203; ++i) {
    char name[8];
    std::snprintf(name, sizeof(name), "s%03d", 202 - i);
    many.push_back(name);
  }
  const BoostFolders over = SelectBoostFolders(many);
  Check(over.read.size() == 200 && over.read.front() == "s000" && over.read.back() == "s199", "the first 200 by name");
  Check(over.skipped.size() == 1 && over.skipped[0].reason == "only the first 200 boosts by name are read; 3 are not", "the rest are told");
  many.resize(200);
  Check(SelectBoostFolders(many).skipped.empty(), "200 fit");

  std::vector<std::string> bad;
  for (int i = 0; i < 19; ++i) bad.push_back("B" + std::to_string(i));
  const BoostFolders names = SelectBoostFolders(bad, true);
  Check(names.skipped.size() == 18, "16 by name, one for the rest, one for the folder");
  if (names.skipped.size() == 18) {
    CheckEq(names.skipped[16].reason, "3 more folders are skipped for their names", "the rest");
    CheckEq(names.skipped[17].reason, "superboosts/ has more than 1024 entries; not all were looked at", "cut short");
  }
  CheckEq(SelectBoostFolders({"A\n\x1b"}).skipped.at(0).name, "A  ", "a name is shown without controls");
}

// ---- boost.toml ----

void Defaults() {
  g_section = "defaults";
  const BoostFile none = ReadBoostFile("mail.google.com", std::nullopt, Os::kMac, TestSuffix);
  Check(none.ok && none.warnings.empty(), "no boost.toml is fine");
  CheckEq(none.id, "mail.google.com", "id");
  CheckEq(none.name, "mail.google.com", "name");
  CheckEq(Sites(none), "mail.google.com ", "the folder's name is the site");
  Check(none.enabled && !none.http && !none.all_frames && none.run_at == BoostRunAt::kIdle && none.world == BoostWorld::kIsolated, "defaults");
  Check(none.paths.empty() && none.exclude.empty() && none.permissions.empty() && none.commands.empty() && none.vars.empty() && none.var_loads.empty(), "empty");
  Check(Read("").ok && Read("").warnings.empty() && Sites(Read("")) == "example.com ", "an empty file is the same");
  Warned("v = 1", {});
  const BoostFile host = Warned("", {"the folder's name is not a website, so write sites = [\"...\"]"}, "a..b");
  Check(host.sites.empty() && BoostMatchPatterns(host).empty(), "a folder that is no host has no site");
  Check(!ReadBoostFile("Bad Name", std::nullopt, Os::kMac, TestSuffix).ok, "a folder that is no id does not load");
}

void Keys() {
  g_section = "keys";
  const BoostFile f = Warned(
      "v = 1\nname = \"  Compact Gmail \"\nenabled = false\nhttp = true\nsites = [\"Mail.Google.com\", \"*.example.org\"]\npaths = [\"/mail/*\"]\n"
      "exclude = [\"/mail/u/*/popout*\"]\nframes = \"all\"\nrun_at = \"start\"\nworld = \"main\"\npermissions = [\"tabs.open\", \"spaces.read\", \"tabs.open\"]\n"
      "[command.snooze-monday]\ntitle = \"Snooze to Monday\"\nkey = \"Mod+Shift+M\"\n[command.plain]\ntitle = \"Plain\"\n"
      "[vars]\ndensity = \"compact\"\nsize = 12\nratio = 1.5\non = true\n",
      {});
  CheckEq(f.name, "Compact Gmail", "name is trimmed");
  Check(!f.enabled && f.http && f.all_frames, "flags");
  CheckEq(Sites(f), "mail.google.com *.example.org ", "sites in order, lowercase");
  CheckLines(f.paths, {"/mail/*"}, "paths");
  CheckLines(f.exclude, {"/mail/u/*/popout*"}, "exclude");
  Check(f.run_at == BoostRunAt::kStart && f.world == BoostWorld::kMain, "run_at and world");
  CheckLines(f.permissions, {"tabs.open", "spaces.read"}, "permissions, no repeats");
  Check(f.commands.size() == 2, "two commands");
  if (f.commands.size() == 2) {
    CheckEq(f.commands[0].name, "snooze-monday", "command name");
    CheckEq(f.commands[0].title, "Snooze to Monday", "command title");
    Check(f.commands[0].key == KeyChord{kKeyMeta | kKeyShift, "M"}, "command key");
    Check(f.commands[1].name == "plain" && !f.commands[1].key, "a command without a key");
  }
  Check(f.vars.size() == 4, "four vars");
  if (f.vars.size() == 4) {
    Check(f.vars[0] == BoostVar{"density", "compact", BoostVarKind::kText}, "text var");
    Check(f.vars[1] == BoostVar{"size", "12", BoostVarKind::kNumber}, "number var");
    Check(f.vars[2] == BoostVar{"ratio", "1.5", BoostVarKind::kNumber}, "float var");
    Check(f.vars[3] == BoostVar{"on", "true", BoostVarKind::kBool}, "bool var");
  }
  CheckEq(BoostVarsCss(f), ":root {\n  --boost-density: compact;\n  --boost-size: 12;\n  --boost-ratio: 1.5;\n  --boost-on: true;\n}\n", "vars as CSS");
  CheckEq(BoostVarsCss(Read("")), "", "no vars, no CSS");
  Check(Read("run_at = \"end\"").run_at == BoostRunAt::kEnd && Read("run_at = \"idle\"").run_at == BoostRunAt::kIdle, "run_at words");
  Check(!Read("frames = \"top\"").all_frames && Read("world = \"isolated\"").world == BoostWorld::kIsolated, "the default words");
  Check(Read("key = 1").warnings.size() == 1, "a command key written at the top is unknown");
  Check(Read("[command.a]\ntitle = \"T\"\nkey = \"Mod+Shift+M\"", "example.com", Os::kLinux).commands.at(0).key == KeyChord{kKeyCtrl | kKeyShift, "M"},
        "the key is read for the system asked");
}

void NotLoaded() {
  g_section = "not loaded";
  const BoostFile broken = Read("sites = [\"a.com\"\n");
  Check(!broken.ok && broken.error.starts_with("line "), "a file that does not parse: " + broken.error);
  Check(broken.sites.empty() && BoostMatchPatterns(broken).empty() && !BoostMatchesPage(broken, "https", "example.com", "/"),
        "one that does not load applies nowhere, not to the folder's name");
  Check(!Read("a = 1\na = 2").ok, "a key twice");
  const BoostFile later = Read("v = 2\nsites = [\"a.com\"]");
  Check(!later.ok && later.sites.empty(), "a later version is not loaded");
  CheckEq(later.error, "needs a newer Crescent (v = 2)", "and says so");
  const std::string fits = "#" + std::string(64 * 1024 - 2, 'x') + "\n";
  Check(fits.size() == 64 * 1024 && Read(fits).ok, "64 KiB is read");
  CheckEq(Read(fits + " ").error, "larger than 64 KiB", "one byte more is not");
  Check(!Read(fits + " ").ok, "not ok");
}

void WrongValues() {
  g_section = "wrong values";
  Warned("colour = \"red\"\nsite = \"a.com\"", {"unknown key \"colour\": the boost applies to no page", "unknown key \"site\" (did you mean \"sites\"?): the boost applies to no page"});
  Warned("v = 0", {"v must be 1"});
  Warned("v = \"1\"", {"v must be 1"});
  CheckEq(Warned("name = 3", {"name must be text in quotes"}).name, "example.com", "name falls back");
  Warned("name = \"  \"", {"name is empty"});
  Warned("name = \"a\\u202Eb\"", {"name has a control or text-direction character"});
  Warned("name = \"" + std::string(200, 'n') + "\"", {});
  Warned("name = \"" + std::string(201, 'n') + "\"", {"name is longer than 200 bytes"});
  Check(!Warned("enabled = \"false\"", {"enabled must be true or false, without quotes; the boost is off"}).enabled, "a wrong enabled is off");
  Check(!Warned("enabled = 0", {"enabled must be true or false, without quotes; the boost is off"}).enabled, "0 too");
  Check(Warned("enabled = true", {}).enabled, "true");
  Check(!Warned("http = \"yes\"", {"http must be true or false, without quotes"}).http, "a wrong http is off");
  Check(!Warned("frames = \"All\"", {"frames must be \"top\" or \"all\""}).all_frames, "frames");
  Check(Warned("run_at = 1", {"run_at must be \"start\", \"end\" or \"idle\""}).run_at == BoostRunAt::kIdle, "run_at");
  Check(Warned("world = \"page\"", {"world must be \"isolated\" or \"main\""}).world == BoostWorld::kIsolated, "world");

  Warned("permissions = \"tabs.open\"", {"permissions must be a list, such as permissions = [\"tabs.open\"]"});
  const BoostFile p = Warned("permissions = [1, \"history.search\", \"widgets\", \"pages\", \"tabs.close\", \"tabs.read\"]",
                             {"permissions: every entry must be text in quotes", "permissions: \"history.search\" is only for mods, not for boosts",
                              "permissions: \"widgets\" is only for mods, not for boosts", "permissions: \"pages\" is only for mods, not for boosts",
                              "permissions: \"tabs.close\" is not a permission a boost can have"});
  CheckLines(p.permissions, {"tabs.read"}, "the good one stays");
  for (const std::string_view name : kBoostPermissions) Warned("permissions = [\"" + std::string(name) + "\"]", {});
  Check(std::size(kBoostPermissions) == 7 && std::is_sorted(std::begin(kBoostPermissions), std::end(kBoostPermissions)), "seven permissions");

  Warned("command = 1", {"command must be tables, one [command.<name>] each"});
  Warned("[command]\nx = 1", {"command x: must be a table, such as [command.x]"});
  Check(Warned("[command.\"a.b\"]\ntitle = \"T\"", {"command a.b: a name has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most 48 bytes"})
            .commands.empty(),
        "a dot is not a name");
  Check(Warned("[command.a]\nkey = \"Mod+J\"", {"command a: needs a title"}).commands.empty(), "no title, no command");
  Check(Warned("[command.a]\ntitle = 2", {"command a: title must be text in quotes"}).commands.empty(), "a wrong title");
  Check(Warned("[command.a]\ntitle = \"T\"\nicon = 1", {"command a: unknown key \"icon\"; use title and key"}).commands.size() == 1, "the command stays");
  const BoostFile keys = Warned(
      "[command.a]\ntitle = \"A\"\nkey = 3\n[command.b]\ntitle = \"B\"\nkey = \"J\"\n[command.c]\ntitle = \"C\"\nkey = \"Mod+J\"\n"
      "[command.d]\ntitle = \"D\"\nkey = \"Cmd+J\"\n[command.e]\ntitle = \"E\"\nkey = \"Cmd+Ctrl+Q\"",
      {"command a: key must be text in quotes, such as \"Mod+Shift+M\"", "command b: \"J\" would take a key that pages use for typing or moving; add Mod, Ctrl or Alt",
       "command d: another command of this boost has the key Mod+J", "command e: Mod+Ctrl+Q locks the screen, so Crescent can't use it"});
  Check(keys.commands.size() == 5 && !keys.commands[0].key && !keys.commands[1].key && keys.commands[2].key && !keys.commands[3].key && !keys.commands[4].key,
        "a command with a bad key stays, without it");

  Warned("vars = 1", {"vars must be a table, such as [vars]"});
  const BoostFile vars = Warned(
      "[vars]\n\"a.b\" = 1\n1a = 1\nlist = [1]\nwhen = 2026-01-01\ngood = \"a b\"\nbreak = \"a\\nb\"",
      {"vars.a.b: a name has letters, digits, _ and - only, starts with a letter, and is at most 48 bytes",
       "vars.1a: a name has letters, digits, _ and - only, starts with a letter, and is at most 48 bytes", "vars.list: must be text, a number, or true or false",
       "vars.when: must be text, a number, or true or false", "vars.break: has a control character or a line break"});
  Check(vars.vars.size() == 1 && vars.vars[0].name == "good", "only the good var");
  Warned("[vars]\nAb_c-1 = \"\"", {});
}

// A [vars] value goes into the page's CSS: none may end its rule, start another or swallow the next one.
void VarValues() {
  g_section = "var values";
  const std::string warning = "vars.x: is not one CSS value: close its quotes, brackets and comments, and write no ; { or }";
  const auto value = [](const std::string& text) { return "[vars]\nx = '''" + text + "'''"; };
  for (const char* bad : {"a;b", "a}", "{a", "}{", "(a", "a)", "[a", "a]", "(a]", "f(a", "\"a", "'a", "a /* b", "url(a", "url(a b)", "url(a\"b)", "a\\", "a\\\\\\",
                          "red; } body { display: none", "x; } @import \"https://e.example/a.css"}) {
    const BoostFile file = Read(value(bad));
    Check(file.vars.empty() && file.warnings.size() == 1 && file.warnings[0] == warning, std::string("refused: ") + bad);
  }
  for (const char* good : {"compact", "12px", "calc(1px + (2px))", "[a]", "\"a;}{\"", "f(;)", "/* a */ red", "url(x.png)", "a\\\\", "1px solid red", "!important"}) {
    const BoostFile file = Read(value(good));
    Check(file.vars.size() == 1 && file.warnings.empty(), std::string("taken: ") + good);
  }
  const BoostFile remote = Read("[vars]\nbg = \"url(https://e.example/a.png)\"\nplain = \"red\"");
  Check(remote.warnings.empty() && remote.var_loads.size() == 1 && remote.var_loads[0].host == "e.example", "a var that loads makes the boost code");
  // A string or url() in a var may be an address the page's CSS uses, relative or not: it counts as a load.
  for (const char* loads : {"'/hero.png'", "\"hero.png\"", "url(hero.png)", "url('x')", "image-set(\"a.png\" 1x)", "image-set(url(a.png) 1x)"}) {
    const BoostFile file = Read(value(loads));
    Check(file.vars.size() == 1 && file.var_loads.size() == 1 && file.var_loads[0].property == "--boost-x", std::string("a var that may load: ") + loads);
  }
  for (const char* quiet : {"red", "calc(1px)", "1px solid red", "'data:,x'", "url(data:,x)"}) {
    Check(Read(value(quiet)).var_loads.empty(), std::string("a var that loads nothing: ") + quiet);
  }
  // An empty string or url() is an address too: the page's own.
  for (const char* empty : {"''", "\"\"", "url()", "url(\" \")"}) Check(Read(value(empty)).var_loads.size() == 1, std::string("a var that holds an empty address: ") + empty);
  // var() in a var takes its value from the page, which may give it an address: a possible load, however deep.
  for (const char* from_page : {"var(--boost-y)", "var(--x, 1px)", "calc(1px + var(--y))", "f(g(var(--z)))", "1px solid var(--c)", "env(safe-area-inset-top)", "attr(data-x)"}) {
    const BoostFile file = Read(value(from_page));
    Check(file.vars.size() == 1 && file.var_loads.size() == 1 && file.var_loads[0].kind == CssLoadKind::kVariable && file.var_loads[0].property == "--boost-x",
          std::string("a var that takes its value from the page: ") + from_page);
  }
  // A chain: a var that names another that holds the address.
  const BoostFile chain = Read("[vars]\na = \"var(--boost-b)\"\nb = \"'/x'\"");
  Check(chain.vars.size() == 2 && !chain.var_loads.empty(), "a chain of vars that ends in an address");
  const BoostFile chain3 = Read("[vars]\na = \"var(--boost-b)\"\nb = \"var(--boost-c)\"\nc = \"url(x)\"");
  Check(chain3.var_loads.size() >= 1, "a chain of three");
  const BoostFile text = Read("[vars]\nbg = '\"https://e.example/a.png\"'");
  Check(text.var_loads.size() == 1 && text.var_loads[0].kind == CssLoadKind::kProperty, "a var holding an address as text too");
}

// A mistake in where a boost runs never makes it run on more pages.
void NeverWider() {
  g_section = "never wider";
  const auto nowhere = [](const std::string& text, std::vector<std::string> warnings) {
    warnings.push_back(kNowhere);
    const BoostFile file = Warned(text, warnings);
    Check(file.sites.empty() && BoostMatchPatterns(file).empty() && !BoostMatchesPage(file, "https", "example.com", "/"), "no page: " + text);
    Check(!BoostPageInScope(file, "example.com", "/", ""), "and no scope: " + text);
  };
  nowhere("sites = \"example.com\"", {"sites must be a list, such as sites = [\"...\"]"});
  nowhere("sites = [1]", {"sites: every entry must be text in quotes"});
  nowhere("sites = [\"*\"]", {"sites: \"*\" is every website: name a host, such as example.com or *.example.com"});
  nowhere("paths = \"/mail/*\"", {"paths must be a list, such as paths = [\"...\"]"});
  nowhere("paths = [\"mail/*\"]", {"paths: \"mail/*\" must start with /, such as /mail/*"});
  nowhere("exclude = \"/pay/*\"", {"exclude must be a list, such as exclude = [\"...\"]"});
  nowhere("exclude = [\"/a\", \"pay/*\"]", {"exclude: \"pay/*\" must start with /, such as /mail/*"});
  nowhere("exclude = [\"/a\", 2]", {"exclude: every entry must be text in quotes"});

  // A list that is written and empty takes no default. An empty `exclude` excludes nothing.
  nowhere("sites = []", {"sites is empty; leave sites out to use the folder's name"});
  nowhere("paths = []", {"paths is empty; leave paths out for every page of the sites"});
  CheckLines(BoostMatchPatterns(Warned("exclude = []", {})), {"https://example.com/*"}, "an empty exclude");

  // A key that is not known, so maybe a misspelled one that narrows: the boost applies to no page.
  const auto unknown = [](const std::string& text, const std::string& warning) {
    const BoostFile file = Warned(text, {warning});
    Check(file.sites.empty() && BoostMatchPatterns(file).empty() && !BoostMatchesPage(file, "https", "example.com", "/"),
          "no page: " + text);
  };
  const std::string off = ": the boost applies to no page";
  const auto meant = [&](const std::string& written, const std::string& key) {
    unknown(written + " = [\"/private/*\"]", "unknown key \"" + written + "\" (did you mean \"" + key + "\"?)" + off);
  };
  meant("exlcude", "exclude");
  meant("excludes", "exclude");
  meant("Exclude", "exclude");
  meant("path", "paths");
  meant("site", "sites");
  meant("enable", "enabled");
  meant("run-at", "run_at");
  meant("permision", "permissions");
  meant("var", "vars");
  meant("V", "v");
  meant("htp", "http");
  meant("htpt", "http");
  meant("vasr", "vars");
  for (const char* far : {"x", "colour", "except_these", "a_long_key_like_nothing_here"}) {
    unknown(std::string(far) + " = 1", "unknown key \"" + std::string(far) + "\"" + off);
  }
  unknown("[exclusions]\nwhat = 1", "unknown key \"exclusions\"" + off);
  // A key that says where the boost runs, written under a table: TOML gives it to the table.
  const auto lost = [&](const std::string& text, const std::string& where, const std::string& written, const std::string& key) {
    const BoostFile file = Read(text);
    const std::string line = where + ": \"" + written + "\" is under a [table]; write " + key + " above the first [table]" + off;
    Check(std::find(file.warnings.begin(), file.warnings.end(), line) != file.warnings.end(), "said for " + text + ": " + Joined(file.warnings));
    Check(file.ok && file.sites.empty() && BoostMatchPatterns(file).empty() && !BoostMatchesPage(file, "https", "example.com", "/"), "no page: " + text);
  };
  for (const char* key : {"exclude", "paths", "sites", "enabled", "exlcude"}) {
    const std::string meant_key = key == std::string("exlcude") ? "exclude" : key;
    lost("[command.a]\ntitle = \"T\"\n" + std::string(key) + " = [\"/a\"]", "command.a", key, meant_key);
  }
  for (const char* key : {"exclude", "paths", "sites"}) lost("[vars]\n" + std::string(key) + " = [\"/a\"]", "vars", key, key);
  lost("[vars]\nsite = [\"a.com\"]", "vars", "site", "sites");
  lost("[vars.x]\nexclude = [\"/a\"]", "vars.x", "exclude", "exclude");
  lost("[vars.x]\nenabled = false", "vars.x", "enabled", "enabled");
  lost("[command]\nexclude = [\"/a\"]", "command", "exclude", "exclude");
  lost("[vars.enabled]\nx = 1", "vars", "enabled", "enabled");
  lost("[vars.site]\nx = 1", "vars", "site", "sites");  // a table is no var
  // A scope name is reserved in any case: TOML keys are case-sensitive but a person's meaning is not.
  lost("[vars]\nEnabled = false", "vars", "Enabled", "enabled");
  lost("[vars]\nENABLED = false", "vars", "ENABLED", "enabled");
  lost("[vars]\nSites = \"a.com\"", "vars", "Sites", "sites");
  lost("[vars]\nPATHS = 1", "vars", "PATHS", "paths");
  lost("[vars]\nExclude = 1", "vars", "Exclude", "exclude");
  lost("[vars.Enabled]\nx = 1", "vars", "Enabled", "enabled");
  lost("[command.a]\ntitle = \"T\"\nEnabled = false", "command.a", "Enabled", "enabled");
  lost("[[command]]\nexclude = [\"/a\"]", "command", "exclude", "exclude");
  lost("[[vars]]\nexclude = [\"/a\"]", "vars", "exclude", "exclude");
  lost("[command.\"a b\"]\nexclude = [\"/a\"]", "command.a b", "exclude", "exclude");
  lost("[command.a.more]\nexclude = [\"/a\"]", "command.a.more", "exclude", "exclude");
  lost("[permissions]\nexclude = [\"/a\"]", "permissions", "exclude", "exclude");
  lost("[name]\nexclude = [\"/a\"]", "name", "exclude", "exclude");
  lost("permissions = [{ exclude = [\"/a\"] }]", "permissions", "exclude", "exclude");
  // Past what is read of a list of commands or vars.
  std::string many_commands, many_vars = "[vars]\n";
  for (int i = 0; i < 21; ++i) many_commands += "[command.c" + std::to_string(i) + "]\ntitle = \"T\"\n";
  for (int i = 0; i < 51; ++i) many_vars += "v" + std::to_string(i) + " = 1\n";
  lost(many_commands + "exclude = [\"/a\"]", "command.c20", "exclude", "exclude");
  lost(many_vars + "exclude = [\"/a\"]", "vars", "exclude", "exclude");
  // A command may be named as a key is, and a var that is one value may too.
  Check(!BoostMatchPatterns(Warned("[command.enable]\ntitle = \"T\"\n[command.sites]\ntitle = \"T\"", {})).empty(), "names of commands");
  Check(!BoostMatchPatterns(Warned("[vars]\npath = \"a\"\nsite = 1\nenable = false", {})).empty(), "a var that is one value, with a name close to a key");
  for (const char* key : {"sites", "paths", "exclude", "enabled"}) lost("[vars]\n" + std::string(key) + " = false", "vars", key, key);

  // The line is listed however many others there are.
  std::string junk;
  for (int i = 0; i < 25; ++i) junk += "junk_number_" + std::to_string(i) + " = 1\n";
  const BoostFile crowded = Read(junk + "[command.a]\ntitle = \"T\"\nexclude = 1");
  Check(crowded.warnings.size() == 20 && crowded.more_warnings == 7, "27 lines, 20 listed");
  std::string vars = "[vars]\n";
  for (int i = 0; i < 25; ++i) vars += "v" + std::to_string(i) + " = [1]\n";
  const BoostFile late = Read(vars + "exclude = [\"/a\"]");
  Check(late.warnings.size() == 20 && late.more_warnings == 7, "the last of many");
  Check(late.warnings.back().starts_with("vars: \"exclude\"") && late.sites.empty(), "the reason is listed: " + late.warnings.back());
  const BoostFile dropped = Read(vars + "[command.a]\ntitle = \"T\"", "example.com");
  Check(dropped.warnings.size() == 20 && !dropped.sites.empty(), "lines alone keep nothing off");
  std::string lost_many = "[vars.x]\n";
  for (int i = 0; i < 30; ++i) lost_many += "[vars.x" + std::to_string(i) + "]\nexclude = 1\n";
  Check(Read(lost_many).warnings.size() == 20, "no more lines than fit");

  // 3: a boost that is off, or not loaded, has nothing to register. The page matcher still answers, for the switch.
  for (const char* text : {"enabled = false\nexclude = [\"/a\"]", "enabled = \"false\"\nexclude = [\"/a\"]"}) {
    const BoostFile file = Read(text);
    Check(BoostMatchPatterns(file).empty(), std::string("nothing registered: ") + text);
    Check(BoostMatchesPage(file, "https", "example.com", "/") && !BoostMatchesPage(file, "https", "example.com", "/a"), std::string("still matched: ") + text);
    CheckEq(BoostScriptsKey(file), BoostScriptsKey(Read("exclude = [\"/a\"]")), "off is not another boost to the Scripts switch");
  }
  BoostFile unloaded = Read("exclude = [\"/a\"]");
  unloaded.ok = false;
  Check(BoostMatchPatterns(unloaded).empty() && !BoostPageInScope(unloaded, "example.com", "/", ""), "nothing registered, and no scope, for one that did not load");

  // A list that keeps something usable is narrower than written, which is allowed.
  const BoostFile sites = Warned("sites = [\"a.com\", \"*.com\"]", {"sites: \"*.com\" is every site of a top-level domain: name a domain, such as *.example.com"});
  CheckEq(Sites(sites), "a.com ", "the good site stays");
  const BoostFile paths = Warned("paths = [\"/a\", \"b\"]", {"paths: \"b\" must start with /, such as /mail/*"});
  CheckLines(paths.paths, {"/a"}, "the good path stays");
  Check(BoostPageInScope(paths, "example.com", "/a", "") && !BoostPageInScope(paths, "example.com", "/b", ""), "and it is the only one");
}

void Limits() {
  g_section = "limits";
  const auto list = [](const std::string& key, const std::string& prefix, const std::string& suffix, int count) {
    std::string out = key + " = [";
    for (int i = 0; i < count; ++i) out += "\"" + prefix + std::to_string(i) + suffix + "\",";
    return out + "]";
  };
  Check(Warned(list("sites", "s", ".com", 50), {}).sites.size() == 50, "50 sites");
  Check(Warned(list("sites", "s", ".com", 51), {"sites has 51 entries; only the first 50 are read"}).sites.size() == 50, "the 51st site is left out");
  Check(Warned(list("paths", "/p", "", 50), {}).paths.size() == 50, "50 paths");
  Check(Warned(list("paths", "/p", "", 51), {"paths has 51 entries; only the first 50 are read"}).paths.size() == 50, "the 51st path is left out");
  Check(Warned(list("exclude", "/p", "", 50), {}).exclude.size() == 50, "50 excludes");
  Check(Warned(list("exclude", "/p", "", 51), {"exclude has 51 entries; only the first 50 are read", kNowhere}).sites.empty(), "51 excludes apply nowhere");

  Warned("paths = [\"/" + std::string(1023, 'a') + "\"]", {});
  const std::string long_path = "paths = [\"/" + std::string(1024, 'a') + "\"]";
  Check(Read(long_path).paths.empty() && Read(long_path).warnings.size() == 2, "1025 bytes of path");
  Check(Read("paths = [\"/*" + std::string(1021, '^') + "\"]").paths.empty(), "both forms of a glob are held to the limit");
  Check(Read(long_path).warnings.at(0).ends_with("is longer than 1024 bytes"), "and it says so");
  Check(Read("paths = [\"/" + Repeated(" ", 342) + "a\"]").paths.empty(), "the limit counts the path as compared");

  std::string commands, vars;
  for (int i = 0; i < 21; ++i) {
    if (i == 20) Check(Warned(commands, {}).commands.size() == 20, "20 commands");
    commands += "[command.c" + std::to_string(i) + "]\ntitle = \"T\"\n";
  }
  Check(Warned(commands, {"only the first 20 commands are read"}).commands.size() == 20, "the 21st command is left out");
  vars = "[vars]\n";
  for (int i = 0; i < 51; ++i) {
    if (i == 50) Check(Warned(vars, {}).vars.size() == 50, "50 vars");
    vars += "v" + std::to_string(i) + " = 1\n";
  }
  Check(Warned(vars, {"only the first 50 vars are read"}).vars.size() == 50, "the 51st var is left out");
  Warned("[vars]\n" + std::string(48, 'a') + " = 1", {});
  Check(Read("[vars]\n" + std::string(49, 'a') + " = 1").vars.empty(), "a var name of 49 bytes");
  Warned("[vars]\nx = \"" + std::string(1024, 'a') + "\"", {});
  Warned("[vars]\nx = \"" + std::string(1025, 'a') + "\"", {"vars.x: is longer than 1024 bytes"});
  Warned("[command.a]\ntitle = \"" + std::string(200, 't') + "\"", {});
  Check(Read("[command.a]\ntitle = \"" + std::string(201, 't') + "\"").commands.empty(), "a title of 201 bytes");

  std::string unknown;
  for (int i = 0; i < 23; ++i) unknown += "k" + std::to_string(i) + " = 1\n";
  const BoostFile many = Read(unknown);
  Check(many.warnings.size() == 20 && many.more_warnings == 3, "20 warnings are kept and the rest counted");

  const std::string css(256 * 1024, ' ');
  CheckEq(CheckBoostCss(css).problem, "", "256 KiB of CSS");
  CheckEq(CheckBoostCss(css + " ").problem, "larger than 256 KiB", "one byte more");
  const std::string script(512 * 1024, ' ');
  CheckEq(BoostScriptProblem(script), "", "512 KiB of script");
  CheckEq(BoostScriptProblem(script + " "), "larger than 512 KiB", "one byte more");
  CheckEq(BoostScriptProblem("\xff"), "not UTF-8 text", "a script that is not UTF-8");
  CheckEq(BoostScriptProblem(""), "", "an empty script");
  Check(kMaxSuperBoostFolderEntries == 1024 && kMaxSuperBoosts == 200, "the folder limits");
}

// ---- Hosts ----

void Hosts() {
  g_section = "hosts";
  const auto taken = [](const std::string& written, const std::string& want) {
    const BoostFile file = Warned("sites = [\"" + written + "\"]", {});
    CheckEq(Sites(file), want + " ", written);
  };
  taken("mail.google.com", "mail.google.com");
  taken("*.google.com", "*.google.com");
  taken("GitHub.COM", "github.com");
  taken(" example.com ", "example.com");
  taken("example.com.", "example.com");
  taken("localhost", "localhost");
  taken("my_host.example", "my_host.example");
  taken("xn--bcher-kva.example", "xn--bcher-kva.example");
  taken("127.0.0.1", "127.0.0.1");
  taken("203.0.113.255", "203.0.113.255");
  taken("co.uk", "co.uk");  // the one host
  taken("*.example.co.uk", "*.example.co.uk");
  taken("*.me.github.io", "*.me.github.io");
  taken(std::string(63, 'a') + ".com", std::string(63, 'a') + ".com");
  Check(Sites(Warned("sites = [\"a.com\", \"A.com\", \"a.com.\", \"*.a.com\"]", {})) == "a.com *.a.com ", "no repeats");

  const auto refused = [](const std::string& written, const std::string& why) {
    const BoostFile file = Read("sites = [\"good.example\", \"" + written + "\"]");
    CheckEq(Sites(file), "good.example ", "refused: " + written);
    Check(file.warnings.size() == 1 && file.warnings[0].starts_with("sites: \"") && file.warnings[0].find(why) != std::string::npos,
          written + ": " + Joined(file.warnings));
  };
  const std::string url = "without https://, a port or a path";
  refused("https://a.com", url);
  refused("a.com/x", url);
  refused("a.com:8080", url);
  refused("[::1]", url);
  refused("a.com?q", url);
  refused("a.com#x", url);
  refused("user@a.com", url);
  refused("*", "is every website");
  refused("*.", "is every website");
  refused("*.com", "is every site of a top-level domain");
  refused("*.com.", "is every site of a top-level domain");
  refused("*.localhost", "is every site of a top-level domain");
  for (const char* suffix : {"*.co.uk", "*.com.au", "*.co.jp", "*.github.io", "*.pages.dev", "*.netlify.app", "*.vercel.app", "*.blogspot.com", "*.appspot.com",
                             "*.herokuapp.com", "*.CO.UK.", "*.s3.amazonaws.com", "*.XN--55QX5D.CN."}) {
    refused(suffix, "is every site under a public suffix: name one domain under it");
  }
  // The caller's answer is the one that counts.
  const BoostFile asked = ReadBoostFile("x", "sites = [\"*.a.test\", \"*.b.test\", \"a.test\", \"*.co.uk\"]", Os::kMac,
                                        [](std::string_view host) { return host == "a.test"; });
  CheckEq(Sites(asked), "*.b.test a.test *.co.uk ", "the predicate is asked about each *. host");
  // With no answer about public suffixes, no "*." site is taken, and the warning says where it is checked.
  const BoostFile unchecked = ReadBoostFile("x", "sites = [\"*.example.test\", \"a.test\", \"*.XN--55QX5D.CN.\"]", Os::kMac, nullptr);
  CheckEq(Sites(unchecked), "a.test ", "only the site without *.");
  CheckLines(unchecked.warnings, {"sites: \"*.example.test\" is checked by the browser, which knows the public suffixes: a site with * before it is not accepted here",
                                  "sites: \"*.XN--55QX5D.CN.\" is checked by the browser, which knows the public suffixes: a site with * before it is not accepted here"},
             "and says that the browser checks the rest");
  Check(ReadBoostFile("x", "sites = [\"*.example.test\"]", Os::kMac, nullptr).sites.empty() && ReadBoostFile("*.x", std::nullopt, Os::kMac, nullptr).sites.empty(),
        "a boost with only those applies to no page");
  refused("a.*", "\"*\" is only written first");
  refused("*a.com", "\"*\" is only written first");
  refused("**.a.com", "\"*\" is only written first");
  for (const char* bad : {"", ".", "a..com", ".a.com", "-a.com", "a-.com", "a.-b", "a b.com", "*.127.0.0.1", "1.2.3", "256.1.1.1", "01.2.3.4", "1.2.3.4.5",
                          "0x7f.0.0.1", "a.1", "a.0x1"}) {
    refused(bad, "is not a host");
  }
  refused("caf\xC3\xA9.example", "punycode");
  refused(std::string(64, 'a') + ".com", "is not a host");
  const std::string label = std::string(63, 'a') + ".";
  taken(label + label + label + std::string(61, 'a'), label + label + label + std::string(61, 'a'));
  refused(label + label + label + std::string(62, 'a'), "is not a host");
}

// ---- Paths ----

bool Matches(const std::string& glob, const std::string& path) {
  const BoostFile file = Read("paths = ['" + glob + "']");
  Check(file.warnings.empty(), "glob " + glob + ": " + Joined(file.warnings));
  return BoostMatchesPage(file, "https", "example.com", path);
}

void Globs() {
  g_section = "globs";
  Check(Matches("/", "/") && !Matches("/", "/a"), "the root alone");
  Check(Matches("/", ""), "an empty path is the root");
  Check(Matches("/*", "/") && Matches("/*", "/a/b?c"), "everything");
  Check(Matches("/mail/*", "/mail/u/0") && Matches("/mail/*", "/mail/"), "under a folder");
  Check(Matches("/mail/*", "/mail"), "and the folder itself");
  Check(!Matches("/mail/*", "/mailbox") && !Matches("/mail/*", "/x/mail/") && Matches("/mail/*", "/mail?x"), "nothing else, and any query");
  Check(Matches("/a*", "/a") && Matches("/a*", "/a/b") && !Matches("/a*", "/b"), "a star is any run, slashes included");
  Check(Matches("/*/popout*", "/mail/u/0/popout?x=1") && !Matches("/*/popout*", "/popout"), "stars in the middle");
  Check(Matches("/a*b*c", "/a1b2c") && Matches("/a*b*c", "/abbc") && !Matches("/a*b*c", "/acb"), "pieces in order");
  Check(!Matches("/a*a", "/a") && Matches("/a*a", "/aa"), "the ends do not overlap");
  Check(!Matches("/*ab*ab", "/xab") && Matches("/*ab*ab", "/abab"), "each piece is used once");
  Check(Matches("/a/*/c", "/a/b/c") && !Matches("/a/*/c", "/a/b/cd"), "the end is held");
  Check(!Matches("/A", "/a"), "capitals count");

  // A glob is a path part and, after its first "?", a query part: each is matched to its own, and "*" does not cross.
  Check(Matches("/s?q=*", "/s?q=1") && !Matches("/s?q=*", "/sxq=1") && !Matches("/s?q=*", "/sq=1"), "a question mark ends the path part");
  Check(Matches("/a", "/a?x=1") && Matches("/a", "/a?") && Matches("/a*", "/a?x=1"), "without one, any query");
  Check(Matches("/a?x=1", "/a?x=1") && !Matches("/a?x=1", "/a?x=1&y=2") && !Matches("/a?x=1", "/a") && Matches("/a?x=1*", "/a?x=1&y=2"), "the query part is all of the query");
  Check(Matches("/a?", "/a") && Matches("/a?", "/a?") && !Matches("/a?", "/a?x"), "a glob that ends ? takes an empty query");
  Check(Matches("/a?*", "/a") && Matches("/a?*", "/a?x") && Matches("/a?*", "/a?x?y"), "and ?* any");
  Check(!Matches("/docs/*.js", "/docs/?next=app.js") && Matches("/docs/*.js", "/docs/x.js?next=1"), "a star in the path does not reach the query");
  Check(!Matches("/docs*?mode=public", "/docs?next=?mode=public") && Matches("/docs*?mode=public", "/docs?mode=public") &&
            Matches("/docs*?*mode=public", "/docs?next=?mode=public"),
        "nor does the query part start in the query");
  Check(Matches("/a?b/*", "/a?b/c") && !Matches("/a?b/*", "/a?b") && !Matches("/a?b/*", "/a?x"), "only the path part has the folder rule");
  Check(Matches("/a?x=?", "/a?x=?") && Matches("/a?x=a?b", "/a?x=a?b"), "a ? in the query is itself");

  // An address is read in units: one character, or one whole "%XX".
  Check(Matches("/A~", "/%41%7e") && Matches("/a", "/%61") && Matches("/a-b_c9.d", "/a%2Db%5Fc%39%2Ed") && Matches("/ab", "/a%62"), "the escape of an unreserved character is the character");
  Check(Matches("/pay.html", "/pay%2Ehtml") && Matches("/pay.html", "/pay%2ehtml"), "in any case, and a dot is one");
  Check(!Matches("/asset*41", "/asset%41") && Matches("/asset*41", "/asset%34%31") && Matches("/asset*41", "/asset41"), "a glob character is not part of an escape");
  Check(!Matches("/A*22", "/%41%22") && Matches("/A*22", "/%41%32%32") && Matches("/A*", "/%41%22"), "the escape of anything else is a unit of its own");
  Check(!Matches("/s?q=a?b", "/s?q=a%3Fb") && Matches("/s?q=a?b", "/s?q=a?b"), "a ? of the query is itself, not an escape");
  Check(!Matches("/a/b", "/a%2Fb") && !Matches("/a?b", "/a%3Fb") && !Matches("/a=b", "/a%3Db") && !Matches("/a&b", "/a%26b"), "so it is none of / ? = &");
  Check(Matches("/a*b", "/a%2Fb") && Matches("/a*", "/a%2Eb") && !Matches("/a*c", "/a%2Eb"), "a star takes it");
  Check(!Matches("/a*", "/b") && !Matches("/a", "/a%"), "a lone % is a character that is none of a glob's");
  Check(Matches("/a*4z", "/a%4z") && Matches("/a*zz", "/a%zz"), "a bad escape is its characters");
  Check(Matches("/a*", "/a%2") && Matches("/a*", "/a%zz"), "and so is a bad escape");
  Check(Matches("/caf*", "/caf%C3%A9") && Matches("/caf*", "/caf%c3%a9") && Matches("/caf*", "/caf%e1") && Matches("/caf*", "/caf%E1%80"), "bytes above ASCII, valid or not");
  Check(Matches("/a*", "/a b") && Matches("/a*b", "/a\"b") && Matches("/a*", "/a\xC3\xA9") && !Matches("/a*20", "/a ") && !Matches("/a*A9", "/a\xC3\xA9"),
        "a character a glob cannot hold is a unit that no glob character matches");
  Check(!Matches("/a*1", "/a%41") && !Matches("/a*41", "/a%41") && !Matches("/a*", "/"), "no raw text is looked at");
  Check(!Matches("/mail/*", "/abcd") && !Matches("/mail/*", "/mai"), "a folder takes only its own stem");
  Check(Matches("/s?q=A", "/s?q=%41") && Matches("/s?q=*&r=1", "/s?q=%2F&r=1") && !Matches("/s?q=*&r=1", "/s?q=%26r=1"), "the same for the query");

  // The wildcard against a plain one, for every glob and text of up to 7 characters over a, b and *.
  const auto reference = [](const std::string& glob, const std::string& text) {
    std::vector<std::vector<char>> reaches(glob.size() + 1, std::vector<char>(text.size() + 1, 0));
    reaches[0][0] = 1;
    for (size_t i = 1; i <= glob.size(); ++i) {
      for (size_t j = 0; j <= text.size(); ++j) {
        reaches[i][j] = glob[i - 1] == '*' ? (reaches[i - 1][j] || (j > 0 && reaches[i][j - 1])) : (j > 0 && glob[i - 1] == text[j - 1] && reaches[i - 1][j - 1]);
      }
    }
    return reaches[glob.size()][text.size()] != 0;
  };
  size_t compared = 0;
  for (unsigned code = 0; code < 3u * 3 * 3 * 3 * 3 * 3 * 3; ++code) {
    std::string glob = "/x";
    for (unsigned rest = code, i = 0; i < 7; ++i, rest /= 3) glob += "ab*"[rest % 3];
    const BoostFile file = Read("paths = [\"" + glob + "\"]");
    for (unsigned text_code = 0; text_code < 2u * 2 * 2 * 2 * 2 * 2 * 2 * 2; text_code += 7) {
      std::string text = "/x";
      for (unsigned rest = text_code, i = 0; i < 8; ++i, rest /= 2) text += "ab"[rest % 2];
      for (const size_t length : {text.size(), text.size() - 1, text.size() - 3}) {
        const std::string shown = text.substr(0, length);
        Check(BoostPageInScope(file, "example.com", shown, "") == reference(glob, shown), "wildcard: " + glob + " and " + shown);
        ++compared;
      }
    }
  }
  Check(compared > 10000, "many compared");
  Check(Matches("/*aab*c", "/aaabc") && Matches("/*aabaaab*c", "/aabaabaaabc") && Matches("/x**y", "/xy") && Matches("/x***", "/x") && Matches("/*aabaaaa*c", "/aabaaabaaaac"), "a piece that begins again, and empty ones");

  const auto scope = [](const std::string& glob, const std::string& path, const std::string& query) {
    return BoostPageInScope(Read("paths = [\"" + glob + "\"]"), "example.com", path, query);
  };
  Check(scope("/s?q=*", "/s", "q=1") && !scope("/s?q=*", "/s", "r=1") && scope("/s", "/s", "q=1") && scope("/s?", "/s", ""), "the page's path and query are given apart");
  Check(!scope("/s?q=*", "/s?q=1", "") && !scope("/docs*?mode=public", "/docs", "next=?mode=public"), "and the path is not looked into for a query");
  const BoostFile everything = Read("");
  Check(BoostPageInScope(everything, "example.com", "/anything", "q") && BoostPageInScope(everything, "example.com", "", ""), "no paths: every page");
  BoostFile none = Read("");
  none.ok = false;
  Check(!BoostPageInScope(none, "example.com", "/", ""), "not for one that did not load");
  none.ok = true;
  none.sites.clear();
  Check(!BoostPageInScope(none, "example.com", "/", ""), "nor for one with no site");
  // The stem of a glob that ends "/*" is a glob too: an exclusion with a star in it must not be read as that text.
  const BoostFile admitted = Read("paths = [\"/a*\"]\nexclude = [\"/a*/*\"]");
  Check(!BoostPageInScope(admitted, "example.com", "/abc", "") && !BoostPageInScope(admitted, "example.com", "/a", "") && !BoostPageInScope(admitted, "example.com", "/a/x", ""),
        "an exclusion with a star in its stem leaves out what the stem matches");
  const BoostFile stem = Read("paths = [\"/a*/*\"]");
  Check(BoostPageInScope(stem, "example.com", "/abc", "") && BoostPageInScope(stem, "example.com", "/a", "") && BoostPageInScope(stem, "example.com", "/ab/c", "") &&
            !BoostPageInScope(stem, "example.com", "/b", ""),
        "and in paths, a stem with a star is taken");
  const BoostFile queried = Read("paths = [\"/a*\"]\nexclude = [\"/a*/*?x=1\"]");
  Check(!BoostPageInScope(queried, "example.com", "/abc", "x=1") && BoostPageInScope(queried, "example.com", "/abc", "y=1") && BoostPageInScope(queried, "example.com", "/abc", "x=12") &&
            BoostPageInScope(queried, "example.com", "/abc", "") && !BoostPageInScope(queried, "example.com", "/abc/d", "x=1"),
        "the stem is matched with the query part's constraint");
  const BoostFile queried_in = Read("paths = [\"/a*/*?x=1\"]");
  Check(BoostPageInScope(queried_in, "example.com", "/abc", "x=1") && !BoostPageInScope(queried_in, "example.com", "/abc", "y=1") && BoostPageInScope(queried_in, "example.com", "/a", "x=1"),
        "in paths too");
  // The Chrome Web Store is refused whatever the sites say.
  const BoostFile store = Read("sites = [\"chromewebstore.google.com\", \"chrome.google.com\"]");
  Check(BoostPageInScope(store, "chrome.google.com", "/", "") && !BoostPageInScope(store, "chromewebstore.google.com", "/", "") &&
            !BoostPageInScope(store, "Chromewebstore.Google.com.", "/anything", "q=1") && !BoostPageInScope(store, "chrome.google.com", "/webstore", "") &&
            !BoostPageInScope(store, "chrome.google.com", "/webstore/detail/x", "") && !BoostPageInScope(store, "chrome.google.com", "/%77ebstore", "") &&
            !BoostPageInScope(store, "chrome.google.com", "/WebStore", "") && !BoostPageInScope(store, "chrome.google.com", "/WEBSTORE/x", "") &&
            !BoostPageInScope(store, "chrome.google.com", "/%57ebstore", "") && !BoostPageInScope(store, "chrome.google.com", "/%57eb%53tore/detail", "x=1") &&
            BoostPageInScope(store, "chrome.google.com", "/webstorefoo", "") && BoostPageInScope(store, "chrome.google.com", "/WebStores/x", "") &&
            BoostPageInScope(store, "chrome.google.com", "/x/webstore", "") && BoostPageInScope(store, "chrome.google.com", "/webstores", ""),
        "not the Web Store");
  const std::string big(kMaxBoostAddressBytes, 'a');
  Check(BoostPageInScope(everything, "example.com", "/" + big.substr(1), "") && BoostPageInScope(everything, "example.com", "/", big) && !BoostPageInScope(everything, "example.com", "/" + big, "") &&
            !BoostPageInScope(everything, "example.com", "/", big + "a"),
        "an address that is too long is in no scope, at the limit it is");
  const BoostFile hostile = Read("paths = [\"/*aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab*aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab\"]\nexclude = [\"/*aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac\"]");
  Check(!BoostPageInScope(hostile, "example.com", "/" + std::string(kMaxBoostAddressBytes - 1, 'a'), "") && !BoostPageInScope(hostile, "example.com", "/", std::string(kMaxBoostAddressBytes, 'a')), "a long address is read in linear time");

  const auto refused = [](const std::string& written, const std::string& why) {
    const BoostFile file = Read("paths = [\"/ok\", \"" + written + "\"]");
    CheckLines(file.paths, {"/ok"}, "refused: " + written);
    Check(file.warnings.size() == 1 && file.warnings[0].find(why) != std::string::npos, written + ": " + Joined(file.warnings));
  };
  refused("*/x", "must start with /");
  refused("", "must start with /");
  for (const char* dots : {"/.", "/..", "/a/./b", "/a/../b", "/./?x"}) refused(dots, "part, which no address keeps");
  Check(Read("paths = [\"/.well-known/*\", \"/a/...\", \"/a.b/c..d\", \"/x?u=/../\"]").paths.size() == 4, "other dots are fine");
  Check(Read("paths = [\"/" + std::string(1023, 'a') + "\"]").paths.size() == 1, "1,024 bytes");
  refused("/" + std::string(1024, 'a'), "is longer than 1024 bytes");
}

// A glob holds only the characters that an address can write one way, so what Chromium compares is what was written.
void PlainGlobs() {
  g_section = "plain globs";
  const std::string why = ", which an address can write in more than one way: write * in its place";
  // `glob` as written in the file (a TOML string), `shown` as it is once read.
  const auto refused = [&](const std::string& key, const std::string& glob, const std::string& named, const std::string& shown = std::string()) {
    const BoostFile file = Read(key + " = [\"/ok\", \"" + glob + "\"]");
    std::vector<std::string> warnings = {key + ": \"" + (shown.empty() ? glob : shown) + "\" has \"" + named + "\"" + why};
    if (key == "exclude") {
      // An exclude that is not read whole could let in a page it was written for: the boost applies to no page.
      warnings.push_back(kNowhere);
      Check(file.sites.empty() && BoostMatchPatterns(file).empty(), "no page: " + key + " " + glob);
    } else {
      // A path that is left out narrows the boost to the others.
      Check(file.paths == std::vector<std::string>{"/ok"} && !file.sites.empty(), "the other path stays: " + glob);
    }
    CheckLines(file.warnings, warnings, key + " " + glob);
  };
  const std::string allowed = "-._~/*?=&";
  for (const char* key : {"paths", "exclude"}) {
    // Every printable ASCII character: the plain ones are taken, every other is refused and named.
    for (int c = 0x21; c < 0x7F; ++c) {
      const std::string one(1, static_cast<char>(c));
      if (c == '"' || c == '\\') continue;  // written in TOML with an escape: below
      const std::string glob = "/a" + one + "b";
      if (std::isalnum(c) || allowed.find(one) != std::string::npos) {
        Check(Warned(std::string(key) + " = [\"" + glob + "\"]", {}).sites.size() == 1, std::string(key) + " takes " + glob);
      } else {
        refused(key, glob, one);
      }
    }
    refused(key, "/a\\\"b", "\"", "/a\"b");
    refused(key, "/a\\\\b", "\\", "/a\\b");
    refused(key, "/a b", " ");
    refused(key, "/a/* ", " ");
    // The escape of a character is no plainer than the character: an address writes %41 and A for the same, and a pattern is not matched against both.
    for (const char* escape : {"%41", "%7e", "%2F", "%3f", "%27", "%7B", "%2541", "%", "%4", "%zz"}) refused(key, std::string("/a") + escape + "b", "%");
    // A letter outside ASCII is named whole.
    refused(key, "/caf\xC3\xA9", "\xC3\xA9");
    refused(key, "/a\xE2\x82\xAC", "\xE2\x82\xAC");
    refused(key, "/a\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80");
    for (const char* control : {"\\t", "\\u007F", "\\u0001", "\\n"}) {
      const BoostFile file = Read(std::string(key) + " = [\"/ok\", \"/a" + control + "b\"]");
      Check(file.warnings.size() >= 1 && file.warnings[0].find("write * in its place") != std::string::npos, std::string(key) + " refuses a control character");
    }
    // The first refused one is named, and the rest are not told over.
    const BoostFile two = Read(std::string(key) + " = [\"/a(b)\"]");
    Check(two.warnings[0] == std::string(key) + ": \"/a(b)\" has \"(\"" + why, "the first is named");
  }
  // An address can be written in more than one way, and no list of them is whole: what cannot be written one way is not accepted.
  const BoostFile spelled = Read("exclude = [\"/x(((((%2541\"]");
  Check(spelled.sites.empty() && spelled.exclude.empty(), "exclude /x(((((%2541");
  const BoostFile mixed = Read("exclude = [\"/a%E2%80%AE\"]");
  Check(mixed.sites.empty() && mixed.exclude.empty(), "exclude /a%E2%80%AE");
  const BoostFile letter = Read("paths = [\"/%41\"]");
  Check(letter.sites.empty() && letter.paths.empty() && !BoostMatchesPage(letter, "https", "example.com", "/A"), "paths /%41");
  // The wildcard reaches over a character, so it is the way to write one.
  const BoostFile wild = Read("exclude = [\"/x*\"]");
  Check(!BoostMatchesPage(wild, "https", "example.com", "/x(((((A") && !BoostMatchesPage(wild, "https", "example.com", "/x%28%28%28%28%28%2541") &&
            !BoostMatchesPage(wild, "https", "example.com", "/x"),
        "a star takes what is not written");
}

// What is registered for a glob: it is the glob, once, as written. Chromium is told the host only.
void Emitted() {
  g_section = "emitted";
  const BoostFile file = Read("sites = [\"a.com\"]\nhttp = true\npaths = [\"/x/*\", \"/y\", \"/x/*\"]\nexclude = [\"/x/no\", \"/*.js?v=*\", \"/x/no\"]");
  CheckLines(file.paths, {"/x/*", "/y"}, "paths, once");
  CheckLines(file.exclude, {"/x/no", "/*.js?v=*"}, "excludes, once, as written");
  CheckLines(file.warnings, {}, "nothing to say");
  CheckLines(BoostMatchPatterns(file), {"https://a.com/*", "http://a.com/*"}, "the host and nothing of the path");
  const auto excluded = [](const std::string& glob, const std::string& page) {
    return !BoostMatchesPage(Read("exclude = [\"" + glob + "\"]"), "https", "example.com", page);
  };
  Check(excluded("/pay.html", "/pay.html") && excluded("/pay.html", "/pay%2Ehtml") && excluded("/pay.html", "/pay%2ehtml") && !excluded("/pay.html", "/payxhtml"),
        "an address is excluded however it writes an unreserved character");
  Check(excluded("/a*", "/a%28b") && excluded("/pay*", "/pay%41") && excluded("/pay*", "/pay%2f"), "a star takes what is escaped");
  Check(!excluded("/search*/admin", "/search?next=%2Fadmin") && excluded("/search*", "/search?next=%2Fadmin"), "the query is not the path");
  Check(excluded("/docs*?mode=public", "/docs?mode=public") && !excluded("/docs*?mode=public", "/docs?next=?mode=public"), "and a query part is the whole query");
  Check(excluded("/mail/*", "/mail") && excluded("/mail/*", "/mail/u/0") && !excluded("/mail/*", "/mailbox"), "a folder");
  Check(excluded("/s?p/*", "/s?p/q") && !excluded("/s?p/*", "/s?p"), "a folder after a query mark is not its own");
  Check(excluded("/*", "/") && excluded("/*", "/a?b=c"), "everything");
  const std::string long_glob = "/" + std::string(1022, 'a') + "*";
  Check(Read("exclude = [\"" + long_glob + "\"]").exclude == std::vector<std::string>{long_glob}, "a long glob is not cut");
}

void Patterns() {
  g_section = "patterns";
  const BoostFile plain = Read("sites = [\"a.com\", \"*.b.org\"]");
  CheckLines(BoostMatchPatterns(plain), {"https://a.com/*", "https://*.b.org/*"}, "https, every path");
  const BoostFile full = Read("sites = [\"a.com\"]\nhttp = true\npaths = [\"/x/*\", \"/y\"]\nexclude = [\"/x/no\"]");
  CheckLines(BoostMatchPatterns(full), {"https://a.com/*", "http://a.com/*"}, "schemes; the path is always /*, and the core decides the rest");
  CheckLines(full.paths, {"/x/*", "/y"}, "the paths");
  CheckLines(full.exclude, {"/x/no"}, "the excluded");
}

void Pages() {
  g_section = "pages";
  const BoostFile f = Read("sites = [\"a.com\", \"*.b.org\"]\nexclude = [\"/no*\"]\nenabled = false");
  Check(BoostMatchesPage(f, "https", "a.com", "/"), "the site, also when the boost is off");
  Check(BoostMatchesPage(f, "https", "A.com.", "/"), "capitals and a trailing dot of the host");
  Check(!BoostMatchesPage(f, "https", "x.a.com", "/") && !BoostMatchesPage(f, "https", "a.com.evil.example", "/") && !BoostMatchesPage(f, "https", "xa.com", "/"),
        "no subdomain without *.");
  Check(BoostMatchesPage(f, "https", "b.org", "/") && BoostMatchesPage(f, "https", "x.y.b.org", "/") && !BoostMatchesPage(f, "https", "xb.org", "/"),
        "*. is the domain and its subdomains");
  Check(!BoostMatchesPage(f, "http", "a.com", "/"), "not http");
  for (const char* scheme : {"chrome", "chrome-extension", "file", "ws", ""}) Check(!BoostMatchesPage(f, scheme, "a.com", "/"), std::string("not ") + scheme);
  Check(!BoostMatchesPage(f, "https", "a.com", "/no/way") && BoostMatchesPage(f, "https", "a.com", "/yes"), "exclude");
  Check(!BoostMatchesPage(f, "https", "", "/"), "no host");
  Check(BoostMatchesPage(Read("http = true"), "http", "example.com", "/") && !BoostMatchesPage(Read("http = true"), "ftp", "example.com", "/"), "http = true");

  const BoostFile store = Read("sites = [\"*.google.com\"]\nhttp = true");
  Check(!BoostMatchesPage(store, "https", "chromewebstore.google.com", "/"), "not the Web Store");
  Check(!BoostMatchesPage(store, "https", "chrome.google.com", "/webstore") && !BoostMatchesPage(store, "https", "chrome.google.com", "/webstore/x") &&
            !BoostMatchesPage(store, "https", "chrome.google.com", "/webstore?x"),
        "not the old Web Store");
  Check(BoostMatchesPage(store, "https", "chrome.google.com", "/webstores") && BoostMatchesPage(store, "https", "mail.google.com", "/webstore"), "but the rest");
}

// ---- What a stylesheet loads ----

std::string Loads(const std::string& css) {
  const BoostCssCheck check = CheckBoostCss(css);
  Check(check.problem.empty(), "usable: " + css);
  std::string out;
  for (const CssLoad& load : check.loads) {
    const char* kind = load.kind == CssLoadKind::kUrl        ? "url"
                       : load.kind == CssLoadKind::kImport   ? "import"
                       : load.kind == CssLoadKind::kImageSet ? "set"
                       : load.kind == CssLoadKind::kVariable ? "var"
                                                             : "prop";
    out += std::string(kind) + " " + load.address + " @" + load.host + "; ";
  }
  Check(check.loads_from_network() == !out.empty(), "loads_from_network: " + css);
  return out;
}

void Loaded(const std::string& css, const std::string& want) { CheckEq(Loads(css), want, css); }
void Data(const std::string& css) { CheckEq(Loads(css), "", css); }

void Css() {
  g_section = "css";
  const std::string one = "url https://e.example/a @e.example; ";
  Loaded("a{background:url(https://e.example/a)}", one);
  Loaded("a{background:url(\"https://e.example/a\")}", one);
  Loaded("a{background:url('https://e.example/a')}", one);
  Loaded("a{background:url(  https://e.example/a  )}", one);
  Loaded("a{background:url(\n\t\"https://e.example/a\"\n)}", one);
  Loaded("a{background:url(\r\n\f https://e.example/a \r\n)}", one);
  Loaded("a{background:url(\"https://e.example/a\" /* c */)}", one);
  Loaded("a{background:URL(https://e.example/a)}", one);
  Loaded("a{background:uRl(\"https://e.example/a\")}", one);
  Loaded("a{background:\\75rl(https://e.example/a)}", one);
  Loaded("a{background:\\000075 \\72\\6C(https://e.example/a)}", one);
  Loaded("a{background:u\\rl(\"https://e.example/a\")}", one);
  Loaded("a{background:url(\\68ttps://e.example/a)}", one);
  Loaded("a{background:url(\"ht\\74ps://e.example/a\")}", one);
  Loaded("a{background:url(\"https://e.exam\\\nple/a\")}", one);
  Loaded("a{background:url(https://e.example/a", one);
  Loaded("a{background:url(\"https://e.example/a", one);
  Loaded("a{cursor:url(https://e.example/a), auto}", one);
  Loaded("@font-face{src:local(x), url(https://e.example/a) format(\"woff2\")}", one);
  Loaded("a{x: 1.url(https://e.example/a)}", one);
  Loaded("a{x: foo(url(https://e.example/a))}", one);
  Loaded("a[b=\"x\"]{}\n/* c */ a { b : url( https://e.example/a ) }", one);

  // Escapes: six hex digits at most, and what is no character becomes U+FFFD.
  Loaded("a{b:url(https://\\000065e.example/a)}", "url https://ee.example/a @ee.example; ");
  Loaded("a{b:url(x\\0 y)}", "url x\xEF\xBF\xBDy @; ");
  Loaded("a{b:url(x\\D800 y)}", "url x\xEF\xBF\xBDy @; ");
  Loaded("a{b:url(x\\110000 y)}", "url x\xEF\xBF\xBDy @; ");
  // A letter above ASCII is part of a name.
  Data("a{x: \xC3\xA9url(\"https://e.example/a\")}");
  // An escaped ")" does not end a broken URL.
  Data("a{b:url(x y\\) url(https://e.example/a)}");
  // Not the url function.
  Data("a{background:url (https://e.example/a)}");
  Data("a{background:u/**/rl(https://e.example/a)}");
  Data("a{x: 1url(\"https://e.example/a\")}");
  Data("a{x: -url(\"https://e.example/a\")}");
  Data("a{x: #url(\"https://e.example/a\")}");
  Data("a{x: xurl(\"https://e.example/a\")}");
  Data("a{x: @url(\"https://e.example/a\")}");
  // In a comment or a string.
  Data("/* url(https://e.example/a) */");
  Data("/* @import \"https://e.example/a\"; */ a{}");
  Data("/* url(https://e.example/a)");
  Data("a{content:\"url(https://e.example/a)\"}");
  Data("a{content:'@import \"https://e.example/a\"'}");
  Data("a[href^=\"https://\"]{color:red}");
  Data("a{content:\"https://e.example/a\"}");
  // A URL token that is broken loads nothing, and what is in it is not read again.
  Data("a{b:url(https://e.example/a b)}");
  Data("a{b:url(x\"y url( z)}");
  Data("a{b:url(a(b)}");
  Data("a{b:url(var(--x))}");
  Data("a{b:url(/**/\"x\")}");
  // A string broken by a line break is no address, and reading goes on.
  Loaded("a{b:url(\"x\ny\")}\nc{d:url(https://e.example/a)}", one);
  Loaded("a{b:url(x y) url(https://e.example/a)}", one);
  Loaded("a{b:url(x y\\)z) url(https://e.example/a)}", one);
  // A comment marker inside url( is part of the address.
  Loaded("a{b:url(/**/x)}", "url /**/x @; ");

  // NUL is U+FFFD to a browser, so what follows it is no scheme: the address is relative.
  const auto with_nul = [](const char* before, const char* after) { return std::string(before) + std::string(1, '\0') + after; };
  Loaded(with_nul("a{b:url(\"", "data:,x\")}"), "url \xEF\xBF\xBD""data:,x @; ");
  Loaded(with_nul("a{b:url(", "data:,x)}"), "url \xEF\xBF\xBD""data:,x @; ");
  Loaded(with_nul("a{b:url('", "')}"), "url \xEF\xBF\xBD @; ");
  Loaded(with_nul("@import '", "data:,x';"), "import \xEF\xBF\xBD""data:,x @; ");
  Loaded(with_nul("a{b:image-set(\"", "data:,x\")}"), "set \xEF\xBF\xBD""data:,x @; ");
  Check(CheckBoostCss("a{b:url(\"\xED\xA0\x80""data:,x\")}").problem == "not UTF-8 text", "a surrogate is not used");

  // Addresses that are not on the network.
  // An empty address is the page's own, which Blink can fetch, so it counts, as written or after it is trimmed.
  Loaded("a{b:url()} c{d:url(\"\")} e{f:url(  )}", "url  @; url  @; url  @; ");
  Loaded("a{b:url(\" \")}", "url   @; ");
  Loaded("a{b:url(' ')} c{d:url(\"\t\")}", "url   @; url \t @; ");
  Loaded("a{background-image:url(\"\")}", "url  @; ");
  Loaded("a{filter:url(\" \")}", "url   @; ");
  for (const char* property : {"filter", "clip-path", "marker", "marker-start", "marker-mid", "marker-end", "fill", "stroke", "FILL", "-webkit-filter",
                               "-webkit-clip-path", "f\\69ll"}) {
    Data("a{" + std::string(property) + ":url(#x)} b{" + property + " : url(\"#x\") !important}");
    Data("a:hover{" + std::string(property) + ":blur(1px) url(#x)}");
  }
  const std::string element = "url #x @; ";
  for (const char* property : {"background", "background-image", "mask-image", "content", "cursor", "backdrop-filter", "c", "--x", "border-image"}) {
    Loaded("a{" + std::string(property) + ":url(#x)}", element);
    Loaded("a{" + std::string(property) + ":url(\"#x\")}", element);
  }
  Loaded("a{fill:red; background:url(#x)}", element);
  Loaded("a{fill:red} b{background:url(#x)}", element);
  // Only an address that starts with # names an element; one that starts with a space or control character does not.
  Loaded("a{filter:url(\" #x\")}", "url  #x @; ");
  Loaded("a{filter:url(' #x')}", "url  #x @; ");
  Loaded("a{filter:url(\"\t#x\")}", "url \t#x @; ");
  Data("a{filter:url( \"#x\" )}");
  Data("a{filter:url(  #x  )}");
  Data("a{filter:url(#x)}");
  // Only as the value itself: inside a function that fetches (cross-fade, image-set), or in a mask, it is an address.
  for (const char* load : {"a{mask:url(#x)}", "a{mask-image:url(#x)}", "a{-webkit-mask:url(\"#x\")}", "a{filter:-webkit-cross-fade(url(#x), url(#y), 50%)}",
                           "a{filter:cross-fade(url(\"#x\") 50%, red)}", "a{fill:image-set(url(#x) 1x)}", "a{clip-path:image(url(#x))}", "a{stroke:f(url(#x))}"}) {
    Check(!Loads(load).empty(), std::string("a load: ") + load);
  }
  Loaded("a{mask:image-set(url(#x) 1x)}", element);
  Loaded("a{mask:image-set(\"#x\" 1x)}", "set #x @; ");
  Loaded("@import url(#x);", "import #x @; ");
  Loaded("url(#x)", element);
  Loaded("a{filter:x}url(#x)", element);
  Data("a{b:url(data:image/png;base64,AA==)} c{d:url(\"DATA:text/plain,x\")}");
  Data("a{b:url(blob:x)} c{d:url(about:blank)}");

  // Addresses that are.
  Loaded("a{b:url(//e.example/a)}", "url //e.example/a @e.example; ");
  Loaded("a{b:url(\"\\\\\\\\e.example\\\\a\")}", "url \\\\e.example\\a @e.example; ");
  Loaded("a{b:url(\"/\\\\e.example/a\")}", "url /\\e.example/a @e.example; ");
  Loaded("a{b:url(HTTP://E.Example:81/a)}", "url HTTP://E.Example:81/a @e.example; ");
  Loaded("a{b:url(https://u:p@e.example/a)}", "url https://u:p@e.example/a @e.example; ");
  Loaded("a{b:url(https:e.example?q@x)}", "url https:e.example?q@x @e.example; ");
  Loaded("a{b:url(https:\\5c\\5c e.example#f)}", "url https:\\\\e.example#f @e.example; ");
  Loaded("a{b:url(https://e.example\\5c @o.example/)}", "url https://e.example\\@o.example/ @e.example; ");
  Loaded("a{b:url(https://[::1]:8/a)}", "url https://[::1]:8/a @[::1]; ");
  Loaded("a{b:url(\"ht\ttps://e.ex\\A ample/a\")}", "url ht\ttps://e.ex\nample/a @e.example; ");
  Loaded("a{b:url(\"  //e.example/a  \")}", "url   //e.example/a   @e.example; ");
  Loaded("a{b:url(/pixel.gif?v=1)}", "url /pixel.gif?v=1 @; ");
  Loaded("a{b:url(pixel.gif)}", "url pixel.gif @; ");
  Loaded("a{b:url(chrome-extension://abc/x)}", "url chrome-extension://abc/x @chrome-extension:; ");
  Loaded("a{b:url(wss://e.example)}", "url wss://e.example @e.example; ");
  Loaded("a{b:url(x/y:z)}", "url x/y:z @; ");  // "x/y" is no scheme

  const std::string imported = "import https://e.example/a @e.example; ";
  Loaded("@import \"https://e.example/a\";", imported);
  Loaded("@import 'https://e.example/a' screen;", imported);
  Loaded("@import url(https://e.example/a);", imported);
  Loaded("@import url(\"https://e.example/a\") layer(x);", imported);
  Loaded("@import/**/\"https://e.example/a\";", imported);
  Loaded("@import /* a */\n/* b */ url( \"https://e.example/a\" );", imported);
  Loaded("@import\"https://e.example/a\"", imported);
  Loaded("@IMPORT \"https://e.example/a\";", imported);
  Loaded("@\\69mport \"https://e.example/a\";", imported);
  Loaded("\xEF\xBB\xBF@import \"https://e.example/a\";", imported);
  Loaded("a{} @import \"https://e.example/a\";", imported);
  Loaded("@import \"local.css\";", "import local.css @; ");
  Loaded("@import url(data:text/css,a{});", "import data:text/css,a{} @data:; ");
  Loaded("@import \"data:text/css,a{}\";", "import data:text/css,a{} @data:; ");
  Loaded("@import \"\"; @import screen; @charset \"utf-8\";", "import  @; ");
  Data("@imports \"https://e.example/a\";");
  Data("@import x \"https://e.example/a\";");

  // image-set and src load from plain text.
  const std::string set = "set https://e.example/a @e.example; ";
  Loaded("a{b:image-set(\"https://e.example/a\" 1x)}", set);
  Loaded("a{b:-webkit-image-set(\"https://e.example/a\" 1x)}", set);
  Loaded("a{b:IMAGE-SET(\"https://e.example/a\" 1x)}", set);
  Loaded("a{b:im\\61ge-set(\"https://e.example/a\" 1x)}", set);
  Loaded("@font-face{src:src(\"https://e.example/a\")}", set);
  Loaded("a{b:image-set(url(a.png) 1x, \"https://e.example/a\" 2x)}", "url a.png @; " + set);
  Loaded("a{b:image-set(x([\"https://e.example/a\"]) 1x)}", set);
  Loaded("a{b:image-set({\"https://e.example/a\"})}", set);
  Data("a{b:image-set(\"data:image/png,x\" 1x type(\"image/png\"))}");
  Loaded("a{b:image-set(url(\"x\") type(\"image/png\"))}", "url x @; ");
  Data("a{b:image-set(x) \"https://e.example/a\"}");
  Loaded("a{b:image-set(var(--x) 1x)}", "var  @?; ");
  Loaded("a{b:image-set(env(x) 1x)}", "var  @?; ");
  Loaded("a{b:src(attr(data-x))}", "var  @?; ");
  Loaded("a{b:image-set(inherit(--x) 1x)}", "var  @?; ");
  Loaded("@function --f() { result: \"x\"; } a{b:image-set(--f() 1x)}", "var  @?; ");
  Data("a{width:--f()}");
  Data("a{width:calc(var(--x) * 2)}");

  // A variable where a resource is taken: the page decides what it holds.
  const std::string variable = "var  @?; ";
  for (const char* property : {"background", "background-image", "BACKGROUND-IMAGE", "border-image", "border-image-source", "list-style", "list-style-image", "content",
                               "cursor", "mask", "mask-image", "mask-border", "mask-border-source", "-webkit-mask-image", "-webkit-mask-box-image",
                               "-webkit-mask-box-image-source", "-webkit-box-reflect", "shape-outside", "offset", "offset-path", "filter", "backdrop-filter",
                               "clip-path", "fill", "stroke", "marker", "marker-start", "marker-mid", "marker-end", "src", "symbols", "additive-symbols",
                               "prefix", "suffix", "negative", "pad", "initial-value", "result", "b\\61 ckground"}) {
    Loaded("a{" + std::string(property) + ":var(--x)}", variable);
  }
  Loaded("a{background-image: var(--hero)}", variable);
  Loaded("a{background: env(x)}", variable);
  Loaded("a{content: attr(data-x)}", variable);
  Loaded("a{background: inherit(--x)}", variable);
  Loaded("a{background: --f()}", variable);
  Loaded("a{background: linear-gradient(red, var(--x))}", variable);
  Loaded("a{color:red;background:var(--x)}", variable);
  Loaded("a{ b{c:d} background:var(--x)}", variable);
  Loaded("@media x { a { background : var(--x) } }", variable);
  Loaded("a{ &:hover { background: var(--x) } }", variable);
  Loaded("a{ div:not(.b) { background: var(--x) } }", variable);
  Loaded("a{--y:{a:b}; background: var(--x)}", variable);
  Loaded("a{width: f(;); background: var(--x)}", variable);
  Loaded("a{background: f(;) var(--x)}", variable);
  Loaded("a{/**/background/**/:/**/var(--x)}", variable);
  Loaded("a{} b{background: var(--x)}", variable);
  Data("a{color: var(--x); width: env(y); margin: attr(z px); --background: var(--x)}");
  Data("a{background-color: var(--x)}");
  Data("a{color:red; background var(--x)}");
  Data("a{! background: var(--x)}");
  Data("a{color: background: var(--x)}");
  Data("background: var(--x)");
  Data("a:hover{color:var(--x)} background:hover{color:var(--x)}");
  Data("a{background:red} b{color:var(--x)}");
  Data("a{background:red; color:var(--x)}");
  Data("a{ filter:hover { color: var(--x) } }");

  // A custom property holding an address as text, which an image-set can load.
  const std::string prop = "prop https://e.example/a @e.example; ";
  Loaded(":root{--a: \"https://e.example/a\"}", prop);
  Loaded("a{--a /* c */ : 'https://e.example/a';}", prop);
  Loaded("a{--a: x(y; z) \"https://e.example/a\"}", prop);
  Loaded("a{--a:\"//e.example/a\"}", "prop //e.example/a @e.example; ");
  Data("a{--sep:\"//\"} b{--c:\"// note\"} c{--d:\"https:\"} d{--e:\"a/b\"} e{--f:\"data:text/plain,x\"}");
  Data("a{--a:\"mailto:x@e.example\"}");
  Data("a{--a:1} b{c:\"https://e.example/a\"}");
  Data("a{--a:1; c:\"https://e.example/a\"}");
  Loaded("a{--a: {b: c; d: \"https://e.example/a\"}}", prop);
  Data("a{b:var(--a, \"https://e.example/a\")}");

  // @namespace's address is a name, and nothing fetches it.
  Data("@namespace url(http://www.w3.org/1999/xhtml);");
  Data("@namespace svg \"http://www.w3.org/2000/svg\";");
  Data("@NAMESPACE svg url(\"http://www.w3.org/2000/svg\"); a{}");
  Loaded("@namespace url(http://n.example/);\na{b:url(https://e.example/a)}", one);
  Loaded("@namespace url(http://n.example/); @import \"https://e.example/a\";", imported);
  Data("\xEF\xBB\xBF@namespace url(http://n.example/);");
  Loaded("a{}\n@namespace x url(http://n.example/);\nb{c:url(https://e.example/a)}", one);
  Loaded("@namespace x { b: url(https://e.example/a) }", one);
  // Only where an at-rule begins.
  Loaded("a{ @namespace url(https://e.example/a)}", one);
  Loaded("a @namespace url(https://e.example/a)", one);

  // The declaration a load is in.
  const auto declared = [](const std::string& css, const std::string& want) {
    const BoostCssCheck found = CheckBoostCss(css);
    Check(found.loads.size() == 1 && found.loads[0].property == want, css + " is in " + (found.loads.empty() ? std::string("nothing") : found.loads[0].property));
  };
  declared("a{background: var(--x)}", "background");
  declared("a{color:red; -webkit-MASK-image : var(--x)}", "mask-image");
  declared("a{b\\61 ckground-image:url(x)}", "background-image");
  declared("a{background-image: image-set(\"x\" 1x)}", "background-image");
  declared("a{--My-Url: \"https://e.example/a\"}", "--My-Url");
  declared("a{--x: url(x)}", "--x");
  declared("a{width: url(\"x\")}", "width");
  declared("@import \"x\";", "");
  declared("url(x)", "");
  declared("a{background:red} url(x)", "");
  Check(Read("[vars]\nbg = \"url(x)\"").var_loads.at(0).property == "--boost-bg", "a var's load names it");

  Check(CheckBoostCss("a{}\nb{}\r\nc{d:url(x)}\f\n\ne{f:url(y)}").loads.at(0).line == 3, "line of the first load");
  Check(CheckBoostCss("a{}\nb{}\r\nc{d:url(x)}\f\n\ne{f:url(y)}").loads.at(1).line == 6, "CRLF is one line, FF another");
  Check(CheckBoostCss("/*\n\n*/a{b:\"\\\n\" url(x\n)}").loads.at(0).line == 4, "lines inside comments and strings count");

  const BoostCssCheck check = CheckBoostCss("a{b:url(https://a.example/1) url(https://a.example/2) url(x) url(https://b.example) image-set(var(--c))}");
  Check(check.hosts == std::vector<std::string>({"a.example", "", "b.example", "?"}), "each host once, in order");
  CheckEq(BoostLoadsText(check), "loads from a.example, the page's own site, b.example and 1 more", "the sentence");
  CheckEq(BoostLoadsText(CheckBoostCss("a{b:url(x) url(//a.example)}")), "loads from the page's own site and a.example", "two");
  CheckEq(BoostLoadsText(CheckBoostCss("a{b:image-set(var(--c))}")), "loads from an address made from a variable", "one");
  CheckEq(BoostLoadsText(CheckBoostCss("a{}")), "", "nothing");
  CheckEq(BoostLoadsText(CheckBoostCss("a{b:url(\"https://a\\202E b\")}")), "loads from a b", "a host is shown without direction controls");

  std::string many;
  for (int i = 0; i < 25; ++i) many += "a{b:url(https://h" + std::to_string(i) + ".example)}";
  const BoostCssCheck capped = CheckBoostCss(many);
  Check(capped.loads.size() == 20 && capped.more_loads == 5 && capped.hosts.size() == 20, "20 loads are listed and the rest counted");
  const BoostCssCheck long_address = CheckBoostCss("a{b:url(https://e.example/a" + Repeated("\xC3\xA9", 600) + ")}");
  Check(long_address.loads.size() == 1 && long_address.loads[0].address.size() == 1023 && long_address.loads[0].address.ends_with("\xC3\xA9"),
        "a long address is cut at the end of a character");
}

// ---- Commands ----

void CommandIds() {
  g_section = "commands";
  CheckEq(BoostCommandId("mail.google.com", "snooze-monday"), "boost.mail.google.com.snooze-monday", "id");
  Check(ParseBoostCommandId("boost.mail.google.com.snooze-monday") == BoostCommandRef{"mail.google.com", "snooze-monday"}, "parsed");
  Check(ParseBoostCommandId("boost.a.b_c") == BoostCommandRef{"a", "b_c"}, "short");
  for (const char* bad : {"", "boost.", "boost.a", "boost..a", "boost.a.", "user.a.b", "theme.a.b", "boosts.a.b", "boost.A.b", "boost.a.B", "boost.a.b c"}) {
    Check(!ParseBoostCommandId(bad), std::string("not one: ") + bad);
  }
}

// ---- The Scripts switch ----

void ScriptsKeys() {
  g_section = "scripts key";
  const std::string text = "sites = [\"a.com\", \"*.b.org\"]\npaths = [\"/x\", \"/y\"]\nexclude = [\"/z\", \"/w\"]\npermissions = [\"tabs.open\", \"tabs.read\"]";
  const std::string key = BoostScriptsKey(Read(text));
  Check(key.size() == 1 + 6 * 65 && key.starts_with("1:"), "a version and six hashes");
  // The form is stored in Profiles: it must not change.
  CheckEq(BoostScriptsKey(Read("sites = [\"a.com\"]")),
          "1:4eeda4e66e2c8e8d947b7116416567ce5bfe75cc1572adec1fb29f6bf0a11681:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b85"
          "5:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855:28720365c5e7476a011e4f43ac003ee5f16247a263b9d623aa85ed311d73bf3"
          "9:afed2f77cefe58d821f08e334aeb42e52facc63c4f97e9d5d18f53fd0e285953:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b85"
          "5",
          "the key of a plain boost");
  CheckEq(BoostScriptsKey(Read("sites = [\"*.b.org\", \"a.com\", \"a.com\"]\npaths = [\"/y\", \"/x\"]\nexclude = [\"/w\", \"/z\"]\n"
                               "permissions = [\"tabs.read\", \"tabs.open\"]")),
          key, "the order of a list does not matter");
  CheckEq(BoostScriptsKey(Read(text + "\nname = \"N\"\nenabled = false\nrun_at = \"start\"\n[vars]\na = 1\n[command.c]\ntitle = \"C\"")), key,
          "what is not hashed");
  CheckEq(BoostScriptsOffReason(key, Read(text)), "", "unchanged");

  const auto changed = [&](const std::string& now, const std::string& what) {
    const BoostFile file = Read(now);
    Check(BoostScriptsKey(file) != key, "the key changes with " + what);
    CheckEq(BoostScriptsOffReason(key, file), "Scripts is off again: boost.toml changed " + what, what);
  };
  const std::string sites = "sites = [\"a.com\", \"*.b.org\"]\n", paths = "paths = [\"/x\", \"/y\"]\n", exclude = "exclude = [\"/z\", \"/w\"]\n",
                    permissions = "permissions = [\"tabs.open\", \"tabs.read\"]";
  changed("sites = [\"a.com\", \"b.org\"]\n" + paths + exclude + permissions, "sites");
  changed("sites = [\"a.com\"]\n" + paths + exclude + permissions, "sites");
  changed(text + "\nhttp = true", "sites");
  changed(sites + "paths = [\"/x\"]\n" + exclude + permissions, "paths");
  changed(sites + exclude + permissions, "paths");
  changed(sites + paths + "exclude = [\"/z\"]\n" + permissions, "exclude");
  changed(text + "\nframes = \"all\"", "frames");
  changed(text + "\nworld = \"main\"", "world");
  changed(sites + paths + exclude + "permissions = [\"tabs.open\"]", "permissions");
  changed(sites + paths + exclude + "permissions = [\"tabs.open\", \"tabs.read\", \"pins.read\"]", "permissions");
  changed("sites = [\"a.com\"]\n" + paths + exclude + "permissions = [\"tabs.open\"]\nframes = \"all\"", "sites, frames and permissions");
  // A path moved to `exclude` is a change of both.
  Check(BoostScriptsKey(Read("paths = [\"/a\"]")) != BoostScriptsKey(Read("exclude = [\"/a\"]")), "paths and exclude are apart");

  const std::string unknown = "Scripts is off again: what this boost may do has to be allowed once more";
  for (const std::string& stored : {std::string(), std::string("x"), "2" + key.substr(1), key + ":00", std::string("1")}) {
    CheckEq(BoostScriptsOffReason(stored, Read(text)), unknown, "a stored key of another form: " + stored.substr(0, 8));
  }
}

// ---- Hostile input ----

void Hostile() {
  g_section = "hostile";
  Check(!Read(std::string(20u << 20, 'a')).ok, "a huge boost.toml");
  Check(!CheckBoostCss(std::string(20u << 20, '(')).problem.empty(), "a huge stylesheet");
  Check(!BoostScriptProblem(std::string(20u << 20, ';')).empty(), "a huge script");
  Check(!Read("sites = " + std::string(30000, '[') + std::string(30000, ']')).ok, "deeply nested TOML");
  Check(!Read("a" + Repeated(".a", 30000) + " = 1").ok, "a key of many parts");
  Check(!Read("name = \"\xff\"").ok, "a boost.toml that is not UTF-8");
  Check(!Read(std::string("name = \"a\0b\"", 12)).ok, "a NUL in boost.toml");

  const size_t n = 250000;
  Data(std::string(n, '('));
  Data(Repeated("a{", n / 2));
  Data(std::string(n, ')') + std::string(n / 50, '{'));
  Data(Repeated("x(", n / 2));
  Check(CheckBoostCss("image-set(" + std::string(100000, '(') + Repeated("\"a\"", 30000)).more_loads == 30000 - 20, "many strings, deep in an image-set");
  Data(Repeated("/*", n / 2));
  Data(Repeated("url(x y)", n / 16));
  Data(std::string(n, '\\'));
  Data(Repeated("\\110000 ", n / 16) + Repeated("\\0", n / 16));
  Data(Repeated("\"", n));
  Data(Repeated("\n", n));
  Check(CheckBoostCss(Repeated("url(x)", n / 6)).more_loads == n / 6 - 20, "very many loads");
  CheckEq(CheckBoostCss("a{}\xff").problem, "not UTF-8 text", "a stylesheet that is not UTF-8");
  CheckEq(CheckBoostCss("\xc0\xaf").problem, "not UTF-8 text", "an overlong slash");
  Check(CheckBoostCss("\xff").loads.empty(), "and nothing else is said of it");
  Data(std::string("a{b:\0url(https://e.example/a)}", 30));  // "\uFFFDurl" is another name

  std::string sites = "sites = [";
  for (int i = 0; i < 3000; ++i) sites += "\"s" + std::to_string(i) + ".example\",";
  Check(Read(sites + "]").sites.size() == 50, "many sites");
  std::string paths = "paths = [";
  for (int i = 0; i < 6000; ++i) paths += "\"/p\",";
  Check(Read(paths + "]").paths.size() == 1, "many paths");

  // A glob of many stars against a long address is matched in one pass for each piece.
  const BoostFile stars = Read("paths = [\"/" + Repeated("*a", 500) + "*b\"]");
  Check(stars.paths.size() == 1 && !BoostMatchesPage(stars, "https", "example.com", "/" + std::string(2u << 20, 'a')), "many stars");

  std::vector<std::string> names;
  for (int i = 0; i < 1024; ++i) names.push_back(std::string(300, static_cast<char>(1 + i % 120)) + std::to_string(i));
  Check(SelectBoostFolders(names, true).skipped.size() <= 19, "many bad folders");
}

// ---- The shipped example ----

void ShippedExample(const char* path) {
  g_section = "shipped example";
  std::ifstream in(path, std::ios::binary);
  Check(in.good(), std::string("opens ") + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  for (const Os os : {Os::kMac, Os::kLinux, Os::kWindows}) {
    const BoostFile file = ReadBoostFile("mail.google.com", text, os, TestSuffix);
    Check(file.ok, "loads: " + file.error);
    CheckLines(file.warnings, {}, "no warnings");
    CheckEq(file.name, "Compact Gmail", "name");
    CheckEq(Sites(file), "mail.google.com ", "sites");
    Check(file.enabled && !file.http && !file.all_frames && file.run_at == BoostRunAt::kIdle && file.world == BoostWorld::kIsolated, "settings");
    CheckLines(BoostMatchPatterns(file), {"https://mail.google.com/*"}, "patterns");
    CheckLines(file.paths, {"/mail/*"}, "paths");
    CheckLines(file.exclude, {"/mail/u/*/popout*"}, "exclude");
    CheckLines(file.permissions, {"tabs.open"}, "permissions");
    Check(file.commands.size() == 1 && file.commands[0].name == "snooze-monday" && file.commands[0].key.has_value(), "the command and its key");
    Check(file.vars.size() == 1 && file.vars[0].name == "density" && file.var_loads.empty(), "the var");
    Check(BoostMatchesPage(file, "https", "mail.google.com", "/mail/u/0/") && !BoostMatchesPage(file, "https", "mail.google.com", "/mail/u/0/popout?x"),
          "its pages");
  }
}

}  // namespace

int main(int argc, char** argv) {
  Ids();
  Folders();
  Defaults();
  Keys();
  NotLoaded();
  WrongValues();
  VarValues();
  NeverWider();
  Limits();
  Hosts();
  Globs();
  PlainGlobs();
  Emitted();
  Patterns();
  Pages();
  Css();
  CommandIds();
  ScriptsKeys();
  Hostile();
  if (argc > 1) {
    ShippedExample(argv[1]);
  } else {
    Check(false, "no path to the shipped example was given");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
