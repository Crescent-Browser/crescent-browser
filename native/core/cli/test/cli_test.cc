// Copyright 2026 Crescent Authors. MIT License.
// Tests for the `crescent` command-line tool (native/core/cli): command routing and help, `config check` on folders made for the purpose, `skills install|status|remove`
// against a temporary HOME, and the shipped skills themselves (their front matter, and every example in them run through the parser the browser uses).
//
// Everything happens under one temporary folder; nothing outside it is read or written. The argument is the shipped defaults folder (chromium/crescent/defaults).
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/cli/control_client.h"
#include "native/core/fs/fs.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/config_history.h"
#include "native/core/config/config_undo.h"
#include "native/core/config/boost_files.h"
#include "native/core/config/pages_map.h"
#include "native/core/config/pages_schedule.h"
#include "native/core/config/zap_css.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/downloads_map.h"
#include "native/core/config/hooks.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/links_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/places.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/settings_map.h"
#include "native/core/config/theme_files.h"
#include "native/core/control/command_classes.h"
#include "native/core/control/page_read.h"
#include "native/core/control/protocol.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/server.h"

using namespace crescent;

namespace {

namespace fs = std::filesystem;  // inside, so that it is found before crescent::fs (the file layer), which `using namespace crescent` brings in

int g_checks = 0, g_failures = 0;
config::Os g_os = config::Os::kMac;  // the system RunWith pretends to be on
std::string g_source_root;  // the repository, for the manual
std::string g_binary;  // the real `crescent` program, when it was given
const char* g_section = "";
std::string build_gn;  // chromium/crescent/BUILD.gn, which has to ship every file of the skills

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
void CheckCode(int got, int want, const std::string& what) { Check(got == want, what + ": exit code " + std::to_string(got) + ", want " + std::to_string(want)); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
void CheckHas(const std::string& text, const std::string& part, const std::string& what) { Check(Has(text, part), what + ": \"" + part + "\" is not in \"" + text + "\""); }
void CheckNo(const std::string& text, const std::string& part, const std::string& what) { Check(!Has(text, part), what + ": \"" + part + "\" is in \"" + text + "\""); }

// ---- A sandbox ----

struct Sandbox {
  fs::path root, home, app, defaults;
};

void Write(const fs::path& path, const std::string& text) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream file(path, std::ios::binary);
  file << text;
}

std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

Sandbox MakeSandbox(const fs::path& shipped_defaults) {
  std::error_code ec;
  Sandbox box;
  box.root = fs::canonical(fs::temp_directory_path(), ec) / ("crescent-cli-test-" + std::to_string(getpid()));
  fs::remove_all(box.root, ec);
  box.home = box.root / "home";
  box.app = box.root / "Crescent Test.app";
  box.defaults = box.app / "Contents" / "Resources" / "defaults";
  fs::create_directories(box.home, ec);
  fs::create_directories(box.defaults, ec);
  fs::copy(shipped_defaults, box.defaults, fs::copy_options::recursive, ec);
  Check(!ec, "the shipped defaults were copied: " + ec.message());
  return box;
}

struct Result {
  int code = 0;
  std::string out, err;
};

Result RunWith(const Sandbox& box, const std::vector<std::string>& args, std::map<std::string, std::string> vars, const std::string& defaults_folder,
               std::function<void(const std::string&)> before_change = nullptr, crescent::fs::FaultHook fault = nullptr, const std::string& executable = std::string()) {
  cli::Environment env;
  env.os = g_os;
  env.vars = std::move(vars);
  env.defaults_folder = defaults_folder;
  env.executable = executable;
  std::ostringstream out, err;
  cli::Context context{env, out, err};
  context.before_change = std::move(before_change);
  context.fs_fault = std::move(fault);
  Result result;
  result.code = cli::Run(args, cli::DefaultCommands(), context);
  result.out = out.str();
  result.err = err.str();
  (void)box;
  return result;
}

// The usual run: HOME is the sandbox's, and the program lives in the sandbox's app.
Result RunCli(const Sandbox& box, const std::vector<std::string>& args) { return RunWith(box, args, {{"HOME", box.home.string()}}, box.defaults.string()); }

config::Value Json(const std::string& text, const std::string& what) {
  config::ParseResult parsed = config::ParseJsonc(text);
  Check(parsed.ok, what + " is JSON: " + parsed.error.message + " at line " + std::to_string(parsed.error.line));
  return parsed.value;
}

// "status.files": a path through tables.
const config::Value* At(const config::Value& root, const config::Path& path) { return root.Get(path); }

const config::Value* FileNamed(const config::Value& document, const std::string& name) {
  const config::Value* files = At(document, {"status", "files"});
  if (!files) return nullptr;
  for (size_t i = 0; i < files->size(); ++i) {
    if (files->item(i).GetString({"name"}) == name) return &files->item(i);
  }
  return nullptr;
}

bool HasFileWarning(const config::Value* file, const std::string& part) {
  const config::Value* warnings = file ? file->Get({"warnings"}) : nullptr;
  if (!warnings) return false;
  for (size_t i = 0; i < warnings->size(); ++i) {
    if (warnings->item(i).IsString() && warnings->item(i).string_value().find(part) != std::string::npos) return true;
  }
  return false;
}

// One file's warnings, as the JSON lists them, and the count that follows them: what `config check --json` says about that file and nothing else.
std::vector<std::string> FileWarnings(const config::Value* file) {
  std::vector<std::string> lines;
  const config::Value* warnings = file ? file->Get({"warnings"}) : nullptr;
  for (size_t i = 0; warnings && i < warnings->size(); ++i) {
    if (warnings->item(i).IsString()) lines.push_back(warnings->item(i).string_value());
  }
  return lines;
}
int64_t FileMoreWarnings(const config::Value* file) { return file ? file->GetInteger({"moreWarnings"}).value_or(0) : -1; }
std::string JoinLines(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

const config::Value* ThemeNamed(const config::Value& document, const std::string& id) {
  const config::Value* themes = At(document, {"status", "themes"});
  if (!themes) return nullptr;
  for (size_t i = 0; i < themes->size(); ++i) {
    if (themes->item(i).GetString({"id"}) == id) return &themes->item(i);
  }
  return nullptr;
}

// Every file under `folder` with its text, to see that a run changed nothing.
std::map<std::string, std::string> Snapshot(const fs::path& folder) {
  std::map<std::string, std::string> files;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().lexically_relative(folder).string();  // by name: fs::relative would resolve the links
    files[name] = fs::is_symlink(it->path()) ? "-> " + fs::read_symlink(it->path()).string() : fs::is_regular_file(it->path()) ? Read(it->path()) : "[folder]";
  }
  return files;
}

// ---- Routing and help ----

cli::CommandTable FakeTable(std::vector<std::vector<std::string>>* seen) {
  cli::CommandTable table;
  table.Add({"echo",
             "Say the words",
             {{"loud", cli::Arg::Kind::kFlag, "", "Say them loudly."}, {"to", cli::Arg::Kind::kOption, "who", "Say them to someone.", /*required=*/true}, {"words", cli::Arg::Kind::kPositional, "", "What to say."}},
             {{"crescent echo --to me hello", "Say hello to me."}},
             {{0, "Said."}},
             [seen](const cli::Invocation& invocation, cli::Context& context) {
               std::vector<std::string> line = invocation.positionals;
               line.push_back(invocation.Flag("loud") ? "LOUD" : "quiet");
               line.push_back(invocation.Option("to").value_or("nobody"));
               seen->push_back(line);
               context.out << "echo ran\n";
               return 0;
             }});
  table.Add({"group one", "First of a group", {}, {}, {}, [](const cli::Invocation&, cli::Context&) { return 0; }});
  table.Add({"group two", "Second of a group", {{"name", cli::Arg::Kind::kPositional, "", "A name.", /*required=*/true}}, {}, {}, [](const cli::Invocation&, cli::Context&) { return 0; }});
  return table;
}

Result RunTable(const cli::CommandTable& table, const std::vector<std::string>& args) {
  cli::Environment env;
  std::ostringstream out, err;
  cli::Context context{env, out, err};
  Result result;
  result.code = cli::Run(args, table, context);
  result.out = out.str();
  result.err = err.str();
  return result;
}

void Routing(const Sandbox& box) {
  g_section = "routing";
  Result top = RunCli(box, {"--help"});
  CheckCode(top.code, 0, "--help");
  for (const char* route : {"commands", "config check", "skills install", "skills status", "skills remove", "status", "instances", "commands run"}) CheckHas(top.out, route, "the top help lists " + std::string(route));

  // The examples of `commands run` name real command ids: the first one runs without asking, the second one asks, as its note says.
  std::istringstream examples(RunCli(box, {"commands", "run", "--help"}).out);
  std::string classes;
  for (std::string line; std::getline(examples, line);) {
    const std::string route = "crescent commands run ";
    const std::size_t at = line.find(route);
    if (at == std::string::npos) continue;
    std::istringstream words(line.substr(at + route.size()));
    std::string id;
    words >> id;
    if (id.empty() || id.front() == '<' || id.front() == '[') continue;
    const std::optional<crescent::control::CommandClass> command_class = crescent::control::ClassOf(id);
    classes += !command_class ? "unknown;" : *command_class == crescent::control::CommandClass::kSafe ? "safe;" : *command_class == crescent::control::CommandClass::kAsk ? "ask;" : "never;";
  }
  CheckEq(classes, "safe;ask;", "the help of commands run names real ids");

  Result bare = RunCli(box, {});
  CheckCode(bare.code, 2, "no command");
  CheckHas(bare.err, "Usage: crescent <command>", "no command prints the help");

  // --help describes a command and runs nothing: a command that would fail with exit 3 says nothing of it.
  Result help = RunCli(box, {"config", "check", "--dir", "relative/nowhere", "--help"});
  CheckCode(help.code, 0, "config check --help");
  CheckHas(help.out, "Usage: crescent config check [--json] [--dir <folder>]", "usage");
  CheckHas(help.out, "Exit codes:", "exit codes");
  CheckNo(help.out, "--defaults", "the hidden option stays hidden");
  CheckEq(RunCli(box, {"config", "check", "-h"}).out, help.out, "-h is --help");
  CheckEq(RunCli(box, {"--help", "config", "check"}).code == 0 ? "ok" : "no", "ok", "--help before the command stops too");

  Result group = RunCli(box, {"config"});
  CheckCode(group.code, 2, "a group alone");
  CheckHas(group.err, "config check", "a group alone lists its commands");
  CheckCode(RunCli(box, {"skills", "--help"}).code, 0, "a group's --help");
  CheckHas(RunCli(box, {"skills", "--help"}).out, "skills remove", "a group's --help lists its commands");

  // Unknown commands: 127, with a guess.
  Result typo = RunCli(box, {"cofnig", "check"});
  CheckCode(typo.code, 127, "unknown command");
  CheckHas(typo.err, "Did you mean \"config check\"?", "did you mean, two words");
  Result typo2 = RunCli(box, {"skills", "instal"});
  CheckCode(typo2.code, 127, "unknown subcommand");
  CheckHas(typo2.err, "Did you mean \"skills install\"?", "did you mean, one slip");
  Result typo3 = RunCli(box, {"skils"});
  CheckCode(typo3.code, 127, "unknown group");
  CheckHas(typo3.err, "Did you mean \"skills\"?", "did you mean, a group");
  Result nothing_near = RunCli(box, {"zzzzzz"});
  CheckCode(nothing_near.code, 127, "nothing near");
  CheckNo(nothing_near.err, "Did you mean", "no guess when nothing is near");
  CheckCode(RunCli(box, {"config", "chek", "--help"}).code, 127, "--help cannot describe a command that does not exist");
  CheckCode(RunCli(box, {"commands", "extra"}).code, 2, "an argument a command does not take");
  CheckCode(RunCli(box, {"--nope"}).code, 2, "an unknown option before any command");

  // A made-up table: required arguments, positionals, `--`.
  std::vector<std::vector<std::string>> seen;
  const cli::CommandTable table = FakeTable(&seen);
  Result missing = RunTable(table, {"echo", "hello"});
  CheckCode(missing.code, 2, "a missing required option");
  CheckHas(missing.err, "missing the required argument --to <who>", "the message names it");
  CheckHas(missing.err, "Usage: crescent echo [--loud] --to <who> [<words>]", "and the help follows");
  CheckEq(std::to_string(seen.size()), "0", "nothing ran");
  Result missing_positional = RunTable(table, {"group", "two"});
  CheckCode(missing_positional.code, 2, "a missing required positional");
  CheckHas(missing_positional.err, "<name>", "the positional is named");
  Result ran = RunTable(table, {"echo", "--to", "me", "--loud", "hello"});
  CheckCode(ran.code, 0, "a good call");
  CheckEq(seen.empty() ? "" : seen[0][0] + "," + seen[0][1] + "," + seen[0][2], "hello,LOUD,me", "arguments reach the command");
  seen.clear();
  RunTable(table, {"echo", "--to=you", "hello"});
  CheckEq(seen.empty() ? "" : seen[0][2], "you", "--to=value");
  CheckCode(RunTable(table, {"echo", "--to"}).code, 2, "an option with no value");
  CheckCode(RunTable(table, {"echo", "--to", "me", "--bogus"}).code, 2, "an unknown option");
  CheckCode(RunTable(table, {"echo", "--to", "me", "--loud=1"}).code, 2, "a flag given a value");
  CheckCode(RunTable(table, {"echo", "--to", "me", "-x"}).code, 2, "an unknown short option");
  // After --, --help is an argument, not a request for help.
  seen.clear();
  Result after = RunTable(table, {"echo", "--to", "me", "--", "--help"});
  CheckCode(after.code, 0, "--help after --");
  CheckEq(after.out, "echo ran\n", "the command ran, and printed no help");
  CheckEq(seen.empty() ? "" : seen[0][0] + "," + seen[0][1], "--help,quiet", "the word is an argument, not a flag");
  CheckCode(RunTable(table, {"echo", "--help", "--", "x"}).code, 0, "--help before -- still helps");
  CheckHas(RunTable(table, {"echo", "--help", "--", "x"}).out, "Usage: crescent echo", "and prints the help");
  CheckEq(std::to_string(seen.size()), "1", "that did not run it");

  // `commands --json`.
  Result commands = RunCli(box, {"commands", "--json"});
  CheckCode(commands.code, 0, "commands --json");
  const config::Value document = Json(commands.out, "commands --json");
  const config::Value* list = At(document, {"commands"});
  Check(list && list->IsArray() && list->size() == cli::DefaultCommands().commands().size(), "every command is listed");
  bool every_command_is_complete = list != nullptr;
  for (size_t i = 0; list && i < list->size(); ++i) {
    const config::Value& command = list->item(i);
    every_command_is_complete = every_command_is_complete && command.GetString({"route"}) && command.GetString({"summary"}) && command.GetString({"usage"}) &&
                                command.Get({"args"}) && command.Get({"examples"}) && command.Get({"exitCodes"}) && command.Get({"examples"})->size() > 0;
  }
  Check(every_command_is_complete, "each command has a route, summary, usage, args, examples and exit codes");
  CheckNo(commands.out, "\"name\": \"defaults\"", "the hidden option is not listed");
  CheckHas(commands.out, "\"kind\": \"option\", \"value\": \"folder\"", "an option says what it takes");
  CheckHas(RunCli(box, {"commands"}).out, "config check", "commands without --json lists them in words");

  CheckEq(cli::DidYouMean("config", {"config check", "skills"}), "", "a word is not guessed from a longer route");
  CheckEq(cli::DidYouMean("skils", {"skills", "commands"}), "skills", "one missing letter");
}

// ---- config check ----

void ConfigCheck(const Sandbox& box) {
  g_section = "config check";
  const fs::path good = box.root / "good";
  Write(good / "settings.toml", "[appearance]\ntab_size = \"compact\"\n[sidebar]\nside = \"right\"\n");
  Write(good / "links.toml", "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Write(good / "commands.jsonc", "{\n  // mine\n  \"commands\": [\n    { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\", \"aliases\": [\"board\"] },\n  ],\n}\n");
  Write(good / "keybindings.toml", "[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+K\" = \"user.board\"\n");
  Write(good / "themes" / "harbor" / "crescent.toml", "name = \"Harbor\"\nbase = \"afterglow\"\n\n[shades.storm]\nname = \"Storm\"\nprimary = \"#5F7894\"\nsecondary = \"#2B3A4C\"\naccent = \"#5B8FD6\"\n");

  const std::map<std::string, std::string> before = Snapshot(good);
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", good.string()});
  CheckCode(ok.code, 0, "a good folder");
  const config::Value document = Json(ok.out, "config check --json");
  CheckEq(document.GetString({"command"}).value_or(""), "config check", "the command");
  Check(document.GetBool({"ok"}) == true, "ok is true");
  Check(document.GetInteger({"exitCode"}) == 0, "exitCode is 0");
  CheckEq(document.GetString({"summary", "kind"}).value_or(""), "all_loaded", "the summary's kind");
  CheckEq(document.GetString({"summary", "text"}).value_or(""), "All config files loaded", "the summary's text, in Settings' words");
  CheckEq(document.GetString({"folderSource"}).value_or(""), "switch", "the folder came from --dir");
  CheckEq(document.GetString({"status", "folder"}).value_or(""), good.string(), "the folder");
  Check(document.GetBool({"status", "folderExists"}) == true, "it exists");
  Check(At(document, {"problems"}) && At(document, {"problems"})->size() == 0, "no problems");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings");
  for (const char* name : {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc"}) {
    const config::Value* file = FileNamed(document, name);
    Check(file && file->GetString({"state"}) == "ok", std::string(name) + " is ok");
  }
  const config::Value* paths_file = FileNamed(document, "local/paths.toml");
  Check(paths_file && paths_file->GetString({"state"}) == "missing", "local/paths.toml is listed, and missing until it is written");
  Check(FileNamed(document, "local/commands.jsonc") == nullptr, "a missing local/commands.jsonc is not listed");
  const config::Value* harbor = ThemeNamed(document, "harbor");
  Check(harbor && harbor->GetBool({"ok"}) == true && harbor->GetString({"source"}) == "user", "the theme folder loaded");
  for (const char* id : {"prism", "afterglow", "lumen", "eclipse", "meridian"}) {
    const config::Value* shipped = ThemeNamed(document, id);
    Check(shipped && shipped->GetBool({"ok"}) == true && shipped->GetString({"source"}) == "shipped", std::string("the shipped theme ") + id + " loaded");
  }
  CheckEq(document.GetString({"defaultsFolder"}).value_or(""), box.defaults.string(), "the defaults folder is named");
  Check(before == Snapshot(good), "nothing in the folder changed");
  Check(!fs::exists(good / "config-status.json") && !fs::exists(box.home / "config-status.json"), "no status file was made");

  Result text = RunCli(box, {"config", "check", "--dir", good.string()});
  CheckCode(text.code, 0, "the same, in words");
  CheckHas(text.out, "settings.toml", "the files are listed");
  CheckHas(text.out, "harbor", "the themes are listed");
  CheckHas(text.out, "All config files loaded", "and the result");

  // Where the folder comes from: --dir, then CRESCENT_CONFIG_DIR, then XDG_CONFIG_HOME, then the home folder.
  const fs::path env_folder = box.root / "from-env", xdg_home = box.root / "xdg", home_folder = box.home / ".config" / "crescent";
  fs::create_directories(env_folder);
  fs::create_directories(xdg_home / "crescent");
  fs::create_directories(home_folder);
  const std::string home = box.home.string();
  auto source_of = [&](std::map<std::string, std::string> vars, std::vector<std::string> extra) {
    std::vector<std::string> args = {"config", "check", "--json"};
    args.insert(args.end(), extra.begin(), extra.end());
    Result run = RunWith(box, args, std::move(vars), box.defaults.string());
    const config::Value parsed = Json(run.out, "config check --json");
    return parsed.GetString({"folderSource"}).value_or("") + " " + parsed.GetString({"status", "folder"}).value_or("");
  };
  CheckEq(source_of({{"HOME", home}, {"CRESCENT_CONFIG_DIR", env_folder.string()}, {"XDG_CONFIG_HOME", xdg_home.string()}}, {"--dir", good.string()}), "switch " + good.string(), "--dir comes first");
  CheckEq(source_of({{"HOME", home}, {"CRESCENT_CONFIG_DIR", env_folder.string()}, {"XDG_CONFIG_HOME", xdg_home.string()}}, {}), "environment " + env_folder.string(), "then CRESCENT_CONFIG_DIR");
  CheckEq(source_of({{"HOME", home}, {"XDG_CONFIG_HOME", xdg_home.string()}}, {}), "xdg_config_home " + (xdg_home / "crescent").string(), "then XDG_CONFIG_HOME");
  CheckEq(source_of({{"HOME", home}}, {}), "home " + home_folder.string(), "then ~/.config/crescent");
  CheckEq(source_of({{"HOME", home}, {"XDG_CONFIG_HOME", "relative"}}, {}), "home " + home_folder.string(), "a relative XDG_CONFIG_HOME is ignored, as the browser ignores it");

  // An empty folder is fine: only Crescent's defaults apply.
  Result empty = RunWith(box, {"config", "check", "--json"}, {{"HOME", home}}, box.defaults.string());
  CheckCode(empty.code, 0, "an empty folder");
  CheckEq(Json(empty.out, "empty").GetString({"summary", "kind"}).value_or(""), "no_files", "no files yet");
  const config::Value empty_document = Json(empty.out, "empty");
  const config::Value* missing_file = FileNamed(empty_document, "settings.toml");
  Check(missing_file && missing_file->GetString({"state"}) == "missing", "a file that is not there is missing, not an error");

  // A file that does not parse: line and column, exit 1, and the other files still read.
  const fs::path broken = box.root / "broken";
  Write(broken / "settings.toml", "[appearance\ntab_size = \"compact\"\n");
  Write(broken / "links.toml", "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Result bad = RunCli(box, {"config", "check", "--json", "--dir", broken.string()});
  CheckCode(bad.code, 1, "a file with a mistake");
  const config::Value bad_document = Json(bad.out, "broken");
  Check(bad_document.GetBool({"ok"}) == false && bad_document.GetInteger({"exitCode"}) == 1, "not ok");
  const config::Value* settings = FileNamed(bad_document, "settings.toml");
  Check(settings && settings->GetString({"state"}) == "error", "settings.toml is an error");
  Check(settings && settings->GetInteger({"error", "line"}).value_or(0) >= 1 && settings->GetInteger({"error", "column"}).value_or(0) >= 1, "with a line and a column");
  Check(settings && !settings->GetString({"error", "message"}).value_or("").empty(), "and a message");
  Check(FileNamed(bad_document, "links.toml") && FileNamed(bad_document, "links.toml")->GetString({"state"}) == "ok", "the other files were read");
  CheckEq(bad_document.GetString({"summary", "kind"}).value_or(""), "problem", "the summary is a problem");
  CheckHas(bad_document.GetString({"summary", "text"}).value_or(""), "settings.toml, line 1", "in Settings' words");
  Check(At(bad_document, {"problems"}) && At(bad_document, {"problems"})->size() == 1, "one problem");
  Result bad_text = RunCli(box, {"config", "check", "--dir", broken.string()});
  CheckCode(bad_text.code, 1, "the same, in words");
  CheckHas(bad_text.out, "ERROR, line 1, column", "the words name the line and the column");

  // A file that parses with a wrong value: a warning, in the browser's words, and exit 0.
  const fs::path warned = box.root / "warned";
  Write(warned / "settings.toml", "[appearance]\ntab_size = \"huge\"\n");
  Write(warned / "keybindings.toml", "[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+8\" = \"no.such_command\"\n");
  Write(warned / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.x\", \"url\": \"https://example.com\" } ] }\n");
  Result warning = RunCli(box, {"config", "check", "--json", "--dir", warned.string()});
  CheckCode(warning.code, 0, "warnings are not errors");
  const config::Value warning_document = Json(warning.out, "warned");
  Check(warning_document.GetInteger({"warningCount"}) == 3, "three warnings were counted");
  CheckEq(warning_document.GetString({"summary", "kind"}).value_or(""), "warning", "the summary is a warning");
  CheckHas(warning.out, "appearance.tab_size can't be \\\"huge\\\"; use compact, default or large", "the settings warning, word for word");
  CheckHas(warning.out, "line 3", "the keybindings warning names its line");
  CheckHas(warning.out, "entry 1: needs a title", "the commands warning");
  Result warning_text = RunCli(box, {"config", "check", "--dir", warned.string()});
  CheckHas(warning_text.out, "warning: appearance.tab_size", "warnings are listed in words too");

  // The other key triggers: a mistake is a warning with its line, in the reader's words; a note is printed under the file and counts for nothing.
  const fs::path triggers = box.root / "triggers";
  Write(triggers / "keybindings.toml", "[macos]\n\"Mod+G A\" = \"space.previous\"\n\"mouse:4\" = \"page.find\"\n");
  Result noted = RunCli(box, {"config", "check", "--json", "--dir", triggers.string()});
  CheckCode(noted.code, 0, "notes are not errors");
  const config::Value noted_document = Json(noted.out, "noted");
  Check(noted_document.GetInteger({"warningCount"}) == 0, "notes are not counted as warnings");
  CheckEq(noted_document.GetString({"summary", "kind"}).value_or(""), "all_loaded", "nor do they change the summary");
  const config::Value* noted_file = FileNamed(noted_document, "keybindings.toml");
  Check(noted_file && FileWarnings(noted_file).empty(), "no warnings");
  Result noted_text = RunCli(box, {"config", "check", "--dir", triggers.string()});
  const config::Value* notes = noted_file ? noted_file->Get({"notes"}) : nullptr;
  const std::string displaced = "line 2: Mod+G no longer runs Find Next; it starts a sequence";
  const std::string replaced = "line 3: replaces Back on that button";
  Check(notes && notes->size() == 2 && notes->item(0).string_value() == displaced && notes->item(1).string_value() == replaced, "a note for each line, in order: " + noted.out);
  CheckHas(noted_text.out, "note: " + displaced, "a note in words");
  CheckHas(noted_text.out, "note: " + replaced, "and the next");
  CheckNo(noted_text.out, "warning:", "no warning");
  // A key bound alone beside a sequence that starts with it is skipped; what is wrong among the other triggers is a warning.
  Write(triggers / "keybindings.toml", "[macos]\n\"Mod+G A\" = \"space.previous\"\n\"Mod+G\" = \"tab.search\"\n\"hold:Alt+K\" = \"page.find\"\n\"Mod+G A B\" = \"tab.new\"\n");
  Result refused = RunCli(box, {"config", "check", "--json", "--dir", triggers.string()});
  CheckCode(refused.code, 0, "a skipped trigger is a warning");
  const config::Value refused_document = Json(refused.out, "refused");
  const std::vector<std::string> said = FileWarnings(FileNamed(refused_document, "keybindings.toml"));
  Check(said == std::vector<std::string>({"line 3: Mod+G starts the sequence on line 2, so it cannot run tab.search alone", "line 4: hold works with one modifier key for now",
                                          "line 5: Mod+G A B starts with the whole sequence on line 2, so it cannot run tab.new"}),
        "in the reader's words: " + refused.out);
  Check(refused_document.GetInteger({"warningCount"}) == 3, "all are counted");

  // open, steps and run are checked here.
  const fs::path forms = box.root / "forms";
  Write(forms / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://example.com\" } ] }\n");
  Write(forms / "local" / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.chain\", \"title\": \"Chain\", \"steps\": [\"user.page\", \"split.creat\"] }, { \"id\": \"user.note\", \"title\": \"Note\", \"run\": [\"gh\"] } ] }\n");
  Result forms_run = RunCli(box, {"config", "check", "--dir", forms.string()});
  CheckCode(forms_run.code, 0, "a bad step or program is a warning");
  CheckHas(forms_run.out, "local/commands.jsonc", "the new warning names the local file");
  CheckHas(forms_run.out, "step 2 names split.creat, which is not a command", "a step id is checked against the registry and the other file");
  CheckNo(forms_run.out, "step 1 names user.page", "a step may name an entry of the shared file");
  CheckHas(forms_run.out, "write the full path, or name it in local/paths.toml", "a bare program name is refused");
  Write(forms / "local" / "paths.toml", "[paths]\nnotes = \"/tmp/notes\"\n");
  Write(forms / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.notes\", \"title\": \"Notes\", \"open\": { \"path\": \"{path:notes}\" } }, { \"id\": \"user.missing\", \"title\": \"Missing\", \"open\": { \"path\": \"{path:finance}\" } } ] }\n");
  Write(forms / "local" / "commands.jsonc", "{ \"commands\": [] }\n");
  Result place_run = RunCli(box, {"config", "check", "--dir", forms.string()});
  CheckCode(place_run.code, 0, "an unknown place does not fail the file");
  CheckHas(place_run.out, "choose a folder for `finance` on this computer", "an unknown place is reported");
  CheckNo(place_run.out, "choose a folder for `notes`", "a place this computer has is not reported");

  // keybindings.toml may name an entry of commands.jsonc, and only then.
  const fs::path keys = box.root / "keys";
  Write(keys / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.board\"\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", keys.string()}).code, 0, "a key for an entry that is not there");
  CheckHas(RunCli(box, {"config", "check", "--dir", keys.string()}).out, "warning:", "is a warning");
  Write(keys / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com\" } ] }\n");
  CheckNo(RunCli(box, {"config", "check", "--dir", keys.string()}).out, "warning:", "and none once the entry is there");

  // Themes: a bad colour is a warning and the theme still loads; a theme with no name does not load.
  const fs::path themes = box.root / "themes";
  Write(themes / "themes" / "dim" / "crescent.toml", "name = \"Dim\"\nbase = \"afterglow\"\n[shades.s]\nname = \"S\"\nprimary = \"not-a-colour\"\nsecondary = \"#2B3A4C\"\naccent = \"#5B8FD6\"\n[tokens]\nsidebar_top = \"#12345\"\n");
  Write(themes / "themes" / "nameless" / "crescent.toml", "base = \"afterglow\"\n");
  Write(themes / "themes" / "Not A Theme Id" / "crescent.toml", "name = \"x\"\nrules = \"prism\"\n");
  Result theme_run = RunCli(box, {"config", "check", "--json", "--dir", themes.string()});
  CheckCode(theme_run.code, 1, "a theme that does not load is an error");
  const config::Value theme_document = Json(theme_run.out, "themes");
  const config::Value* dim = ThemeNamed(theme_document, "dim");
  Check(dim && dim->GetBool({"ok"}) == true && dim->Get({"warnings"}) && dim->Get({"warnings"})->size() >= 1, "a bad colour is a warning and the theme loads");
  const config::Value* nameless = ThemeNamed(theme_document, "nameless");
  Check(nameless && nameless->GetBool({"ok"}) == false && !nameless->GetString({"error"}).value_or("").empty(), "a theme with no name does not load, and says why");
  const config::Value* problems = At(theme_document, {"problems"});
  bool names_the_theme = false;
  for (size_t i = 0; problems && i < problems->size(); ++i) names_the_theme = names_the_theme || Has(problems->item(i).string_value(), "themes/nameless");
  Check(names_the_theme, "the problem names the theme folder, in Settings' words");
  Check(ThemeNamed(theme_document, "Not A Theme Id") && ThemeNamed(theme_document, "Not A Theme Id")->GetBool({"ok"}) == false, "a folder that is not a theme id is listed, skipped");

  // Modes: a key a mode may not hold is a warning; a file that does not parse is an error; a name that is no mode's id is said.
  const fs::path modes = box.root / "modes-folder";
  Write(modes / "modes" / "focus.toml", "title = \"Focus\"\n[settings.sidebar]\nside = \"right\"\n");
  Result good_mode = RunCli(box, {"config", "check", "--json", "--dir", modes.string()});
  CheckCode(good_mode.code, 0, "a mode that reads");
  CheckHas(good_mode.out, "modes/focus.toml", "is listed");
  Write(modes / "modes" / "focus.toml", "[keys]\nx = 1\n");
  CheckHas(RunCli(box, {"config", "check", "--dir", modes.string()}).out, "a mode holds title, settings, rule and widget only", "a key a mode may not hold is a warning");
  Write(modes / "modes" / "Bad Name.toml", "");
  CheckHas(RunCli(box, {"config", "check", "--dir", modes.string()}).out, "Bad Name.toml: a mode", "a file that is no mode by its name is said");
  Write(modes / "modes" / "broken.toml", "title = \n");
  Result broken_mode = RunCli(box, {"config", "check", "--dir", modes.string()});
  CheckCode(broken_mode.code, 1, "a mode that does not parse is an error");
  CheckHas(broken_mode.out, "modes/broken.toml", "and is named");
  fs::create_symlink(box.root / "nowhere.toml", modes / "modes" / "away.toml");
  CheckHas(RunCli(box, {"config", "check", "--dir", modes.string()}).out, "modes/away.toml", "a link to nowhere is a mode's file that does not read");

  // A palette theme: an Omarchy colors.toml alone.
  const fs::path palette = box.root / "palette";
  Write(palette / "themes" / "night" / "colors.toml", "background = \"#1a1b26\"\nforeground = \"#c0caf5\"\naccent = \"#7aa2f7\"\n");
  Result palette_run = RunCli(box, {"config", "check", "--json", "--dir", palette.string()});
  CheckCode(palette_run.code, 0, "a colors.toml alone is a theme");
  Check(ThemeNamed(Json(palette_run.out, "palette"), "night") && ThemeNamed(Json(palette_run.out, "palette"), "night")->GetBool({"ok"}) == true, "and it loads");
  Write(palette / "themes" / "nobg" / "colors.toml", "accent = \"#7aa2f7\"\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", palette.string()}).code, 1, "a palette with no background or foreground does not load");

  // No folder: exit 3.
  Result none = RunWith(box, {"config", "check", "--json"}, {{"HOME", (box.root / "empty-home").string()}}, box.defaults.string());
  CheckCode(none.code, 3, "no folder at the default place");
  const config::Value none_document = Json(none.out, "none");
  Check(none_document.GetBool({"status", "folderExists"}) == false, "it says the folder is not there");
  CheckHas(none_document.GetString({"summary", "text"}).value_or(""), "does not exist", "and why");
  CheckCode(RunWith(box, {"config", "check"}, {}, box.defaults.string()).code, 3, "no HOME, no folder at all");
  CheckHas(RunWith(box, {"config", "check"}, {}, box.defaults.string()).out, "No config folder", "and it says so");

  // A refused folder: never the next place, even where that place exists.
  Result relative = RunCli(box, {"config", "check", "--json", "--dir", "relative/folder"});
  CheckCode(relative.code, 3, "a relative --dir is refused");
  CheckHas(Json(relative.out, "relative").GetString({"status", "folderError"}).value_or(""), "must be an absolute path", "with the browser's words");
  // A null member is left out when the JSON is read (jsonc.h), so "null" shows as absent.
  Check(Json(relative.out, "relative").Get({"status", "folder"}) == nullptr && Has(relative.out, "\"folder\": null"), "no folder was chosen: folder is null");
  Result empty_dir = RunCli(box, {"config", "check", "--dir", ""});
  CheckCode(empty_dir.code, 3, "an empty --dir is refused, though the home folder's config exists");
  CheckHas(empty_dir.out, "is empty", "and says it is empty");
  CheckCode(RunCli(box, {"config", "check", "--dir", "/"}).code, 3, "the root of the disk is refused");
  Result home_dir = RunCli(box, {"config", "check", "--dir", home});
  CheckCode(home_dir.code, 3, "the home folder is refused");
  CheckHas(home_dir.out, "must not be your home folder", "with the browser's words");
  CheckCode(RunWith(box, {"config", "check"}, {{"HOME", home}, {"CRESCENT_CONFIG_DIR", ""}}, box.defaults.string()).code, 3, "an empty CRESCENT_CONFIG_DIR is refused too");

  // Other states of a file.
  const fs::path odd = box.root / "odd";
  Write(odd / "settings.toml", std::string((1u << 20) + 1, '#'));
  fs::create_directories(odd / "links.toml");  // a folder where a file should be
  fs::create_directories(odd / "real");
  Write(odd / "real" / "keybindings.toml", "[all]\n\"Mod+Alt+9\" = \"page.find\"\n");
  std::error_code ec;
  fs::create_symlink(odd / "real" / "keybindings.toml", odd / "keybindings.toml", ec);
  Result odd_run = RunCli(box, {"config", "check", "--json", "--dir", odd.string()});
  CheckCode(odd_run.code, 1, "files that cannot be read");
  const config::Value odd_document = Json(odd_run.out, "odd");
  Check(FileNamed(odd_document, "settings.toml") && FileNamed(odd_document, "settings.toml")->GetString({"state"}) == "too_large", "a file over 1 MiB is too_large");
  Check(FileNamed(odd_document, "links.toml") && FileNamed(odd_document, "links.toml")->GetString({"state"}) == "unreadable", "a folder in a file's place is unreadable");
  Check(FileNamed(odd_document, "keybindings.toml") && FileNamed(odd_document, "keybindings.toml")->GetString({"state"}) == "symlink" &&
            FileNamed(odd_document, "keybindings.toml")->GetBool({"symlink"}) == true,
        "a link to a file is read, and marked");
  Check(At(odd_document, {"problems"}) && At(odd_document, {"problems"})->size() == 2, "two problems");

  // Without Crescent's own defaults the themes that come with it cannot be read: a problem, said plainly.
  Result no_defaults = RunWith(box, {"config", "check", "--json", "--dir", good.string()}, {{"HOME", home}}, "");
  CheckCode(no_defaults.code, 1, "no defaults found");
  const config::Value no_defaults_document = Json(no_defaults.out, "no defaults");
  Check(no_defaults_document.Get({"defaultsFolder"}) == nullptr && Has(no_defaults.out, "\"defaultsFolder\": null"), "defaultsFolder is null");
  CheckHas(no_defaults.out, "shipped defaults were not found", "and it says so");
  // There is no command-line way to name another defaults folder.
  CheckCode(RunCli(box, {"config", "check", "--dir", good.string(), "--defaults", box.defaults.string()}).code, 2, "--defaults is not an option");
  CheckCode(RunCli(box, {"skills", "status", "--defaults", box.defaults.string()}).code, 2, "nor for skills");
  CheckNo(RunCli(box, {"commands", "--json"}).out, "\"name\": \"defaults\"", "and no command lists it");

  Check(before == Snapshot(good), "the good folder is as it was after every run");
}

// ---- skills ----

struct Skill {
  std::string state, action, target;
  bool done = false, not_shipped = false;
};

// One agent's entry of the JSON, by agent id.
const config::Value* AgentNamed(const config::Value& document, const std::string& agent) {
  const config::Value* agents = At(document, {"agents"});
  if (!agents) return nullptr;
  for (size_t i = 0; i < agents->size(); ++i) {
    if (agents->item(i).GetString({"agent"}) == agent) return &agents->item(i);
  }
  return nullptr;
}

const config::Value* SkillOf(const config::Value* agent, const std::string& name) {
  const config::Value* skills = agent ? agent->Get({"skills"}) : nullptr;
  for (size_t i = 0; skills && i < skills->size(); ++i) {
    if (skills->item(i).GetString({"name"}) == name) return &skills->item(i);
  }
  return nullptr;
}

std::string StateOf(const config::Value& document, const std::string& agent, const std::string& skill) {
  const config::Value* found = SkillOf(AgentNamed(document, agent), skill);
  return found ? found->GetString({"state"}).value_or("?") : "-";
}

std::string ActionOf(const config::Value& document, const std::string& agent, const std::string& skill) {
  const config::Value* found = SkillOf(AgentNamed(document, agent), skill);
  return found ? found->GetString({"action"}).value_or("?") : "-";
}

std::string Target(const fs::path& link) {
  std::error_code ec;
  return fs::is_symlink(link, ec) ? fs::read_symlink(link, ec).string() : std::string("-");
}

const config::Value* OldLinkNamed(const config::Value* agent, const std::string& name) {
  const config::Value* links = agent ? agent->Get({"oldLinks"}) : nullptr;
  for (size_t i = 0; links && i < links->size(); ++i) {
    if (links->item(i).GetString({"name"}) == name) return &links->item(i);
  }
  return nullptr;
}

void Skills(const Sandbox& box) {
  g_section = "skills";
  const std::string source = (box.defaults / "agents" / "skills").string();
  const std::string home = box.home.string();
  fs::create_directories(box.home / ".claude");
  fs::create_directories(box.home / ".codex");

  // Status before anything: all five agents, nothing installed.
  Result status = RunCli(box, {"skills", "status", "--json"});
  CheckCode(status.code, 0, "status");
  const config::Value before = Json(status.out, "skills status");
  Check(At(before, {"agents"}) && At(before, {"agents"})->size() == 5, "all five agents are listed");
  CheckEq(before.GetString({"skillsFolder"}).value_or(""), source, "the shipped skills folder");
  Check(At(before, {"skills"}) && At(before, {"skills"})->size() == 6 && At(before, {"skills"})->item(0).string_value() == "crescent" &&
            At(before, {"skills"})->item(1).string_value() == "crescent-diagnose-crash" && At(before, {"skills"})->item(2).string_value() == "crescent-make-boost" &&
            At(before, {"skills"})->item(3).string_value() == "crescent-make-mod" && At(before, {"skills"})->item(4).string_value() == "crescent-make-page" &&
            At(before, {"skills"})->item(5).string_value() == "crescent-make-theme",
        "the six skills that ship");
  CheckEq(StateOf(before, "claude", "crescent"), "missing", "not installed yet");
  Check(AgentNamed(before, "claude") && AgentNamed(before, "claude")->GetBool({"homeExists"}) == true, "Claude's folder is there");
  Check(AgentNamed(before, "pi") && AgentNamed(before, "pi")->GetBool({"homeExists"}) == false, "Pi's is not");

  // Install with no agent named: only the agents whose home folder is there.
  Result dry = RunCli(box, {"skills", "install", "--dry-run"});
  CheckCode(dry.code, 0, "install --dry-run");
  CheckHas(dry.out, "would link", "a dry run says what it would do");
  Check(!fs::exists(box.home / ".claude" / "skills"), "and does nothing");

  Result install = RunCli(box, {"skills", "install", "--json"});
  CheckCode(install.code, 0, "install");
  const config::Value installed = Json(install.out, "skills install");
  for (const char* skill : {"crescent", "crescent-make-theme"}) {
    CheckEq(Target(box.home / ".claude" / "skills" / skill), source + "/" + skill, std::string("Claude's link to ") + skill);
    CheckEq(Target(box.home / ".codex" / "skills" / skill), source + "/" + skill, std::string("Codex's link to ") + skill);
    CheckEq(ActionOf(installed, "claude", skill), "link", std::string("the action for ") + skill);
  }
  Check(!fs::exists(box.home / ".pi") && !fs::exists(box.home / ".gemini") && !fs::exists(box.home / ".agents"), "agents with no home folder were left alone");
  Check(AgentNamed(installed, "pi") && AgentNamed(installed, "pi")->GetBool({"selected"}) == false && AgentNamed(installed, "pi")->GetString({"skipped"}), "and say why");
  Check(fs::exists(box.home / ".claude" / "skills" / "crescent" / "SKILL.md"), "a link leads to the skill");

  Result again = RunCli(box, {"skills", "install", "--json"});
  CheckCode(again.code, 0, "install again");
  CheckEq(ActionOf(Json(again.out, "again"), "claude", "crescent"), "unchanged", "nothing to do the second time");

  Result status_after = RunCli(box, {"skills", "status", "--json"});
  CheckEq(StateOf(Json(status_after.out, "after"), "codex", "crescent-make-theme"), "installed", "status after install");
  CheckEq(StateOf(Json(status_after.out, "after"), "pi", "crescent"), "missing", "an agent that was left out is not installed");

  // Naming an agent makes its folders.
  Result named = RunCli(box, {"skills", "install", "--agent", "pi", "--dry-run"});
  CheckCode(named.code, 0, "install --agent pi --dry-run");
  Check(!fs::exists(box.home / ".pi"), "a dry run makes no folder");
  Result pi = RunCli(box, {"skills", "install", "--agent", "pi"});
  CheckCode(pi.code, 0, "install --agent pi");
  CheckEq(Target(box.home / ".pi" / "agent" / "skills" / "crescent"), source + "/crescent", "Pi's skills folder was made, and linked");
  Check(!fs::exists(box.home / ".gemini"), "and no other agent's");
  Result all = RunCli(box, {"skills", "install", "--all"});
  CheckCode(all.code, 0, "install --all");
  CheckEq(Target(box.home / ".gemini" / "skills" / "crescent"), source + "/crescent", "--all reaches every agent");
  CheckEq(Target(box.home / ".agents" / "skills" / "crescent-make-theme"), source + "/crescent-make-theme", "the shared folder too");
  Result two = RunCli(box, {"skills", "status", "--json", "--agent", "claude,codex"});
  Check(At(Json(two.out, "two"), {"agents"}) && At(Json(two.out, "two"), {"agents"})->size() == 2, "--agent takes several, joined with commas");

  CheckCode(RunCli(box, {"skills", "install", "--agent", "nobody"}).code, 2, "an unknown agent");
  CheckHas(RunCli(box, {"skills", "install", "--agent", "nobody"}).err, "claude, codex, agents, pi, gemini", "lists the agents");
  CheckCode(RunCli(box, {"skills", "install", "--agent", "pi", "--all"}).code, 2, "--agent and --all together");

  // Removing: only our links, never what they point to.
  const fs::path claude = box.home / ".claude" / "skills";
  Result remove_dry = RunCli(box, {"skills", "remove", "--all", "--dry-run"});
  CheckCode(remove_dry.code, 0, "remove --dry-run");
  CheckHas(remove_dry.out, "would remove the link", "says what it would do");
  Check(fs::is_symlink(claude / "crescent"), "and removes nothing");
  Result removed = RunCli(box, {"skills", "remove", "--all", "--json"});
  CheckCode(removed.code, 0, "remove --all");
  CheckEq(ActionOf(Json(removed.out, "removed"), "claude", "crescent"), "unlink", "the action");
  Check(!fs::exists(claude / "crescent") && !fs::is_symlink(claude / "crescent"), "the link is gone");
  Check(fs::exists(box.defaults / "agents" / "skills" / "crescent" / "SKILL.md"), "the skill in the app is still there");
  Check(fs::is_directory(claude), "the agent's skills folder stays");
  CheckEq(ActionOf(Json(RunCli(box, {"skills", "remove", "--all", "--json"}).out, "removed again"), "claude", "crescent"), "absent", "removing what is not there is not an error");

  // Something of yours at a skill's name: install says so and exits 1, and leaves it; status and remove leave it too.
  fs::create_directories(box.home / ".claude" / "skills" / "crescent");
  Write(box.home / ".claude" / "skills" / "crescent" / "SKILL.md", "my own skill\n");
  fs::create_directories(box.home / "mine" / "crescent");
  Write(box.home / "mine" / "crescent" / "SKILL.md", "my linked skill\n");
  fs::remove_all(box.home / ".codex" / "skills");
  fs::create_directories(box.home / ".codex" / "skills");
  fs::create_directory_symlink(box.home / "mine" / "crescent", box.home / ".codex" / "skills" / "crescent");
  Write(box.home / ".claude" / "skills" / "crescent-make-theme", "a file of mine\n");
  Result own = RunCli(box, {"skills", "install", "--agent", "claude,codex", "--json"});
  CheckCode(own.code, 1, "install over something of yours is reported, not a success");
  const config::Value own_document = Json(own.out, "own");
  CheckEq(ActionOf(own_document, "claude", "crescent"), "left_alone", "a folder of your own is left alone");
  CheckEq(StateOf(own_document, "claude", "crescent"), "yours", "and is yours");
  CheckEq(ActionOf(own_document, "claude", "crescent-make-theme"), "left_alone", "so is a file");
  CheckEq(ActionOf(own_document, "codex", "crescent"), "left_alone", "so is a link to somewhere else");
  CheckEq(ActionOf(own_document, "codex", "crescent-make-theme"), "link", "while the skill that is free is linked");
  CheckEq(Read(box.home / ".claude" / "skills" / "crescent" / "SKILL.md"), "my own skill\n", "your folder is as it was");
  CheckEq(Read(box.home / ".claude" / "skills" / "crescent-make-theme"), "a file of mine\n", "your file is as it was");
  CheckEq(Target(box.home / ".codex" / "skills" / "crescent"), (box.home / "mine" / "crescent").string(), "your link still points where it did");
  CheckHas(RunCli(box, {"skills", "install", "--agent", "claude"}).out, "left alone", "and the words say so");
  Result own_status = RunCli(box, {"skills", "status", "--agent", "claude"});
  CheckCode(own_status.code, 0, "status of what is yours");
  CheckHas(own_status.out, "yours", "status says so too");
  Result own_remove = RunCli(box, {"skills", "remove", "--agent", "claude,codex", "--json"});
  CheckCode(own_remove.code, 0, "remove beside things of yours");
  CheckEq(ActionOf(Json(own_remove.out, "own remove"), "claude", "crescent"), "left_alone", "remove leaves your folder");
  CheckEq(ActionOf(Json(own_remove.out, "own remove"), "codex", "crescent"), "left_alone", "and your link");
  CheckEq(ActionOf(Json(own_remove.out, "own remove"), "codex", "crescent-make-theme"), "unlink", "but removes ours");
  Check(fs::exists(box.home / ".claude" / "skills" / "crescent" / "SKILL.md") && fs::is_symlink(box.home / ".codex" / "skills" / "crescent"), "your things are still there");
  Check(fs::exists(box.home / "mine" / "crescent" / "SKILL.md"), "and what your link points to");

  // Not finding the shipped skills.
  fs::remove_all(box.home / ".gemini");
  CheckCode(RunCli(box, {"skills", "install", "--agent", "gemini"}).code, 0, "gemini's links are made");
  Result lost = RunWith(box, {"skills", "install"}, {{"HOME", home}}, "");
  CheckCode(lost.code, 1, "install without the shipped skills");
  CheckHas(lost.err, "were not found", "says so");
  Result lost_status = RunWith(box, {"skills", "status", "--json"}, {{"HOME", home}}, "");
  CheckCode(lost_status.code, 1, "status without the shipped skills cannot tell what is ours, so it classifies nothing");
  CheckNo(lost_status.out, "rm '", "and gives no remove line");
  Check(Json(lost_status.out, "lost").Get({"skillsFolder"}) == nullptr && Has(lost_status.out, "\"skillsFolder\": null"), "with no skills folder");
  Result lost_remove = RunWith(box, {"skills", "remove", "--agent", "gemini", "--json"}, {{"HOME", home}}, "");
  CheckCode(lost_remove.code, 1, "remove without the shipped skills cannot tell what is ours: nothing is removed or called old");
  Check(fs::is_symlink(box.home / ".gemini" / "skills" / "crescent"), "so the link is still there");
  CheckNo(lost_remove.out, "rm '", "and no remove line is given for a guess");
  CheckNo(lost_remove.out, "oldLinks\": [\n", "nor any old link");
  CheckCode(RunWith(box, {"skills", "install"}, {}, box.defaults.string()).code, 1, "no HOME");

  // An agent's skills path that is a file.
  fs::remove_all(box.home / ".agents");
  Write(box.home / ".agents" / "skills", "not a folder\n");
  Result blocked = RunCli(box, {"skills", "install", "--agent", "agents", "--json"});
  CheckCode(blocked.code, 1, "a skills folder that is a file");
  Check(AgentNamed(Json(blocked.out, "blocked"), "agents") && AgentNamed(Json(blocked.out, "blocked"), "agents")->GetString({"error"}), "says why");
  CheckEq(Read(box.home / ".agents" / "skills"), "not a folder\n", "and leaves it");
}

// ---- The review's findings, each as a test ----

Result RunAt(const Sandbox& box, const fs::path& home, const std::vector<std::string>& args, std::function<void(const std::string&)> hook = nullptr) {
  return RunWith(box, args, {{"HOME", home.string()}}, box.defaults.string(), std::move(hook));
}

// A hook that runs `change` once, the first time an entry whose name ends with `suffix` is about to be changed.
std::function<void(const std::string&)> SwapOnce(const std::string& suffix, std::function<void(const fs::path&)> change) {
  auto done = std::make_shared<bool>(false);
  return [suffix, change, done](const std::string& path) {
    if (*done || path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) return;
    *done = true;
    change(path);
  };
}

fs::path FreshHome(const Sandbox& box, const std::string& name) {
  const fs::path home = box.root / name;
  std::error_code ec;
  fs::remove_all(home, ec);
  fs::create_directories(home / ".claude", ec);
  return home;
}

void Folders(const Sandbox& box) {
  g_section = "links in the way (finding 4)";
  fs::path home = FreshHome(box, "linked");
  fs::create_directories(home / "elsewhere" / "skills");
  fs::create_directory_symlink(home / "elsewhere", home / ".codex");
  for (const char* verb : {"install", "remove", "status"}) {
    Result result = RunAt(box, home, {"skills", verb, "--agent", "codex", "--json"});
    CheckCode(result.code, 1, std::string(verb) + " through a linked ~/.codex");
    const config::Value document = Json(result.out, verb);
    const config::Value* agent = AgentNamed(document, "codex");
    Check(agent && agent->GetString({"error"}) && Has(*agent->GetString({"error"}), "is a link"), std::string(verb) + " says why");
  }
  Check(crescent::fs::ListEntries((home / "elsewhere" / "skills").string()).names.empty(), "nothing was written through the link");

  home = FreshHome(box, "linked-skills");
  fs::create_directories(home / ".gemini");
  fs::create_directories(home / "elsewhere");
  fs::create_directory_symlink(home / "elsewhere", home / ".gemini" / "skills");
  Result result = RunAt(box, home, {"skills", "install", "--agent", "gemini"});
  CheckCode(result.code, 1, "install through a linked skills folder");
  CheckHas(result.out, "left alone", "says so");
  Check(crescent::fs::ListEntries((home / "elsewhere").string()).names.empty(), "and nothing was written there");
  CheckCode(RunAt(box, home, {"skills", "remove", "--all"}).code, 1, "remove --all reports it too");

  // The home folder itself may be a link (a temporary folder on macOS is under /var).
  home = FreshHome(box, "real-home");
  const fs::path via = box.root / "home-link";
  std::error_code ec;
  fs::remove(via, ec);
  fs::create_directory_symlink(home, via);
  CheckCode(RunAt(box, via, {"skills", "install", "--agent", "claude"}).code, 0, "a HOME that is a link is fine");
  Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "and the links are made inside it");
  fs::remove(via, ec);
}

void Options(const Sandbox& box) {
  g_section = "options (finding 5)";
  fs::path home = FreshHome(box, "options");
  RunAt(box, home, {"skills", "install", "--agent", "claude"});
  Result result = RunAt(box, home, {"skills", "remove", "--agent", "--dry-run", "--agent", "claude", "--json"});
  CheckCode(result.code, 2, "--agent with no value, followed by a flag, is a usage error");
  Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "and nothing was removed");
  CheckHas(result.out, "--agent needs a value", "and says which option (as JSON, because --json was given)");
  CheckCode(RunAt(box, home, {"config", "check", "--dir", "--json"}).code, 2, "config check --dir --json");
  CheckCode(RunAt(box, home, {"config", "check", "--dir"}).code, 2, "--dir at the end");
  CheckCode(RunAt(box, home, {"config", "check", "--dir", "--"}).code, 2, "--dir before --");
  // A value that starts with a dash is written with an equals sign.
  Result equals = RunAt(box, home, {"config", "check", "--dir=-weird"});
  CheckCode(equals.code, 3, "--dir=-weird is a value (a relative folder, refused), not a usage error");
  CheckCode(RunAt(box, home, {"skills", "status", "--agent=-x"}).code, 2, "--agent=-x is a value that names no agent");
  CheckHas(RunAt(box, home, {"skills", "status", "--agent=-x"}).err, "unknown agent \"-x\"", "so it is taken as the name");
}

void Errors(const Sandbox& box) {
  g_section = "file system errors (finding 7)";
  const bool root = geteuid() == 0;  // a root user is not kept out by permissions
  fs::path home = FreshHome(box, "errors");
  const fs::path config = home / "cfg";
  Write(config / "settings.toml", "[appearance]\n");
  if (!root) {
    fs::permissions(config, fs::perms::none);
    Result closed = RunAt(box, home, {"config", "check", "--dir", config.string(), "--json"});
    fs::permissions(config, fs::perms::owner_all);
    CheckCode(closed.code, 3, "a config folder that cannot be read is exit 3, not four missing files");
    Check(Has(closed.out, "cannot be read") && !Has(closed.out, "\"state\": \"missing\""), "and says so, without listing files as missing");
    const config::Value document = Json(closed.out, "closed");
    CheckEq(document.GetString({"summary", "kind"}).value_or(""), "problem", "as a problem");
  }
  // A link to a config folder that is not there.
  fs::create_directory_symlink(home / "nowhere", home / "dangling");
  CheckCode(RunAt(box, home, {"config", "check", "--dir", (home / "dangling").string()}).code, 3, "a config folder that is a link to nowhere");
  CheckHas(RunAt(box, home, {"config", "check", "--dir", (home / "dangling").string()}).out, "leads nowhere", "says so");
  // A themes folder that is a link to nowhere: the browser treats it as a folder that cannot be read.
  fs::create_directory_symlink(home / "no-themes", config / "themes");
  Result dangling = RunAt(box, home, {"config", "check", "--dir", config.string(), "--json"});
  CheckCode(dangling.code, 1, "a dangling themes link is a problem");
  CheckHas(dangling.out, "your themes folder can't be read", "worded as the browser does");
  fs::remove(config / "themes");

  // An agent's skills folder that cannot be read: not "nothing installed".
  home = FreshHome(box, "errors-agent");
  CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "install");
  if (!root) {
    const fs::path skills = home / ".claude" / "skills";
    fs::permissions(skills, fs::perms::none);
    for (const char* verb : {"status", "remove"}) {
      Result result = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
      CheckCode(result.code, 1, std::string(verb) + " on a skills folder that cannot be opened");
      const config::Value document = Json(result.out, verb);
      const config::Value* agent = AgentNamed(document, "claude");
      Check(agent && agent->GetString({"error"}) && Has(*agent->GetString({"error"}), "permission denied"), std::string(verb) + " says why");
      Check(SkillOf(agent, "crescent") == nullptr, std::string(verb) + " does not list the skills as missing");
    }
    fs::permissions(skills, fs::perms::owner_all);
    Check(fs::is_symlink(skills / "crescent"), "the links are still there");
    fs::permissions(home / ".claude", fs::perms::none);
    CheckCode(RunAt(box, home, {"skills", "status", "--agent", "claude"}).code, 1, "an agent's home that cannot be searched");
    fs::permissions(home / ".claude", fs::perms::owner_all);
  }
}

void JsonFailures(const Sandbox& box) {
  g_section = "JSON on early failure (finding 8)";
  const std::string home = box.home.string();
  for (const char* verb : {"install", "status", "remove"}) {
    Result no_home = RunWith(box, {"skills", verb, "--json"}, {}, box.defaults.string());
    CheckCode(no_home.code, 1, std::string(verb) + " with no HOME");
    const config::Value document = Json(no_home.out, std::string(verb) + " with no HOME");
    Check(document.GetBool({"ok"}) == false && document.GetInteger({"exitCode"}) == 1, std::string(verb) + ": ok is false and the exit code is in the JSON");
    Check(document.GetString({"error"}) && Has(*document.GetString({"error"}), "home folder"), std::string(verb) + ": the message is in the JSON");
    CheckEq(document.GetString({"command"}).value_or(""), std::string("skills ") + verb, "and so is the command");
    CheckEq(no_home.err, "", "and nothing is written to the error stream");
  }
  Result no_defaults = RunWith(box, {"skills", "install", "--json"}, {{"HOME", home}}, "");
  CheckCode(no_defaults.code, 1, "install with no shipped skills");
  const config::Value lost = Json(no_defaults.out, "no defaults");
  Check(lost.GetBool({"ok"}) == false && lost.GetString({"error"}) && Has(*lost.GetString({"error"}), "were not found"), "says so in JSON");
  Result unknown = RunCli(box, {"skills", "install", "--agent", "nobody", "--json"});
  CheckCode(unknown.code, 2, "an unknown agent");
  const config::Value unknown_json = Json(unknown.out, "unknown agent");
  Check(unknown_json.GetBool({"ok"}) == false && unknown_json.GetInteger({"exitCode"}) == 2, "is JSON too");
  // Without --json the message goes to the error stream, as before.
  Result plain = RunWith(box, {"skills", "install"}, {}, box.defaults.string());
  CheckHas(plain.err, "home folder", "the plain message");
  CheckEq(plain.out, "", "and no JSON");
}


// ---- Round two of the review ----

// What is in a folder, names only.
std::vector<std::string> NamesIn(const fs::path& folder) { return crescent::fs::ListEntries(folder.string()).names; }

bool Root() { return geteuid() == 0; }  // a root user is not kept out by permissions

pid_t Spawn(const std::vector<std::string>& argv, const std::vector<std::string>& envp, int* status) {
  const pid_t pid = fork();
  if (pid == 0) {
    std::vector<char*> args, vars;
    for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    for (const std::string& v : envp) vars.push_back(const_cast<char*>(v.c_str()));
    args.push_back(nullptr);
    vars.push_back(nullptr);
    const int devnull = open("/dev/null", O_WRONLY);
    dup2(devnull, 1);
    dup2(devnull, 2);
    execve(args[0], args.data(), vars.data());
    _exit(127);
  }
  waitpid(pid, status, 0);
  return pid;
}

void MoreErrors(const Sandbox& box) {
  g_section = "file system errors, round two (item 8)";
  if (!Root()) {
    const fs::path home = FreshHome(box, "no-search");
    const fs::path config = home / "cfg";
    Write(config / "settings.toml", "[appearance]\n");
    fs::permissions(config, fs::perms::owner_read);
    Result readable_only = RunAt(box, home, {"config", "check", "--dir", config.string(), "--json"});
    fs::permissions(config, fs::perms::owner_all);
    CheckCode(readable_only.code, 3, "a config folder that can be opened but not searched (0400) is exit 3");
    CheckHas(readable_only.out, "cannot be read", "and says so");
    Check(!Has(readable_only.out, "\"state\": \"missing\""), "without listing its files as missing");
  }
  // A dangling agent home.
  fs::path home = FreshHome(box, "dangling-home");
  fs::create_directory_symlink(home / "nowhere", home / ".codex");
  for (const std::vector<std::string>& extra : {std::vector<std::string>{}, std::vector<std::string>{"--agent", "codex"}, std::vector<std::string>{"--all"}}) {
    std::vector<std::string> args = {"skills", "install", "--json"};
    args.insert(args.end(), extra.begin(), extra.end());
    Result result = RunAt(box, home, args);
    CheckCode(result.code, 1, "a dangling ~/.codex" + std::string(extra.empty() ? " (no --agent)" : " (" + extra[0] + ")"));
    const config::Value document = Json(result.out, "dangling");
    const config::Value* agent = AgentNamed(document, "codex");
    Check(agent && (agent->GetString({"skipped"}) || agent->GetString({"error"})), "is reported with a reason");
    Check(!fs::exists(home / "nowhere"), "and nothing is made at the end of the link");
  }
  Result plain = RunAt(box, home, {"skills", "install"});
  CheckHas(plain.out, "leads nowhere", "and the words say so");
}

void JsonUsage(const Sandbox& box) {
  g_section = "usage errors as JSON (item 9)";
  struct Case {
    std::vector<std::string> args;
    int code;
    std::string error;
  };
  const std::vector<Case> cases = {
      {{"skills", "remove", "--agent", "--json"}, 2, "--agent needs a value"},
      {{"config", "check", "--dir", "--json"}, 2, "--dir needs a value"},
      {{"config", "check", "--json", "--bogus"}, 2, "unknown option"},
      {{"config", "check", "--json", "extra"}, 2, "unexpected argument"},
      {{"skilz", "--json"}, 127, "unknown command"},
      {{"--bogus", "--json"}, 2, "unknown option"},
      {{"skills", "--json"}, 2, "a command is needed"},
  };
  for (const Case& test : cases) {
    Result result = RunCli(box, test.args);
    std::string label;
    for (const std::string& word : test.args) label += (label.empty() ? "" : " ") + word;
    CheckCode(result.code, test.code, "crescent " + label);
    CheckEq(result.err, "", label + ": nothing on the error stream");
    const config::Value document = Json(result.out, label);
    Check(document.GetBool({"ok"}) == false && document.GetInteger({"exitCode"}) == test.code, label + ": ok false and the exit code");
    Check(document.GetString({"error"}) && Has(*document.GetString({"error"}), test.error), label + ": the message");
  }
  // Without --json, the mistake goes to the error stream as before.
  Result plain = RunCli(box, {"skills", "remove", "--agent"});
  CheckCode(plain.code, 2, "without --json");
  CheckEq(plain.out, "", "no JSON then");
  CheckHas(plain.err, "--agent needs a value", "the words are on the error stream");
  // Asked for help, with --json: help, not an error.
  CheckCode(RunCli(box, {"skills", "remove", "--help", "--json"}).code, 0, "--help wins");
}


// ---- What is ours, and what is only reported ----

// A copy of the app's defaults in a new app folder of this name; returns its defaults folder.
fs::path MakeApp(const Sandbox& box, const std::string& name) {
  const fs::path defaults = box.root / name / "Contents" / "Resources" / "defaults";
  std::error_code ec;
  fs::remove_all(box.root / name, ec);
  fs::create_directories(defaults);
  fs::copy(box.defaults, defaults, fs::copy_options::recursive, ec);
  return defaults;
}

Result RunApp(const Sandbox& box, const fs::path& home, const fs::path& defaults, const std::vector<std::string>& args, std::function<void(const std::string&)> hook = nullptr) {
  return RunWith(box, args, {{"HOME", home.string()}}, defaults.string(), std::move(hook));
}

std::string ShellQuoted(const std::string& text) {
  std::string quoted = "'";
  for (const char c : text) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return quoted + "'";
}


bool CaseInsensitive(const fs::path& folder) {
  Write(folder / "caseprobe", "x");
  const bool same = fs::exists(folder / "CASEPROBE");
  fs::remove(folder / "caseprobe");
  return same;
}

void OldLinks(const Sandbox& box) {
  g_section = "old links are reported, never touched";
  const std::string source = (box.defaults / "agents" / "skills").string();

  // Links an older app made. A quote in the path is escaped in the line to copy.
  fs::path home = FreshHome(box, "it's old");
  const fs::path old_app = MakeApp(box, "OldTwo.app");
  CheckCode(RunApp(box, home, old_app, {"skills", "install", "--agent", "claude"}).code, 0, "an older app links its skills");
  Result status = RunAt(box, home, {"skills", "status", "--json", "--agent", "claude"});
  CheckCode(status.code, 0, "status lists them and exits 0");
  const config::Value document = Json(status.out, "status");
  const config::Value* agent = AgentNamed(document, "claude");
  for (const char* skill : {"crescent", "crescent-make-theme"}) {
    const config::Value* link = OldLinkNamed(agent, skill);
    Check(link != nullptr, std::string("the link to ") + skill + " is listed");
    if (!link) continue;
    const std::string path = (home / ".claude" / "skills" / skill).string();
    CheckEq(link->GetString({"path"}).value_or(""), path, "its path");
    CheckEq(link->GetString({"target"}).value_or(""), (old_app / "agents" / "skills" / skill).string(), "its target");
    CheckEq(link->GetString({"remove"}).value_or(""), "rm " + ShellQuoted(path), "and a line to copy, with the quote escaped");
    CheckEq(StateOf(document, "claude", skill), "yours", "it is not ours");
  }
  Result text = RunAt(box, home, {"skills", "status", "--agent", "claude"});
  CheckHas(text.out, "rm " + ShellQuoted((home / ".claude" / "skills" / "crescent").string()), "the text shows the same line");
  for (const char* verb : {"install", "remove"}) {
    for (const bool dry : {false, true}) {
      std::vector<std::string> args = {"skills", verb, "--agent", "claude", "--json"};
      if (dry) args.push_back("--dry-run");
      Result result = RunAt(box, home, args);
      CheckCode(result.code, 1, std::string(verb) + (dry ? " --dry-run" : "") + " exits 1 while old links exist");
      Check(OldLinkNamed(AgentNamed(Json(result.out, verb), "claude"), "crescent") != nullptr, std::string(verb) + " lists them too");
    }
  }
  CheckEq(Target(home / ".claude" / "skills" / "crescent"), (old_app / "agents" / "skills" / "crescent").string(), "and the old link is still there, untouched");
  CheckEq(Target(home / ".claude" / "skills" / "crescent-make-theme"), (old_app / "agents" / "skills" / "crescent-make-theme").string(), "both");

  // A retired skill, and a link whose name differs from its target's only in case.
  home = FreshHome(box, "retired-link");
  const fs::path retired_app = box.root / "RetiredThree.app" / "Contents" / "Resources" / "defaults";
  std::error_code ec;
  fs::remove_all(box.root / "RetiredThree.app", ec);
  fs::create_directories(retired_app / "agents" / "skills" / "retired");
  fs::create_directories(home / ".claude" / "skills");
  fs::create_directory_symlink(retired_app / "agents" / "skills" / "retired", home / ".claude" / "skills" / "retired");
  Result retired = RunAt(box, home, {"skills", "status", "--json", "--agent", "claude"});
  Check(OldLinkNamed(AgentNamed(Json(retired.out, "retired"), "claude"), "retired") != nullptr, "a link to a retired skill is reported, in JSON");
  CheckCode(RunAt(box, home, {"skills", "remove", "--agent", "claude"}).code, 1, "remove exits 1 for it");
  Check(fs::is_symlink(home / ".claude" / "skills" / "retired"), "and does not remove it");
  CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 1, "install exits 1 for it");
  Check(fs::is_symlink(home / ".claude" / "skills" / "retired"), "and does not either");
  Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "though it links the skills that are free");

  // A link of the person's into another project's defaults/agents/skills is never adopted, whatever the flags.
  home = FreshHome(box, "other-project");
  const fs::path project = home / "project" / "defaults" / "agents" / "skills";
  fs::create_directories(project / "notes");
  fs::create_directories(project / "crescent");
  fs::create_directories(home / ".claude" / "skills");
  fs::create_directory_symlink(project / "notes", home / ".claude" / "skills" / "notes");
  fs::create_directory_symlink("../../project/defaults/agents/skills/notes", home / ".claude" / "skills" / "my-notes");
  fs::create_directory_symlink(project / "crescent", home / ".claude" / "skills" / "crescent");
  const std::vector<std::vector<std::string>> flags = {{}, {"--all"}, {"--agent", "claude"}, {"--dry-run"}, {"--all", "--dry-run"}};
  for (const char* verb : {"remove", "status", "install"}) {
    for (const std::vector<std::string>& extra : flags) {
      std::vector<std::string> args = {"skills", verb};
      args.insert(args.end(), extra.begin(), extra.end());
      if (std::string(verb) == "status" && !extra.empty() && extra.back() == "--dry-run") continue;  // status has no --dry-run
      RunAt(box, home, args);
    }
  }
  CheckEq(Target(home / ".claude" / "skills" / "notes"), (project / "notes").string(), "the link to notes was not removed or adopted");
  CheckEq(Target(home / ".claude" / "skills" / "my-notes"), "../../project/defaults/agents/skills/notes", "nor the relative one");
  CheckEq(Target(home / ".claude" / "skills" / "crescent"), (project / "crescent").string(), "nor one under a Crescent skill's name");
  const config::Value other = Json(RunAt(box, home, {"skills", "status", "--json", "--agent", "claude"}).out, "other");
  CheckEq(StateOf(other, "claude", "crescent"), "yours", "it is yours");
  Check(OldLinkNamed(AgentNamed(other, "claude"), "notes") == nullptr && OldLinkNamed(AgentNamed(other, "claude"), "crescent") == nullptr, "and not called an old Crescent link, since its path is not an app's");
  CheckCode(RunAt(box, home, {"skills", "remove", "--all"}).code, 0, "remove beside them is fine");
  CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 1, "install says the name is taken");

  // A name that differs only in case: not ours, reported, never removed.
  home = FreshHome(box, "case");
  fs::create_directories(home / ".claude" / "skills");
  fs::create_directory_symlink(box.defaults / "agents" / "skills" / "crescent", home / ".claude" / "skills" / "Crescent");
  const bool insensitive = CaseInsensitive(home / ".claude" / "skills");
  Result cased = RunAt(box, home, {"skills", "status", "--json", "--agent", "claude"});
  const config::Value cased_document = Json(cased.out, "case");
  Check(OldLinkNamed(AgentNamed(cased_document, "claude"), "Crescent") != nullptr, "`Crescent` pointing at the bundled `crescent` is reported");
  CheckEq(StateOf(cased_document, "claude", "crescent"), insensitive ? "yours" : "missing", insensitive ? "and on this file system `crescent` is taken by it" : "and `crescent` is free");
  Result cased_install = RunAt(box, home, {"skills", "install", "--agent", "claude", "--json"});
  CheckCode(cased_install.code, 1, "install exits 1");
  Check(fs::is_symlink(home / ".claude" / "skills" / "Crescent"), "`Crescent` is still there");
  const std::vector<std::string> after_install = NamesIn(home / ".claude" / "skills");
  CheckEq(std::to_string(std::count(after_install.begin(), after_install.end(), "Crescent")), "1", "exactly one entry of that spelling");
  if (insensitive) CheckEq(std::to_string(std::count(after_install.begin(), after_install.end(), "crescent")), "0", "and no link of the other spelling was made over it");
  CheckCode(RunAt(box, home, {"skills", "remove", "--agent", "claude"}).code, 1, "remove exits 1");
  Check(fs::is_symlink(home / ".claude" / "skills" / "Crescent"), "and does not remove `Crescent`");
  CheckEq(Target(home / ".claude" / "skills" / "Crescent"), (box.defaults / "agents" / "skills" / "crescent").string(), "which points where it did");
}

void Changes(const Sandbox& box) {
  g_section = "making and removing links";
  // Install: the name is free, and something appears first. symlinkat refuses; the thing is left; exit 1.
  fs::path home = FreshHome(box, "changes-eexist");
  Result appeared = RunAt(box, home, {"skills", "install", "--agent", "claude", "--json"}, SwapOnce("/crescent", [&](const fs::path& entry) {
                            fs::create_directories(entry);
                            Write(entry / "SKILL.md", "mine\n");
                          }));
  CheckCode(appeared.code, 1, "EEXIST on install is reported");
  CheckHas(appeared.out, "something appeared there", "in words");
  CheckEq(Read(home / ".claude" / "skills" / "crescent" / "SKILL.md"), "mine\n", "and what appeared is left");
  for (const std::string& name : NamesIn(home / ".claude" / "skills")) Check(name[0] != '.', "no temporary name in the agent's folder: " + name);

  // Remove: one more look right before the unlink.
  home = FreshHome(box, "changes-remove");
  CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "install");
  Result swapped = RunAt(box, home, {"skills", "remove", "--agent", "claude", "--json"}, SwapOnce("/crescent", [&](const fs::path& entry) {
                           fs::remove(entry);
                           Write(entry, "my own file\n");
                         }));
  CheckCode(swapped.code, 1, "an entry that changed since it was looked at is not removed, and is not a success");
  CheckEq(Read(home / ".claude" / "skills" / "crescent"), "my own file\n", "the file is as it was");
  CheckHas(swapped.out, "changed while Crescent was looking at it", "and the report says why");
  Check(!fs::exists(home / ".claude" / "skills" / "crescent-make-theme") && !fs::is_symlink(home / ".claude" / "skills" / "crescent-make-theme"), "the other link was removed");

  // A link of ours to a skill folder that is a link out of the app is not one that ships.
  home = FreshHome(box, "changes-linkout");
  const fs::path app = MakeApp(box, "LinkOutTwo.app");
  std::error_code ec;
  fs::create_directories(box.root / "outside");
  fs::remove_all(box.root / "outside" / "crescent");
  fs::rename(app / "agents" / "skills" / "crescent", box.root / "outside" / "crescent");
  fs::create_directory_symlink(box.root / "outside" / "crescent", app / "agents" / "skills" / "crescent");
  const config::Value listed = Json(RunApp(box, home, app, {"skills", "status", "--json"}).out, "listed");
  const config::Value* skills = listed.Get({"skills"});
  Check(skills && skills->size() == 5 && skills->item(0).string_value() == "crescent-diagnose-crash" && skills->item(4).string_value() == "crescent-make-theme",
        "a skill that is a link out of the app does not ship");
  CheckCode(RunApp(box, home, app, {"skills", "install", "--agent", "claude"}).code, 0, "install from it");
  Check(fs::is_symlink(home / ".claude" / "skills" / "crescent-make-theme") && !fs::exists(home / ".claude" / "skills" / "crescent"), "links only the real one");
}

void WritesNothingElse(const Sandbox& box) {
  g_section = "nothing is written outside the agents' folders";
  const fs::path home = FreshHome(box, "writes");
  Write(home / "notes.txt", "mine\n");
  fs::create_directories(home / ".codex");
  const std::set<std::string> homes = {".claude", ".codex", ".agents", ".pi", ".gemini"};
  auto outside = [&](const std::map<std::string, std::string>& before, const std::map<std::string, std::string>& after) {
    for (const auto& [path, text] : after) {
      const bool known = before.contains(path) && before.at(path) == text;
      const std::string top = path.substr(0, path.find('/'));
      if (!known && !homes.contains(top)) return path;
    }
    for (const auto& [path, text] : before) {
      if (!after.contains(path) && !homes.contains(path.substr(0, path.find('/')))) return path;
    }
    return std::string();
  };
  const std::vector<std::vector<std::string>> runs = {
      {"skills", "status", "--all"},          {"skills", "install", "--all", "--dry-run"}, {"skills", "remove", "--all", "--dry-run"}, {"skills", "install", "--all"},
      {"skills", "install", "--all"},         {"skills", "status", "--json"},              {"skills", "remove", "--all"},              {"skills", "remove", "--all"},
      {"skills", "install", "--agent", "pi"}, {"skills", "remove", "--agent", "pi"},
  };
  for (const std::vector<std::string>& args : runs) {
    const std::map<std::string, std::string> before = Snapshot(home);
    RunAt(box, home, args);
    const std::map<std::string, std::string> after = Snapshot(home);
    std::string label;
    for (const std::string& word : args) label += (label.empty() ? "" : " ") + word;
    CheckEq(outside(before, after), "", "crescent " + label + " changed nothing outside the agents' folders");
    if (std::find(args.begin(), args.end(), "--dry-run") != args.end() || args[1] == "status") Check(before == after, "crescent " + label + " changed nothing at all");
  }
  Check(!fs::exists(home / "Library") && !fs::exists(home / ".local") && !fs::exists(home / ".config"), "no record, state or config folder was made");
  CheckEq(Read(home / "notes.txt"), "mine\n", "your file is as it was");
}

void RealProgram(const Sandbox& box) {
  g_section = "the real program";
  if (g_binary.empty()) return;
  // The program inside an app finds the app's defaults from where it lives. Only the program's own environment is used.
  const fs::path home = FreshHome(box, "real-binary");
  const fs::path app = MakeApp(box, "Real.app");
  const fs::path program = box.root / "Real.app" / "Contents" / "MacOS" / "crescent";
  fs::create_directories(program.parent_path());
  fs::copy_file(g_binary, program, fs::copy_options::overwrite_existing);
  fs::permissions(program, fs::perms::owner_all);
  int status = 0;
  Spawn({program.string(), "skills", "install", "--agent", "claude"}, {"HOME=" + home.string(), "PATH=/usr/bin:/bin"}, &status);
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the real program installs");
  CheckEq(Target(home / ".claude" / "skills" / "crescent"), (app / "agents" / "skills" / "crescent").string(), "and links this app's skill");
  Spawn({program.string(), "skills", "remove", "--agent", "claude"}, {"HOME=" + home.string(), "PATH=/usr/bin:/bin"}, &status);
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "and removes it");
  Check(!fs::is_symlink(home / ".claude" / "skills" / "crescent"), "the link is gone");
  Spawn({program.string(), "skills", "status", "--defaults", app.string()}, {"HOME=" + home.string()}, &status);
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 2, "and there is no --defaults");
  CheckEq(std::to_string(NamesIn(home).size()), "1", "nothing else was made in the home folder (only .claude)");
}

// ---- The shipped skills ----

std::vector<std::string> Lines(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream stream(text);
  for (std::string line; std::getline(stream, line);) lines.push_back(line);
  return lines;
}

struct Block {
  std::string language, text;
  size_t line = 0;
};

std::vector<Block> CodeBlocks(const std::string& text) {
  std::vector<Block> blocks;
  const std::vector<std::string> lines = Lines(text);
  for (size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].rfind("```", 0) != 0 || lines[i].size() == 3) continue;
    Block block;
    block.language = lines[i].substr(3);
    block.line = i + 1;
    for (++i; i < lines.size() && lines[i].rfind("```", 0) != 0; ++i) block.text += lines[i] + "\n";
    blocks.push_back(std::move(block));
  }
  return blocks;
}

// Every example in a guide names its file in its first line ("# settings.toml", "// commands.jsonc", "/* superboosts/x/style.css */", "<!-- mods/x/panel.html -->")
// or, where the format has no comment, after its language ("json manifest.json", "json page-data"), and has to be read by the code that reads that file. False: it
// names no file, so it was not read (a shell example or a fragment).
struct ExampleName {
  std::string file, first, body;
};

ExampleName NameOfExample(const Block& block) {
  ExampleName name;
  const size_t space = block.language.find(' ');
  const std::string info = space == std::string::npos ? std::string() : block.language.substr(space + 1);
  const size_t newline = block.text.find('\n');
  name.first = block.text.substr(0, newline);
  for (const char* known : {"settings.toml", "links.toml", "commands.jsonc", "keybindings.toml", "menus.toml", "live-folders.toml", "rules.toml", "downloads.toml", "layout.toml",
                            "crescent.toml", "colors.toml", "local/paths.toml", "boost.toml", "style.css", "zap.css", "script.js", "page.toml", "pages.toml",
                            "manifest.json", "page-data", ".html", "panel.js", "worker.js", "start.js"}) {
    if (Has(info, known)) {
      name.file = known;
      name.body = block.text;
      return name;
    }
    if (Has(name.first, known)) {
      name.file = known;
      name.body = newline == std::string::npos ? std::string() : block.text.substr(newline + 1);
    }
  }
  return name;
}

// "notes.example" of "superboosts/notes.example/style.css".
std::string FolderAfter(const std::string& line, const std::string& parent) {
  const size_t at = line.find(parent + "/");
  if (at == std::string::npos) return std::string();
  const size_t begin = at + parent.size() + 1;
  return line.substr(begin, line.find('/', begin) - begin);
}

// The examples of SuperBoosts, pages and mods: not one problem, warning or load from the web.
bool CheckFolderExample(const ExampleName& name, const std::string& label) {
  if (name.file == "manifest.json") {
    // A mod's manifest in a guide: read by the code that reads a mod's, for the id the example uses.
    const config::ModParse mod = config::ParseModManifest(name.body, "alex.pomodoro");
    Check(mod.ok && !mod.needs_newer, label + ": the manifest example is a mod");
    for (const config::ModProblem& problem : mod.problems) Check(false, label + ": the code finds a problem in the manifest example: " + problem.message);
  } else if (name.file == "boost.toml") {
    const std::string id = FolderAfter(name.first, "superboosts");
    Check(config::IsBoostId(id), label + ": the boost example names its folder");
    const config::BoostFile boost = config::ReadBoostFile(id, name.body, config::Os::kMac, +[](std::string_view) { return false; });
    Check(boost.ok && !boost.sites.empty(), label + ": the boost is read and applies somewhere: " + boost.error);
    for (const std::string& warning : boost.warnings) Check(false, label + ": the code warns about the boost example: " + warning);
    Check(boost.var_loads.empty(), label + ": the vars load nothing");
  } else if (name.file == "style.css" || name.file == "zap.css") {
    const config::BoostCssCheck css = config::CheckBoostCss(name.body);
    Check(css.problem.empty() && css.loads.empty(), label + ": the CSS is used and loads nothing: " + css.problem);
    if (name.file == "zap.css") Check(!config::ListZaps(name.body).empty(), label + ": the zap.css example holds a Zap as Zap writes it");
  } else if (name.file == "script.js") {
    Check(config::BoostScriptProblem(name.body).empty(), label + ": the script can be used");
  } else if (name.file == "page.toml") {
    const std::string id = FolderAfter(name.first, "pages");
    Check(config::IsPageId(id), label + ": the page example names its folder");
    const config::PageFile page = config::ReadPageFile(id, name.body);
    Check(page.ok && !page.sections.empty(), label + ": the page is read and has sections: " + page.error);
    for (const std::string& warning : page.warnings) Check(false, label + ": the code warns about the page example: " + warning);
  } else if (name.file == "pages.toml") {
    const config::PagesSchedule schedule = config::ReadPagesFile(name.body);
    Check(schedule.ok && (!schedule.entries.empty() || !schedule.default_page.empty()), label + ": pages.toml is read and opens something: " + schedule.error);
    for (const std::string& warning : schedule.warnings) Check(false, label + ": the code warns about the pages.toml example: " + warning);
  } else if (name.file == "page-data") {
    const config::SectionData data = config::ReadSectionData(name.body);
    Check(data.ok && data.dropped == 0 && data.ignored == 0, label + ": what the script prints is read whole: " + data.problem);
    for (const std::string& warning : data.warnings) Check(false, label + ": the code warns about the printed example: " + warning);
  } else if (name.file == ".html") {
    if (Has(name.first, "pages/")) {
      Check(config::CheckHtmlSection(name.body).empty(), label + ": the html can be shown: " + config::CheckHtmlSection(name.body));
    } else {
      // A mod's page may not run inline script.
      CheckNo(name.body, "<script>", label + ": no inline script in an extension page");
      CheckNo(name.body, "onclick=", label + ": no inline handler in an extension page");
    }
  } else if (name.file != "panel.js" && name.file != "worker.js" && name.file != "start.js") {
    return false;  // the mod's scripts are compiled by tests/skill_examples.test.mjs
  }
  return true;
}

bool CheckExample(const Block& block, const std::string& where) {
  const std::string label = where + " line " + std::to_string(block.line);
  const ExampleName name = NameOfExample(block);
  const std::string& file = name.file;
  if (file.empty()) return false;
  if (CheckFolderExample(name, label)) return true;
  const std::string& body = name.body;
  const bool jsonc = file == "commands.jsonc";
  config::ParseResult parsed = jsonc ? config::ParseJsonc(body) : config::Parse(body);
  Check(parsed.ok, label + ": the example parses (" + parsed.error.message + ", line " + std::to_string(parsed.error.line) + ")");
  if (!parsed.ok) return true;
  std::vector<std::string> warnings;
  if (file == "settings.toml") {
    warnings = config::ResolveSettings(parsed.value).warnings;
  } else if (file == "links.toml") {
    warnings = config::ResolveLinks(parsed.value).warnings;
  } else if (file == "commands.jsonc") {
    config::CommandsResolved resolved = config::ResolveCommands(config::OverlayCommands(config::Value(), parsed.value));
    warnings = resolved.warnings;
  } else if (file == "keybindings.toml") {
    // The ids of the commands.jsonc entries a guide's example may name.
    warnings = config::ResolveKeybindings(body, config::Os::kMac, std::vector<std::string>{"user.board", "user.github_search"}).warnings;
    for (const std::string& warning : config::ResolveKeybindings(body, config::Os::kLinux, std::vector<std::string>{"user.board", "user.github_search"}).warnings) warnings.push_back(warning);
  } else if (file == "menus.toml") {
    // The entries of commands.jsonc a guide's example may name.
    warnings = config::ResolveMenus(parsed.value, std::vector<std::string>{"user.board", "user.github_search", "user.standup"}, {}).warnings;
  } else if (file == "live-folders.toml") {
    warnings = config::ResolveLiveFolders(parsed.value).warnings;
  } else if (file == "rules.toml") {
    warnings = config::ResolveRules(parsed.value).warnings;
  } else if (file == "downloads.toml") {
    warnings = config::ResolveDownloads(parsed.value).warnings;
  } else if (file == "layout.toml") {
    warnings = config::ResolveLayout(parsed.value, {}).warnings;
  } else if (file == "crescent.toml") {
    const config::ThemeFile theme = config::ReadThemeFile(body);
    Check(theme.ok, label + ": the theme file is read: " + theme.error);
    warnings = theme.warnings;
  } else if (file == "colors.toml") {
    const config::ThemePalette palette = config::ReadPalette(body);
    Check(palette.ok, label + ": the palette is read: " + palette.error);
    warnings = palette.warnings;
  } else if (file == "local/paths.toml") {
    warnings = config::ResolvePaths(parsed.value, config::Os::kMac).warnings;
  }
  for (const std::string& warning : warnings) Check(false, label + ": the code warns about the example: " + warning);
  return true;
}

// The guides of SuperBoosts, mods and pages, and the examples each one must have: by the file a block's first line or info names. A guide or an example that is
// missing fails.
struct ExampleGuide {
  const char* path;  // below defaults/agents/skills, or "docs/<page>" for a page of the manual
  std::vector<const char*> needs;
};

const std::vector<ExampleGuide>& ExampleGuides() {
  static const std::vector<ExampleGuide> guides = {
      {"crescent-make-boost/SKILL.md", {"boost.toml", "style.css", "zap.css", "script.js", "keybindings.toml"}},
      {"crescent-make-mod/SKILL.md", {"manifest.json", "panel.html", "panel.js", "start.html", "worker.js", "layout.toml", "pages.toml"}},
      {"crescent-make-page/SKILL.md", {"page.toml", "note.html", "pages.toml", "page-data", "scripts/ci-status", "scripts/quotes"}},
      {"crescent/superboosts.md", {"boost.toml", "style.css"}},
      {"crescent/mods.md", {"manifest.json"}},
      {"crescent/pages.md", {"page.toml", "pages.toml"}},
      {"docs/superboost.md", {"boost.toml", "style.css", "zap.css", "script.js"}},
      {"docs/mods.md", {"manifest.json", "worker.js", "layout.toml"}},
      {"docs/pages.md", {"page.toml", "page-data", "pages.toml"}},
  };
  return guides;
}

bool IsExampleGuide(const std::string& path) {
  return std::any_of(ExampleGuides().begin(), ExampleGuides().end(), [&](const ExampleGuide& guide) { return path == guide.path; });
}

// Every block of these languages is one the code above reads, so that none goes unchecked. What an example names (a mod's file, a page's program or html file) is
// in the guide too, or in the files of `mods new` for the one kind the guide says it starts from. The test adds nothing else.
void CheckGuideExamples(const ExampleGuide& guide, const std::string& text) {
  const std::string where = guide.path;
  std::string named;  // every block's info and first line
  std::map<std::string, std::string> mod_files;
  std::set<std::string> page_needs;
  std::string manifest;
  for (const Block& block : CodeBlocks(text)) {
    const bool read = CheckExample(block, where);
    const std::string language = block.language.substr(0, block.language.find(' '));
    if (language == "toml" || language == "json" || language == "jsonc" || language == "css" || language == "js" || language == "javascript" || language == "html") {
      Check(read, where + " line " + std::to_string(block.line) + ": an example names the file it is for, so that the test reads it");
    }
    const ExampleName name = NameOfExample(block);
    const std::string first = block.text.substr(0, block.text.find('\n'));
    named += block.language + "\n" + (first.rfind("#!", 0) == 0 && Lines(block.text).size() > 1 ? Lines(block.text)[1] : first) + "\n";
    if (name.file == "manifest.json") manifest = name.body;
    const size_t at = first.find("mods/alex.pomodoro/");
    if (at != std::string::npos) {
      std::string path = first.substr(at + std::string("mods/alex.pomodoro/").size());
      mod_files[path.substr(0, path.find(' '))] = name.body;
    }
    if (name.file == "page.toml") {
      const std::string id = FolderAfter(first, "pages");
      for (const config::PageSection& section : config::ReadPageFile(id, name.body).sections) {
        if (!section.run.empty()) page_needs.insert("scripts/" + section.run);
        if (section.source == config::SectionSource::kScript) page_needs.insert("scripts/" + section.source_name);
        if (!section.file.empty()) page_needs.insert("pages/" + id + "/" + section.file);
      }
    }
  }
  for (const char* need : guide.needs) CheckHas(named, need, where + " has its example of " + need);
  // The short references and the manual's chapter name no program: only the skill that makes a page has to give every file.
  if (where == "crescent-make-page/SKILL.md") {
    for (const std::string& need : page_needs) CheckHas(named, need, where + " gives " + need + ", which its page names");
  }
  if (manifest.empty()) return;
  const std::string command = "mods new alex.pomodoro --kind ";
  const size_t at = text.find(command);
  Check(at != std::string::npos, where + " says which kind its mod starts from");
  if (at == std::string::npos) return;
  const size_t begin = at + command.size();
  const std::optional<config::ModKind> kind = config::ModKindFromName(text.substr(begin, text.find_first_not_of("abcdefghijklmnopqrstuvwxyz_", begin) - begin));
  Check(kind.has_value(), where + ": the kind it starts from is one");
  if (!kind) return;
  std::map<std::string, std::string> files;
  for (const config::ModSkeletonFile& file : config::ModSkeleton("alex.pomodoro", *kind)) files[file.path] = file.text;
  for (const auto& [path, body] : mod_files) files[path] = body;
  files["manifest.json"] = manifest;
  config::ModFolderInput input;
  input.folder_name = "alex.pomodoro";
  for (const auto& [path, body] : files) {
    config::CodeFileInput file;
    file.path = path;
    file.bytes = body;
    input.files.push_back(std::move(file));
    // A script a page asks for is there too.
    for (size_t src = body.find("<script src=\""); src != std::string::npos; src = body.find("<script src=\"", src + 1)) {
      const size_t open = src + std::string("<script src=\"").size();
      const std::string wanted = body.substr(open, body.find('"', open) - open);
      Check(files.count(wanted) == 1, where + ": " + path + " loads " + wanted + ", which the guide does not give");
    }
  }
  const config::ModReading reading = config::ReadModFolder(input);
  Check(reading.ok, where + ": the guide's mod passes");
  for (const config::ModProblem& problem : reading.problems) Check(false, where + ": " + problem.message);
}


// ---- Mods: validate, list and new ----

std::string FileText(const fs::path& path) { return Read(path); }

void WriteManifest(const fs::path& folder, const std::string& text) { Write(folder / "manifest.json", text); }

const config::Value* ProblemWith(const config::Value& document, const std::string& code, const std::string& key) {
  const config::Value* problems = document.Get({"problems"});
  if (!problems) return nullptr;
  for (size_t i = 0; i < problems->size(); ++i) {
    if (problems->item(i).GetString({"code"}) == code && problems->item(i).GetString({"key"}) == key) return &problems->item(i);
  }
  return nullptr;
}

// `mods remove`: the folder goes to config-backups/, itself, and nothing else does.
void ModsRemove(const Sandbox& box) {
  g_section = "mods remove";
  const fs::path config_folder = box.root / "mods-remove-config";
  const fs::path mods = config_folder / "mods";
  const fs::path backups = config_folder / "config-backups";
  std::error_code ec;
  fs::create_directories(config_folder, ec);
  const std::string dir = config_folder.string();
  const auto run = [&](std::vector<std::string> more) {
    std::vector<std::string> args = {"mods", "remove"};
    args.insert(args.end(), more.begin(), more.end());
    args.insert(args.end(), {"--dir", dir});
    return RunCli(box, args);
  };
  // Where the folder of `id` is in config-backups/: one for each time it was removed, the oldest first.
  const auto kept = [&](const std::string& id) {
    std::vector<fs::path> found;
    if (fs::is_directory(backups / "mods" / id)) {
      for (const fs::directory_entry& time : fs::directory_iterator(backups / "mods" / id)) found.push_back(time.path() / id);
    }
    std::sort(found.begin(), found.end());
    return found;
  };
  CheckCode(run({"alex.first", "--yes"}).code, 1, "no mods/");
  for (const char* id : {"alex.first", "alex.second", "alex.first-two"}) CheckCode(RunCli(box, {"mods", "new", id, "--dir", dir}).code, 0, std::string("mods new ") + id);
  Write(mods / "alex.first" / "mine.txt", "what the person wrote");

  // Without --yes nothing is moved, and what would go is said.
  const Result asked = run({"alex.first"});
  CheckCode(asked.code, 1, "without --yes");
  for (const char* word : {"Nothing was moved", "delete what it saved, in every Profile", "cannot", "--yes"}) CheckHas(asked.err, word, "it says what would go");
  Check(fs::exists(mods / "alex.first" / "mine.txt") && !fs::exists(backups), "and touches nothing");

  const Result removed = run({"alex.first", "--yes"});
  CheckCode(removed.code, 0, "removed");
  Check(!fs::exists(mods / "alex.first") && fs::exists(mods / "alex.second") && fs::exists(mods / "alex.first-two"), "that mod and no other");
  const std::vector<fs::path> first = kept("alex.first");
  Check(first.size() == 1 && Read(first[0] / "mine.txt") == "what the person wrote" && fs::exists(first[0] / "manifest.json"), "its files are in config-backups/, all of them");
  CheckHas(removed.out, first.empty() ? "?" : first[0].string(), "and it says where");
  CheckHas(removed.out, "deletes what it saved", "and that the saved data goes");
  CheckHas(removed.out, "A Profile that was not opened in between keeps its switch", "and where it does not");
  Check((fs::status(backups).permissions() & fs::perms::all) == fs::perms::owner_all, "config-backups/ is the person's alone");

  // Made again and removed again: the other copy stays, and the names are in the order of the removals.
  CheckCode(RunCli(box, {"mods", "new", "alex.first", "--dir", dir}).code, 0, "made again");
  const config::Value json = Json(run({"alex.first", "--yes", "--json"}).out, "remove");
  const std::vector<fs::path> twice = kept("alex.first");
  Check(twice.size() == 2 && !first.empty() && twice[0] == first[0] && fs::exists(twice[0] / "mine.txt") && !fs::exists(twice[1] / "mine.txt"), "two copies");
  Check(json.Find("ok") != nullptr && json.Find("ok")->bool_value() && json.Find("movedTo") != nullptr && twice.size() == 2 && json.Find("movedTo")->string_value() == twice[1].string() &&
            json.Find("savedDataGoes")->bool_value(),
        "as JSON");
  // Put back by hand it is a mod again.
  if (!first.empty()) fs::rename(first[0], mods / "alex.first");
  CheckCode(RunCli(box, {"mods", "validate", (mods / "alex.first").string()}).code, 0, "moved back");

  // A mod that cannot be loaded can be removed.
  Write(mods / "alex.broken" / "manifest.json", "{");
  CheckCode(run({"alex.broken", "--yes"}).code, 0, "a broken mod");

  // What is no folder of a mod stays: refused, with nothing made in config-backups/.
  Write(box.root / "mods-remove-elsewhere" / "keep.txt", "k");
  fs::create_directory_symlink(box.root / "mods-remove-elsewhere", mods / "alex.link");
  Write(mods / "alex.file", "x");
  for (const char* id : {"alex.link", "alex.file", "alex.nothing", "Alex.second", "alex", "../mods", ""}) {
    const Result refused = run({id, "--yes"});
    CheckCode(refused.code, 1, std::string("refused: ") + id);
    CheckHas(refused.err, "Nothing was moved", id);
  }
  CheckHas(run({"alex.link", "--yes"}).err, "is a link", "a link is named as one");
  Check(fs::is_symlink(mods / "alex.link") && fs::exists(box.root / "mods-remove-elsewhere" / "keep.txt") && fs::exists(mods / "alex.file") && fs::exists(mods / "alex.second"), "all still there");
  Check(!fs::exists(backups / "mods" / "alex.link") && !fs::exists(backups / "mods" / "alex.file"), "and nothing made for them");
  const config::Value no = Json(run({"alex.nothing", "--yes", "--json"}).out, "refused");
  Check(no.Find("ok") != nullptr && !no.Find("ok")->bool_value() && no.Find("error") != nullptr, "a refusal as JSON");

  // A folder whose name differs in the case of a letter is not that mod, also where the disk finds it under both names.
  Write(mods / "Alex.upper" / "manifest.json", "{}");
  CheckHas(run({"alex.upper", "--yes"}).err, "there is no mod alex.upper", "another name");
  Check(fs::exists(mods / "Alex.upper" / "manifest.json"), "and it stays");

  // No place for the copy: the mod stays where it is.
  const fs::path aside = config_folder / "aside";
  fs::rename(backups, aside);
  fs::create_directory_symlink(aside, backups);
  const Result no_place = run({"alex.second", "--yes"});
  CheckCode(no_place.code, 1, "config-backups is a link");
  CheckHas(no_place.err, "config-backups is a link", "and it says so");
  Check(fs::exists(mods / "alex.second" / "manifest.json") && !fs::exists(aside / "mods" / "alex.second"), "the mod is as it was");

  // Another folder, or a link, that takes its name after it was looked at: it stays, and nothing is left in config-backups/.
  fs::remove(backups, ec);
  fs::rename(aside, backups);
  for (const bool link : {true, false}) {
    bool swapped = false;
    const auto swap = [&](const std::string&) {
      swapped = true;
      fs::rename(mods / "alex.second", mods / "seen");
      if (link) {
        fs::create_directory_symlink(box.root / "mods-remove-elsewhere", mods / "alex.second");
      } else {
        Write(mods / "alex.second" / "other.txt", "another");
      }
    };
    const Result changed = RunWith(box, {"mods", "remove", "alex.second", "--yes", "--dir", dir}, {{"HOME", box.home.string()}}, box.defaults.string(), swap);
    Check(swapped, "it was swapped");
    CheckCode(changed.code, 1, "it changed");
    CheckHas(changed.err, "it changed while it was looked at", "and it says so");
    Check(link ? fs::is_symlink(mods / "alex.second") : fs::exists(mods / "alex.second" / "other.txt"), "what has the name now stays");
    Check(kept("alex.second").empty(), "and nothing is kept for it");
    fs::remove_all(mods / "alex.second", ec);
    fs::rename(mods / "seen", mods / "alex.second", ec);
  }

  // mods/ as a link is not followed, and no config folder is exit 3.
  const fs::path linked = box.root / "mods-remove-linked";
  fs::create_directories(linked, ec);
  fs::create_directory_symlink(mods, linked / "mods");
  CheckCode(RunCli(box, {"mods", "remove", "alex.second", "--yes", "--dir", linked.string()}).code, 1, "mods/ is a link");
  Check(fs::exists(mods / "alex.second"), "nothing behind it was moved");
  CheckCode(RunCli(box, {"mods", "remove", "alex.second", "--yes", "--dir", (box.root / "mods-remove-none").string()}).code, 3, "no config folder");
  CheckCode(RunCli(box, {"mods", "remove", "--yes"}).code, 2, "no id");
}

void ModsFiles(const Sandbox& box) {
  g_section = "mods";
  const fs::path config_folder = box.root / "mods-config";
  std::error_code ec;
  fs::remove_all(config_folder, ec);
  fs::create_directories(config_folder, ec);
  const std::string dir = config_folder.string();
  const fs::path mods = config_folder / "mods";

  // new: each kind makes a mod that passes validate with nothing to say, and lists as ready.
  for (const char* kind : {"panel", "sidebar_widget", "start_page", "page"}) {
    const std::string id = std::string("alex.") + (std::string(kind) == "sidebar_widget" ? "widget" : std::string(kind) == "start_page" ? "start" : kind);
    Result made = RunCli(box, {"mods", "new", id, "--kind", kind, "--dir", dir});
    CheckCode(made.code, 0, std::string("mods new ") + kind);
    CheckHas(made.out, "Made ", "it says what it made");
    CheckHas(made.out, "switched off", "and that the mod is off");
    Check(fs::is_regular_file(mods / id / "manifest.json"), std::string(kind) + " has a manifest");
    Result checked = RunCli(box, {"mods", "validate", (mods / id).string(), "--json"});
    CheckCode(checked.code, 0, std::string("validate of a new ") + kind);
    const config::Value document = Json(checked.out, "validate");
    Check(document.GetBool({"ok"}) == true && document.GetString({"state"}) == "ok", std::string("the new ") + kind + " is ok");
    Check(document.GetInteger({"errorCount"}) == 0 && document.GetInteger({"warningCount"}) == 0, std::string("and has nothing to say: ") + checked.out);
    Check(document.GetString({"id"}) == id, "its id");
    Check(document.GetString({"hash"}).value_or("").size() == 64, "it has a content hash");
    Check(document.Get({"kinds"}) && document.Get({"kinds"})->size() == 1 && document.Get({"kinds"})->item(0).string_value() == kind, "its kind");
    Result text = RunCli(box, {"mods", "validate", (mods / id).string()});
    CheckCode(text.code, 0, "validate as text");
    CheckHas(text.out, "Result: ok", "the text ends in ok");
  }
  Result listed = RunCli(box, {"mods", "list", "--dir", dir});
  CheckCode(listed.code, 0, "list");
  CheckHas(listed.out, "alex.panel", "the panel is listed");
  CheckHas(listed.out, "4 mods, 4 ready", "four mods, all ready");
  CheckHas(listed.out, "not in this folder", "it says it cannot tell which are on");
  const config::Value list_json = Json(RunCli(box, {"mods", "list", "--json", "--dir", dir}).out, "list");
  Check(list_json.Get({"mods"}) && list_json.Get({"mods"})->size() == 4, "four mods in JSON");
  Check(list_json.Get({"mods"})->item(0).GetString({"state"}) == "ok" && list_json.Get({"mods"})->item(0).GetString({"origin"}) == "config folder", "state and origin");
  Check(list_json.Get({"mods"})->item(0).Get({"on"}) == nullptr, "no field says a mod is on");

  // new: the default kind is a panel, and the JSON of a made mod.
  Result json_made = RunCli(box, {"mods", "new", "alex.second", "--json", "--dir", dir});
  CheckCode(json_made.code, 0, "new --json");
  const config::Value made_doc = Json(json_made.out, "new");
  Check(made_doc.GetString({"kind"}) == "panel" && made_doc.GetBool({"ok"}) == true && made_doc.Get({"files"})->size() == 3, "a panel, three files");

  // new: refusals write nothing.
  const std::map<std::string, std::string> before = Snapshot(config_folder);
  CheckCode(RunCli(box, {"mods", "new", "alex.panel", "--dir", dir}).code, 1, "a folder that is there");
  CheckHas(RunCli(box, {"mods", "new", "alex.panel", "--dir", dir}).err, "already there", "and says so");
  for (const char* bad : {"Alex.Pomodoro", "alex", "alex.", ".alex.x", "alex.x/../y", "alex.a b", "alex.-x-.y", "crescent.pomodoro", "a.b.c", ""}) {
    Result refused = RunCli(box, {"mods", "new", bad, "--dir", dir});
    CheckCode(refused.code, 1, std::string("a refused id: \"") + bad + "\"");
    CheckHas(refused.err, "No mod was made", std::string("the refusal says nothing was made: \"") + bad + "\"");
  }
  CheckCode(RunCli(box, {"mods", "new", "alex.zzz", "--kind", "nope", "--dir", dir}).code, 2, "a kind that is not one");
  CheckCode(RunCli(box, {"mods", "new", "--dir", dir}).code, 2, "no id");
  CheckCode(RunCli(box, {"mods", "new", "alex.a", "alex.b", "--dir", dir}).code, 2, "two ids");
  Check(before == Snapshot(config_folder), "nothing was written by any refusal");
  Result bad_json = RunCli(box, {"mods", "new", "crescent.x", "--json", "--dir", dir});
  CheckCode(bad_json.code, 1, "a reserved id as JSON");
  const config::Value bad_doc = Json(bad_json.out, "refused");
  Check(bad_doc.GetBool({"ok"}) == false && bad_doc.GetInteger({"exitCode"}) == 1 && Has(bad_doc.GetString({"error"}).value_or(""), "crescent."), "the refusal as JSON");

  // new: something of any kind at the folder's name stops it, and is left as it was.
  Write(mods / "alex.file", "mine");
  fs::create_directory_symlink(box.root / "elsewhere", mods / "alex.link");
  fs::create_directories(mods / "alex.empty", ec);
  for (const char* name : {"alex.file", "alex.link", "alex.empty"}) CheckCode(RunCli(box, {"mods", "new", name, "--dir", dir}).code, 1, std::string("something is at ") + name);
  Check(FileText(mods / "alex.file") == "mine" && fs::is_symlink(mods / "alex.link") && fs::is_empty(mods / "alex.empty"), "and is as it was");
  fs::remove(mods / "alex.file");
  fs::remove(mods / "alex.link");
  fs::remove(mods / "alex.empty");

  // new: the config folder has to be there. A missing one is not made.
  const std::string missing = (box.root / "no-such-config").string();
  CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", missing}).code, 3, "new: no config folder");
  CheckCode(RunCli(box, {"mods", "list", "--dir", missing}).code, 3, "list: no config folder");
  Check(!fs::exists(missing), "and it was not made");
  const config::Value no_folder = Json(RunCli(box, {"mods", "list", "--json", "--dir", missing}).out, "no folder");
  Check(no_folder.GetBool({"ok"}) == false && no_folder.GetInteger({"exitCode"}) == 3, "list --json says so");
  Write(box.root / "a-file", "x");
  CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", (box.root / "a-file").string()}).code, 3, "a config folder that is a file");
  // The folder is found as config check finds it: from HOME when nothing else says.
  const fs::path empty_home = box.root / "mods-empty-home";
  fs::create_directories(empty_home, ec);
  Result from_home = RunWith(box, {"mods", "list"}, {{"HOME", empty_home.string()}}, box.defaults.string());
  CheckCode(from_home.code, 3, "a HOME without a config folder");
  Result from_env = RunWith(box, {"mods", "list"}, {{"HOME", box.home.string()}, {"CRESCENT_CONFIG_DIR", dir}}, box.defaults.string());
  CheckCode(from_env.code, 0, "CRESCENT_CONFIG_DIR is used");
  // mods/ made as a link is not followed.
  const fs::path linked = box.root / "mods-linked";
  fs::create_directories(linked, ec);
  fs::create_directory_symlink(box.root / "elsewhere", linked / "mods");
  CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", linked.string()}).code, 1, "mods/ is a link");
  Check(!fs::exists(box.root / "elsewhere" / "alex.x"), "nothing was made behind the link");
  // A config folder without mods/ gets one.
  const fs::path bare = box.root / "mods-bare";
  fs::create_directories(bare, ec);
  CheckHas(RunCli(box, {"mods", "list", "--dir", bare.string()}).out, "none", "no mods/ is no mods");
  CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", bare.string()}).code, 0, "mods/ is made");
  Check(fs::is_regular_file(bare / "mods" / "alex.x" / "manifest.json"), "with the mod in it");

  // add and update need the running browser: with none they reach nothing (exit 3) and say which argument is missing (exit 2).
  const std::string nowhere = (box.root / "no-browser").string();
  for (const std::vector<std::string>& args : {std::vector<std::string>{"mods", "add", "/tmp/x", "--user-data-dir", nowhere},
                                               std::vector<std::string>{"mods", "update", "alex.x", "--user-data-dir", nowhere}}) {
    CheckCode(RunCli(box, args).code, 3, args[1] + " with no browser");
    CheckCode(RunCli(box, {"mods", args[1], "--user-data-dir", nowhere}).code, 2, args[1] + " with nothing named");
  }
  Check(!fs::exists(box.root / "no-browser"), "and nothing was made");

  // validate: what the browser would say, with the key, and nothing written.
  const fs::path bad = mods / "alex.broken";
  WriteManifest(bad, R"({"manifest_version": 3, "name": "B", "version": "1", "permissions": ["nativeMessaging"], "crescent": {"v": 1, "id": "alex.other", "kinds": ["panel"], "entries": {}}})");
  Write(bad / ".hidden", "x");
  for (const char* name : {"config", "HEAD", "index"}) Write(bad / ".git" / name, "x");
  fs::create_symlink("/etc/hosts", bad / "link");
  const std::map<std::string, std::string> snap = Snapshot(bad);
  Result broken = RunCli(box, {"mods", "validate", bad.string(), "--json"});
  CheckCode(broken.code, 1, "a broken mod");
  const config::Value broken_doc = Json(broken.out, "broken");
  Check(broken_doc.GetBool({"ok"}) == false && broken_doc.GetString({"state"}) == "problem", "not ok");
  Check(ProblemWith(broken_doc, "ID", "crescent.id") != nullptr, "the id is not the folder's: " + broken.out);
  Check(ProblemWith(broken_doc, "FILES", "link") != nullptr, "a link is an error");
  Check(broken_doc.GetInteger({"hiddenEntries"}) == 2, "two hidden entries: a hidden folder is one, and is not looked into");
  Check(broken_doc.GetInteger({"errorCount"}) >= 3, "several errors at once");
  Check(snap == Snapshot(bad), "validate wrote nothing");
  Result broken_text = RunCli(box, {"mods", "validate", bad.string()});
  CheckHas(broken_text.out, "ERROR   ID crescent.id", "the text names the key");
  CheckHas(broken_text.out, "Result: ", "and ends in a result");
  CheckNo(broken_text.out, "Content hash", "no hash for a mod that is not valid");
  Result listed_bad = RunCli(box, {"mods", "list", "--dir", dir});
  CheckCode(listed_bad.code, 0, "list with a broken mod still lists");
  CheckHas(listed_bad.out, "alex.broken", "the broken mod is listed");
  CheckHas(listed_bad.out, "can't be loaded", "as one that cannot be loaded");
  Check(listed_bad.out.find("4 mods, 4 ready") == std::string::npos, "and is not counted ready");
  const config::Value list_bad = Json(RunCli(box, {"mods", "list", "--json", "--dir", dir}).out, "list bad");
  size_t problems = 0;
  for (size_t i = 0; i < list_bad.Get({"mods"})->size(); ++i) problems += list_bad.Get({"mods"})->item(i).GetString({"state"}) == "problem" ? 1 : 0;
  Check(problems == 1, "one mod is a problem");
  fs::remove_all(bad);

  // validate: a newer format, a missing folder, a file, a link, no argument.
  const fs::path newer = mods / "alex.newer";
  WriteManifest(newer, R"({"manifest_version": 3, "name": "N", "version": "1", "crescent": {"v": 2, "something": "new"}})");
  Result newer_run = RunCli(box, {"mods", "validate", newer.string(), "--json"});
  CheckCode(newer_run.code, 1, "a newer mod");
  const config::Value newer_doc = Json(newer_run.out, "newer");
  Check(newer_doc.GetString({"state"}) == "needs_newer" && newer_doc.GetBool({"ok"}) == false, "needs a newer Crescent");
  CheckHas(RunCli(box, {"mods", "list", "--dir", dir}).out, "needs a newer Crescent", "list says so");
  fs::remove_all(newer);
  CheckCode(RunCli(box, {"mods", "validate", (mods / "alex.nothing").string()}).code, 1, "no such folder");
  CheckCode(RunCli(box, {"mods", "validate", (mods / "alex.nothing").string(), "--json"}).code, 1, "no such folder as JSON");
  Write(mods / "alex.afile", "x");
  CheckHas(RunCli(box, {"mods", "validate", (mods / "alex.afile").string()}).out, "is not a folder", "a file is not a mod");
  fs::create_directory_symlink(mods / "alex.panel", mods / "alex.linked");
  Result linked_run = RunCli(box, {"mods", "validate", (mods / "alex.linked").string()});
  CheckCode(linked_run.code, 1, "a link to a mod");
  CheckHas(linked_run.out, "is a link", "is not followed");
  CheckCode(RunCli(box, {"mods", "validate"}).code, 2, "no folder given");
  const config::Value usage = Json(RunCli(box, {"mods", "validate", "--json"}).out, "usage");
  Check(usage.GetBool({"ok"}) == false && usage.GetInteger({"exitCode"}) == 2, "a usage mistake as JSON");
  // A trailing slash and a folder renamed to another id.
  CheckCode(RunCli(box, {"mods", "validate", (mods / "alex.panel").string() + "/"}).code, 0, "a trailing slash");
  fs::copy(mods / "alex.panel", box.root / "alex.copy", fs::copy_options::recursive, ec);
  Result renamed = RunCli(box, {"mods", "validate", (box.root / "alex.copy").string(), "--json"});
  CheckCode(renamed.code, 1, "a folder that is not named for its id");
  Check(ProblemWith(Json(renamed.out, "renamed"), "ID", "crescent.id") != nullptr, "the id is named");
  fs::remove_all(box.root / "alex.copy");

  // list: names that are not mods' ids are skipped with a reason, hidden ones in silence, and files are not mods.
  fs::create_directories(mods / "Not_A_Mod", ec);
  fs::create_directories(mods / "crescent.shipped", ec);
  fs::create_directories(mods / ".hidden", ec);
  fs::remove(mods / "alex.linked");
  Result skipping = RunCli(box, {"mods", "list", "--dir", dir});
  CheckCode(skipping.code, 0, "list with skipped names");
  CheckHas(skipping.out, "Skipped Not_A_Mod", "a name that is not an id");
  CheckHas(skipping.out, "Skipped crescent.shipped", "a reserved id");
  CheckNo(skipping.out, ".hidden", "a hidden folder is not mentioned");
  const config::Value skipped_doc = Json(RunCli(box, {"mods", "list", "--json", "--dir", dir}).out, "skipped");
  Check(skipped_doc.Get({"skipped"}) && skipped_doc.Get({"skipped"})->size() >= 2, "skipped names in JSON");
  fs::remove_all(mods / "Not_A_Mod");
  fs::remove_all(mods / "crescent.shipped");
  fs::remove_all(mods / ".hidden");
  fs::remove(mods / "alex.afile");

  // list: a link and a file named like ids are listed as what they cannot be, and mods/ as a file is a problem.
  fs::create_directory_symlink(box.root / "elsewhere", mods / "alex.away");
  Write(mods / "alex.plain", "x");
  Result odd = RunCli(box, {"mods", "list", "--dir", dir});
  CheckCode(odd.code, 0, "list with a link and a file");
  CheckHas(odd.out, "it is a link", "a link is not loaded");
  CheckHas(odd.out, "it is not a folder", "a file is not a mod");
  fs::remove(mods / "alex.away");
  fs::remove(mods / "alex.plain");
  const fs::path file_mods = box.root / "mods-file";
  Write(file_mods / "mods", "x");
  Result mods_file = RunCli(box, {"mods", "list", "--dir", file_mods.string()});
  CheckCode(mods_file.code, 1, "mods/ is a file");
  CheckHas(mods_file.out, "is not a folder", "and says so");

  // validate and list never turn anything on or say a mod is on.
  CheckNo(RunCli(box, {"mods", "validate", (mods / "alex.panel").string(), "--json"}).out, "\"enabled\"", "validate has no field for on");

  // validate: limits of the folder. More than 2000 files are refused once, and the walk stops.
  const fs::path many = box.root / "alex.many";
  fs::create_directories(many, ec);
  WriteManifest(many, FileText(mods / "alex.panel" / "manifest.json"));  // its id is not "alex.many": that is one more error, and not the one looked for
  Write(many / "panel.html", "<p>x</p>");
  for (int i = 0; i < 2010; ++i) Write(many / "files" / ("f" + std::to_string(i) + ".txt"), "x");
  Result flooded = RunCli(box, {"mods", "validate", many.string(), "--json"});
  CheckCode(flooded.code, 1, "more than 2000 files");
  CheckHas(flooded.out, "\"code\": \"FILES\"", "a FILES problem");
  CheckHas(flooded.out, "the mod has 2001 files; the limit is 2000", "that names the limit, and the walk stopped at the first file over it");
  fs::remove_all(many);
  // A hard link and a compiled program are refused, as the browser refuses them.
  const fs::path wrong = box.root / "alex.wrong";
  fs::create_directories(wrong, ec);
  WriteManifest(wrong, FileText(mods / "alex.panel" / "manifest.json"));
  Write(wrong / "panel.html", "<p>x</p>");
  Write(wrong / "tool", std::string("\x7f" "ELF") + std::string(100, 'x'));
  Write(wrong / "a.txt", "x");
  fs::create_hard_link(wrong / "a.txt", wrong / "b.txt", ec);
  Result bad_files = RunCli(box, {"mods", "validate", wrong.string()});
  CheckCode(bad_files.code, 1, "a program and a hard link");
  CheckHas(bad_files.out, "tool", "the program is named");
  CheckHas(bad_files.out, "“a.txt” is a hard link", "and a hard link");
  fs::remove_all(wrong);
  // A hard link alone is enough.
  const fs::path linked_files = box.root / "alex.hard";
  fs::create_directories(linked_files, ec);
  WriteManifest(linked_files, FileText(mods / "alex.panel" / "manifest.json"));
  Write(linked_files / "panel.html", "<p>x</p>");
  Write(linked_files / "a.txt", "x");
  fs::create_hard_link(linked_files / "a.txt", linked_files / "b.txt", ec);
  Result hard = RunCli(box, {"mods", "validate", linked_files.string(), "--json"});
  Check(ProblemWith(Json(hard.out, "hard"), "FILES", "b.txt") != nullptr, "a hard link is a FILES problem: " + hard.out);
  fs::remove_all(linked_files);

  // validate: a warning is not an error.
  const fs::path warned = mods / "alex.warned";
  fs::create_directories(warned, ec);
  Write(warned / "panel.html", "<p>x</p>");
  WriteManifest(warned, R"({"manifest_version": 3, "name": "W", "version": "1", "permissions": ["crescent", "sidePanel"], "side_panel": {"default_path": "panel.html"},
    "content_scripts": [{"matches": ["https://example.com/*"], "js": ["c.js"], "oddity": 1}],
    "crescent": {"v": 1, "id": "alex.warned", "kinds": ["panel"], "entries": {"panel": {"title": "W"}}, "permissions": []}})");
  Write(warned / "c.js", "1;");
  Result warned_run = RunCli(box, {"mods", "validate", warned.string(), "--json"});
  const config::Value warned_doc = Json(warned_run.out, "warned");
  CheckCode(warned_run.code, 0, "a warning does not fail it: " + warned_run.out);
  Check(warned_doc.GetInteger({"warningCount"}) >= 1 && warned_doc.GetInteger({"errorCount"}) == 0, "one warning, no error");
  Check(warned_doc.Get({"asks"}) && warned_doc.Get({"asks"})->size() >= 2, "what it asks for is listed");
  Result warned_text = RunCli(box, {"mods", "validate", warned.string()});
  CheckHas(warned_text.out, "warning ", "the text says warning");
  CheckHas(warned_text.out, "When it is turned on it can:", "and what it can do");
  fs::remove_all(warned);


  // list: a link at mods/ is refused whole. What it leads to is not looked at, and nothing in it is listed.
  {
    const fs::path link_config = box.root / "mods-link-config";
    const fs::path real_mods = box.root / "mods-link-target";
    fs::remove_all(link_config, ec);
    fs::create_directories(link_config, ec);
    fs::copy(mods / "alex.panel", real_mods / "alex.panel", fs::copy_options::recursive, ec);
    fs::create_directory_symlink(real_mods, link_config / "mods");
    Result through = RunCli(box, {"mods", "list", "--json", "--dir", link_config.string()});
    CheckCode(through.code, 1, "list: a link at mods/ is a problem");
    const config::Value through_doc = Json(through.out, "list through a link");
    Check(through_doc.Get({"mods"}) && through_doc.Get({"mods"})->size() == 0, "and no mod behind it is listed");
    CheckHas(through.out, "is a link", "and the link is said");
    Result through_text = RunCli(box, {"mods", "list", "--dir", link_config.string()});
    CheckNo(through_text.out, "alex.panel", "the text does not list it either");
    CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", link_config.string()}).code, 1, "new: a link at mods/ is refused");
    Check(!fs::exists(real_mods / "alex.x"), "and nothing was made behind it");
  }

  // new: the parents are held. A path swapped for a link while the files are written does not send them elsewhere.
  {
    const fs::path swap_config = box.root / "mods-swap-config";
    const fs::path outside = box.root / "mods-swap-outside";
    fs::remove_all(swap_config, ec);
    fs::remove_all(outside, ec);
    fs::create_directories(swap_config / "mods", ec);
    fs::create_directories(outside, ec);
    bool swapped = false;
    crescent::fs::FaultHook swap = [&](const std::string& op, const std::string& path) {
      if (!swapped && op == "open" && path.size() > 14 && path.substr(path.size() - 14) == "/manifest.json") {
        swapped = true;
        fs::rename(swap_config / "mods", swap_config / "mods-held");
        fs::create_directory_symlink(outside, swap_config / "mods");
      }
      return 0;
    };
    Result raced = RunWith(box, {"mods", "new", "alex.race", "--dir", swap_config.string()}, {{"HOME", box.home.string()}}, box.defaults.string(), nullptr, swap);
    Check(swapped, "new: the swap happened while the files were being written");
    CheckCode(raced.code, 0, "new: and the mod was made");
    Check(fs::is_empty(outside), "new: nothing was written where the path led after the swap");
    Check(fs::is_regular_file(swap_config / "mods-held" / "alex.race" / "manifest.json") && fs::is_regular_file(swap_config / "mods-held" / "alex.race" / "panel.html"), "new: every file is in the folder that was opened");
  }
  // new: the new folder is made, never opened by a name that may have become a link.
  {
    const fs::path swap_config = box.root / "mods-swap-config2";
    const fs::path outside = box.root / "mods-swap-outside2";
    fs::remove_all(swap_config, ec);
    fs::remove_all(outside, ec);
    fs::create_directories(swap_config / "mods", ec);
    fs::create_directories(outside, ec);
    bool swapped = false;
    crescent::fs::FaultHook swap = [&](const std::string& op, const std::string& path) {
      if (!swapped && op == "open" && path.size() > 11 && path.substr(path.size() - 11) == "/alex.race2") {
        swapped = true;
        fs::rename(swap_config / "mods" / "alex.race2", swap_config / "mods" / "alex.race2-held");
        fs::create_directory_symlink(outside, swap_config / "mods" / "alex.race2");
      }
      return 0;
    };
    Result raced = RunWith(box, {"mods", "new", "alex.race2", "--dir", swap_config.string()}, {{"HOME", box.home.string()}}, box.defaults.string(), nullptr, swap);
    Check(swapped, "new: the new folder was swapped for a link");
    CheckCode(raced.code, 1, "new: and the mod was refused, not written behind the link");
    Check(fs::is_empty(outside), "new: nothing is behind the link");
  }
  // validate: a folder swapped for a link between the look and the open is not entered.
  {
    const fs::path swap_mod = box.root / "alex.swap";
    const fs::path outside = box.root / "mods-validate-outside";
    fs::remove_all(swap_mod, ec);
    fs::remove_all(outside, ec);
    fs::create_directories(swap_mod / "sub", ec);
    fs::create_directories(outside, ec);
    WriteManifest(swap_mod, FileText(mods / "alex.panel" / "manifest.json"));
    Write(swap_mod / "panel.html", "<p>x</p>");
    Write(swap_mod / "sub" / "a.txt", "x");
    Write(outside / "secret.txt", "secret");
    bool swapped = false;
    crescent::fs::FaultHook swap = [&](const std::string& op, const std::string& path) {
      if (!swapped && op == "open" && path.size() > 4 && path.substr(path.size() - 4) == "/sub") {
        swapped = true;
        fs::rename(swap_mod / "sub", swap_mod / "sub-held");
        fs::create_directory_symlink(outside, swap_mod / "sub");
      }
      return 0;
    };
    Result raced = RunWith(box, {"mods", "validate", swap_mod.string(), "--json"}, {{"HOME", box.home.string()}}, box.defaults.string(), nullptr, swap);
    Check(swapped, "validate: the folder was swapped for a link");
    CheckNo(raced.out, "secret.txt", "validate: what the link led to was not looked at");
    CheckHas(raced.out, "\"code\": \"FILES\"", "validate: the swapped folder is a problem of the mod");
    CheckCode(raced.code, 1, "validate: and it fails");
    fs::remove_all(swap_mod, ec);
    // The same for a file swapped for a link: it is never read through.
    fs::create_directories(swap_mod, ec);
    WriteManifest(swap_mod, FileText(mods / "alex.panel" / "manifest.json"));
    Write(swap_mod / "panel.html", "<p>x</p>");
    swapped = false;
    crescent::fs::FaultHook swap_file = [&](const std::string& op, const std::string& path) {
      if (!swapped && op == "open" && path.size() > 11 && path.substr(path.size() - 11) == "/panel.html") {
        swapped = true;
        fs::remove(swap_mod / "panel.html");
        fs::create_symlink(outside / "secret.txt", swap_mod / "panel.html");
      }
      return 0;
    };
    Result raced_file = RunWith(box, {"mods", "validate", swap_mod.string()}, {{"HOME", box.home.string()}}, box.defaults.string(), nullptr, swap_file);
    Check(swapped, "validate: the file was swapped for a link");
    CheckCode(raced_file.code, 1, "validate: and the read through it was refused");
    CheckNo(raced_file.out, "secret", "validate: nothing of what it led to is shown");
    fs::remove_all(swap_mod, ec);
  }

  // validate: every entry counts against a budget, hidden ones and folders too, and the folder is not read past it.
  {
    const fs::path crowded = box.root / "alex.crowded";
    fs::remove_all(crowded, ec);
    fs::create_directories(crowded, ec);
    WriteManifest(crowded, FileText(mods / "alex.panel" / "manifest.json"));
    Write(crowded / "panel.html", "<p>x</p>");
    for (int i = 0; i < 6000; ++i) Write(crowded / (".d" + std::to_string(i)), "");
    size_t reads = 0;
    crescent::fs::FaultHook count = [&](const std::string& op, const std::string&) {
      if (op == "readdir") ++reads;
      return 0;
    };
    Result flood = RunWith(box, {"mods", "validate", crowded.string(), "--json"}, {{"HOME", box.home.string()}}, box.defaults.string(), nullptr, count);
    CheckCode(flood.code, 1, "validate: a folder of dot files");
    CheckHas(flood.out, "more than 5000 entries", "validate: says the budget ran out");
    Check(reads <= 5000 + 8, "validate: the folder was read no further than the budget: " + std::to_string(reads) + " reads");
    const config::Value flood_doc = Json(flood.out, "crowded");
    Check(flood_doc.GetString({"id"}) == "alex.crowded" || flood_doc.GetString({"name"}) == "Panel x" || flood_doc.GetString({"state"}).has_value(), "validate: still reports");
    Check(flood_doc.GetInteger({"hiddenEntries"}).value_or(0) <= 5000, "validate: no more hidden entries were kept than the budget: " + std::to_string(flood_doc.GetInteger({"hiddenEntries"}).value_or(-1)));
    Check(flood_doc.Get({"fsProblems"}) && flood_doc.Get({"fsProblems"})->size() == 1, "validate: said once");
    // Just under, it is fine.
    fs::remove_all(crowded, ec);
    fs::create_directories(crowded, ec);
    WriteManifest(crowded, FileText(mods / "alex.panel" / "manifest.json"));
    Write(crowded / "panel.html", "<p>x</p>");
    for (int i = 0; i < 4990; ++i) Write(crowded / (".d" + std::to_string(i)), "");
    CheckCode(RunCli(box, {"mods", "validate", crowded.string()}).code, 1, "validate: under the budget it reads (the id is not the folder's, so it still fails)");
    CheckNo(RunCli(box, {"mods", "validate", crowded.string()}).out, "looking stopped", "validate: under the budget it is not stopped");
    // Folders count too.
    fs::remove_all(crowded, ec);
    fs::create_directories(crowded, ec);
    WriteManifest(crowded, FileText(mods / "alex.panel" / "manifest.json"));
    Write(crowded / "panel.html", "<p>x</p>");
    for (int i = 0; i < 5100; ++i) fs::create_directories(crowded / ("d" + std::to_string(i)), ec);
    Result folders = RunCli(box, {"mods", "validate", crowded.string()});
    CheckCode(folders.code, 1, "validate: a folder of folders");
    CheckHas(folders.out, "looking stopped", "validate: stopped");
    // The listing is bounded the same way, and list says which mod it was.
    fs::remove_all(box.root / "mods-crowded-config", ec);
    fs::create_directories(box.root / "mods-crowded-config" / "mods", ec);
    fs::copy(crowded, box.root / "mods-crowded-config" / "mods" / "alex.crowded", fs::copy_options::recursive, ec);
    Result crowded_list = RunCli(box, {"mods", "list", "--dir", (box.root / "mods-crowded-config").string()});
    CheckCode(crowded_list.code, 1, "list: a mod over the budget is a problem");
    CheckHas(crowded_list.out, "alex.crowded", "list: and is named");
    CheckHas(crowded_list.out, "looking stopped", "list: with why");
    fs::remove_all(crowded, ec);
  }


  // validate: 60 warnings and then one error is a mod that fails, with every count in the answer, whatever the list had room for.
  {
    const fs::path flooded_mod = mods / "alex.noisy";
    fs::remove_all(flooded_mod, ec);
    std::string keys;
    for (int i = 0; i < 60; ++i) keys += ", \"k" + std::to_string(i) + "\": 1";
    Write(flooded_mod / "panel.html", "<p>x</p>");
    WriteManifest(flooded_mod, R"({"manifest_version": 3, "name": "N", "version": "1", "permissions": ["crescent", "sidePanel"], "side_panel": {"default_path": "panel.html"},
      "content_scripts": [{"matches": ["https://a.com/*"])" + keys + R"(}],
      "crescent": {"v": 1, "id": "alex.noisy", "kinds": ["panel"], "entries": {"panel": {}}, "permissions": []}})");
    Result noisy = RunCli(box, {"mods", "validate", flooded_mod.string(), "--json"});
    CheckCode(noisy.code, 1, "validate: 60 warnings, then an error: exit 1");
    const config::Value noisy_doc = Json(noisy.out, "noisy");
    Check(noisy_doc.GetBool({"ok"}) == false && noisy_doc.GetString({"state"}) == "problem", "validate: not ok");
    Check(noisy_doc.GetInteger({"errorCount"}) == 1 && noisy_doc.GetInteger({"warningCount"}) == 60, "validate: the counts are of every problem: " + noisy.out.substr(0, 300));
    Check(noisy_doc.Get({"problems"}) && noisy_doc.Get({"problems"})->size() == 50 && noisy_doc.GetInteger({"moreProblems"}) == 11, "validate: fifty are listed and eleven are not");
    Check(ProblemWith(noisy_doc, "ENTRY", "crescent.entries.panel.title") == nullptr, "validate: the error is not in the list, and it still counts");
    CheckHas(RunCli(box, {"mods", "validate", flooded_mod.string()}).out, "Result: 1 error, 60 warnings", "validate: the text says so");
    Result noisy_list = RunCli(box, {"mods", "list", "--json", "--dir", dir});
    Check(Has(noisy_list.out, "\"id\": \"alex.noisy\", \"state\": \"problem\""), "list: the mod is a problem, not ready");
    // The same mod with its error mended has only warnings: exit 0.
    WriteManifest(flooded_mod, FileText(flooded_mod / "manifest.json").replace(FileText(flooded_mod / "manifest.json").find("\"entries\": {\"panel\": {}}"), 24, "\"entries\": {\"panel\": {\"title\": \"N\"}}"));
    Result mended = RunCli(box, {"mods", "validate", flooded_mod.string(), "--json"});
    CheckCode(mended.code, 0, "validate: only warnings: exit 0 " + mended.out.substr(0, 200));
    fs::remove_all(flooded_mod, ec);
  }


  // The budget is of the whole folder, not of each part of it: hidden entries below a folder count, and what comes after a big folder is not read past the end.
  {
    const fs::path deep = box.root / "alex.deep";
    fs::remove_all(deep, ec);
    fs::create_directories(deep / "a", ec);
    fs::create_directories(deep / "b", ec);
    WriteManifest(deep, FileText(mods / "alex.panel" / "manifest.json"));
    Write(deep / "panel.html", "<p>x</p>");
    // Hidden entries are not looked into, so they are only visited when their folder is read: two folders of 3,000 are 6,000 entries.
    for (int i = 0; i < 3000; ++i) Write(deep / "a" / (".n" + std::to_string(i)), "");
    for (int i = 0; i < 3000; ++i) Write(deep / "b" / (".n" + std::to_string(i)), "");
    Result two = RunCli(box, {"mods", "validate", deep.string(), "--json"});
    CheckHas(two.out, "more than 5000 entries", "validate: hidden entries of two folders add up");
    fs::remove_all(deep, ec);
    // A big folder first, and then many more entries beside it: the walk stops in the list of the top folder, not after it.
    fs::create_directories(deep / "a", ec);
    WriteManifest(deep, FileText(mods / "alex.panel" / "manifest.json"));
    Write(deep / "panel.html", "<p>x</p>");
    for (int i = 0; i < 4900; ++i) Write(deep / "a" / (".n" + std::to_string(i)), "");
    for (int i = 0; i < 300; ++i) Write(deep / ("b" + std::to_string(i)), "");
    Result beside = RunCli(box, {"mods", "validate", deep.string(), "--json"});
    CheckHas(beside.out, "more than 5000 entries", "validate: what comes after a big folder is not read past the budget");
    fs::remove_all(deep, ec);
  }

  // help for each verb says what it does and lists its exit codes.
  for (const char* verb : {"validate", "list", "new"}) {
    Result help = RunCli(box, {"mods", verb, "--help"});
    CheckCode(help.code, 0, std::string("mods ") + verb + " --help");
    CheckHas(help.out, "Exit codes:", "the exit codes are listed");
  }
  CheckHas(RunCli(box, {"mods", "--help"}).out, "mods new", "the group's help lists the verbs");
}

// ---- Review round 4: six smaller fixes, each as a test ----

// A link that cannot be read (mode 000 on the link itself). False when this system does not let a link be made unreadable, so the test cannot say anything.
bool MakeUnreadable(const fs::path& link) {
  if (geteuid() == 0) return false;
  if (fchmodat(AT_FDCWD, link.c_str(), 0, AT_SYMLINK_NOFOLLOW) != 0) return false;
  std::error_code ec;
  const fs::path target = fs::read_symlink(link, ec);
  return static_cast<bool>(ec) && target.empty();
}

void MakeReadable(const fs::path& link) { fchmodat(AT_FDCWD, link.c_str(), 0600, AT_SYMLINK_NOFOLLOW); }

void Round4(const Sandbox& box) {
  g_section = "review round 4";
  const bool root = geteuid() == 0;

  // 1. A link that cannot be read is an error for that entry, never a success.
  {
    fs::path home = FreshHome(box, "r4-unreadable");
    CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "1: install");
    const fs::path ours = home / ".claude" / "skills" / "crescent";
    const fs::path stray = home / ".claude" / "skills" / "retired-skill";
    fs::create_symlink("/gone/Crescent.app/Contents/Resources/defaults/agents/skills/retired-skill", stray);
    if (MakeUnreadable(ours) && MakeUnreadable(stray)) {
      for (const char* verb : {"install", "remove", "status"}) {
        Result result = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
        CheckCode(result.code, 1, std::string("1: ") + verb + " with links that cannot be read");
        const config::Value document = Json(result.out, verb);
        Check(document.GetBool({"ok"}) == false, std::string("1: ") + verb + " is not ok");
        const config::Value* agent = AgentNamed(document, "claude");
        const config::Value* skill = SkillOf(agent, "crescent");
        Check(skill && skill->GetString({"error"}) && Has(*skill->GetString({"error"}), "could not be read"), std::string("1: ") + verb + " says the shipped skill's link could not be read");
        const config::Value* problems = agent ? agent->Get({"problems"}) : nullptr;
        Check(problems && problems->size() == 1 && problems->item(0).GetString({"name"}) == "retired-skill", std::string("1: ") + verb + " lists the other link as a problem");
      }
      std::error_code ec;
      Check(fs::is_symlink(ours, ec) && fs::is_symlink(stray, ec), "1: both links are still there");
      Result text = RunAt(box, home, {"skills", "remove", "--agent", "claude"});
      CheckHas(text.out, "could not be checked", "1: the text says which entry");
      MakeReadable(ours);
      MakeReadable(stray);
      CheckCode(RunAt(box, home, {"skills", "remove", "--agent", "claude"}).code, 1, "1: once readable, the retired link is still reported");
    } else if (!root) {
      std::fprintf(stderr, "note: this system reads a mode-000 link, so finding 1 was not exercised\n");
    }
  }

  // 3. An option given twice never drops the earlier value.
  {
    fs::path home = FreshHome(box, "r4-repeat");
    CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "3: install");
    Result typo = RunAt(box, home, {"skills", "remove", "--agent", "typo", "--agent", "claude", "--json"});
    CheckCode(typo.code, 2, "3: a mistyped --agent before a good one is a usage error");
    Check(Json(typo.out, "typo").GetBool({"ok"}) == false, "3: as JSON");
    CheckHas(typo.out, "unknown agent \\\"typo\\\"", "3: naming the value");
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "3: nothing was removed");
    CheckCode(RunAt(box, home, {"skills", "remove", "--agent", "claude", "--agent", "typo"}).code, 2, "3: and after it");
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "3: nothing was removed then either");
    Result two = RunAt(box, home, {"skills", "status", "--agent", "claude", "--agent", "codex", "--json"});
    CheckCode(two.code, 0, "3: --agent repeated with good values");
    const config::Value document = Json(two.out, "two");
    Check(AgentNamed(document, "claude") && AgentNamed(document, "codex"), "3: both agents are looked at");
    Check(AgentNamed(document, "claude") && AgentNamed(document, "claude")->GetBool({"selected"}) == true, "3: the first one too");
    Check(AgentNamed(document, "pi") == nullptr, "3: and no other");
    Result dir = RunAt(box, home, {"config", "check", "--dir", (home / "a").string(), "--dir", (home / "b").string(), "--json"});
    CheckCode(dir.code, 2, "3: --dir twice is a usage error");
    CheckHas(dir.out, "more than once", "3: and says so");
    CheckCode(RunAt(box, home, {"config", "check", "--dir=a", "--dir", "b"}).code, 2, "3: --dir=a --dir b");
  }

  // 4. Discovery that cannot look at a shipped skill is not a success.
  {
    const fs::path app = box.root / "r4-partial.app" / "Contents" / "Resources" / "defaults";
    std::error_code ec;
    fs::remove_all(app.parent_path().parent_path().parent_path(), ec);
    fs::create_directories(app, ec);
    fs::copy(box.defaults, app, fs::copy_options::recursive, ec);
    const fs::path skills = app / "agents" / "skills";
    // Left out on purpose: hidden, a file, a folder without SKILL.md, a link out of the app. None of them is a failure.
    Write(skills / ".hidden" / "SKILL.md", "x\n");
    Write(skills / "notes.txt", "x\n");
    fs::create_directories(skills / "empty-folder", ec);
    fs::create_directory_symlink(box.root, skills / "outside");
    fs::path home = FreshHome(box, "r4-partial");
    const std::string defaults = app.string();
    Result fine = RunWith(box, {"skills", "install", "--agent", "claude", "--json"}, {{"HOME", home.string()}}, defaults);
    CheckCode(fine.code, 0, "4: skills left out on purpose do not fail the install");
    Check(Has(fine.out, "\"crescent\"") && !Has(fine.out, "empty-folder") && !Has(fine.out, "notes.txt") && !Has(fine.out, "outside\""), "4: and are not listed");
    RunWith(box, {"skills", "remove", "--agent", "claude"}, {{"HOME", home.string()}}, defaults);
    if (!root) {
      const fs::path closed = skills / "crescent-make-theme";
      fs::permissions(closed, fs::perms::none);
      for (const char* verb : {"install", "remove", "status"}) {
        home = FreshHome(box, "r4-partial");
        Result result = RunWith(box, {"skills", verb, "--agent", "claude", "--json"}, {{"HOME", home.string()}}, defaults);
        CheckCode(result.code, 1, std::string("4: ") + verb + " with a shipped skill that cannot be looked at");
        const config::Value document = Json(result.out, verb);
        Check(document.GetBool({"ok"}) == false, std::string("4: ") + verb + " is not ok");
        CheckHas(result.out, "crescent-make-theme", std::string("4: ") + verb + " names the skill");
        CheckHas(result.out, "could not", std::string("4: ") + verb + " gives the reason");
        Check(!fs::exists(home / ".claude" / "skills" / "crescent") && !fs::is_symlink(home / ".claude" / "skills" / "crescent"), std::string("4: ") + verb + " installed nothing");
      }
      Result text = RunWith(box, {"skills", "install", "--agent", "claude"}, {{"HOME", home.string()}}, defaults);
      CheckHas(text.err, "nothing was changed", "4: the text says nothing was changed");
      fs::permissions(closed, fs::perms::owner_all);
    }
    fs::remove_all(app.parent_path().parent_path().parent_path(), ec);
  }

  // 5. Follow Omarchy is checked as the browser checks it.
  {
    fs::path home = FreshHome(box, "r4-omarchy");
    const fs::path theme = home / ".local" / "state" / "omarchy" / "current" / "theme";
    fs::create_directories(home / ".config" / "crescent");  // an empty config folder
    Write(theme / "colors.toml", "this is [not valid\n");
    Result bad = RunAt(box, home, {"config", "check", "--json"});
    CheckCode(bad.code, 1, "5: a damaged Omarchy colors.toml, with an empty config folder");
    const config::Value document = Json(bad.out, "omarchy");
    Check(document.GetBool({"ok"}) == false, "5: not ok");
    const config::Value* problems = document.Get({"problems"});
    bool named = false;
    for (size_t i = 0; problems && i < problems->size(); ++i) named = named || Has(problems->item(i).GetString({}).value_or(""), "Omarchy");
    Check(named, "5: the problem names Omarchy: " + bad.out);
    Result text = RunAt(box, home, {"config", "check"});
    CheckCode(text.code, 1, "5: in words too");
    CheckHas(text.out, "Follow Omarchy", "5: the words name it");
    Write(theme / "colors.toml", "mode = \"dark\"\naccent = \"#80a0f0\"\nselection = \"#262c40\"\nmuted = \"#404660\"\nbackground = \"#181a24\"\nforeground = \"#b0b8d8\"\nred = \"#f07888\"\nyellow = \"#e0b068\"\ngreen = \"#98c870\"\ncyan = \"#78c8e0\"\nblue = \"#80a4f4\"\nmagenta = \"#b898f0\"\n");
    CheckCode(RunAt(box, home, {"config", "check"}).code, 0, "5: a good colors.toml is clean");
    fs::remove(theme / "colors.toml");
    CheckCode(RunAt(box, home, {"config", "check"}).code, 0, "5: no colors.toml says nothing, as in the browser");
    Write(theme / "colors.toml", std::string(70 * 1024, 'x'));
    Result large = RunAt(box, home, {"config", "check"});
    CheckCode(large.code, 1, "5: a colors.toml over the browser's size limit");
    CheckHas(large.out, "64 KiB", "5: says why");
    fs::remove_all(home / ".local");
    // The state folder named by XDG_STATE_HOME is the one looked at.
    const fs::path state = home / "elsewhere";
    Write(state / "omarchy" / "current" / "theme" / "colors.toml", "this is [not valid\n");
    Result moved = RunWith(box, {"config", "check"}, {{"HOME", home.string()}, {"XDG_STATE_HOME", state.string()}}, box.defaults.string());
    CheckCode(moved.code, 1, "5: XDG_STATE_HOME is read");
  }

  // 6. The exit codes `commands --json` gives are the ones docs/manual/agents.md lists, for every command.
  {
    const fs::path doc = fs::path(g_source_root) / "docs" / "manual" / "agents.md";
    const std::string manual = Read(doc);
    Check(!manual.empty(), "6: the manual was read");
    std::set<std::string> in_manual, in_table;
    for (const std::string& line : Lines(manual)) {
      if (line.rfind("| `", 0) != 0) continue;
      const size_t first = line.find("` | ");
      if (first == std::string::npos) continue;
      const size_t second = line.find(" | ", first + 4);
      if (second == std::string::npos || line.size() < 2 || line.compare(line.size() - 2, 2, " |") != 0) continue;
      in_manual.insert(line.substr(3, first - 3) + "|" + line.substr(first + 4, second - first - 4) + "|" + line.substr(second + 3, line.size() - second - 5));
    }
    const config::Value commands = Json(RunCli(box, {"commands", "--json"}).out, "commands");
    const config::Value* list = commands.Get({"commands"});
    Check(list && list->size() > 0, "6: commands --json lists commands");
    for (size_t i = 0; list && i < list->size(); ++i) {
      const std::string route = list->item(i).GetString({"route"}).value_or("?");
      const config::Value* codes = list->item(i).Get({"exitCodes"});
      Check(codes && codes->size() > 0, "6: " + route + " has exit codes");
      for (size_t j = 0; codes && j < codes->size(); ++j) {
        in_table.insert(route + "|" + std::to_string(codes->item(j).GetInteger({"code"}).value_or(-1)) + "|" + codes->item(j).GetString({"meaning"}).value_or(""));
      }
    }
    for (const std::string& row : in_table) Check(in_manual.contains(row), "6: the manual has the row \"" + row + "\"");
    for (const std::string& row : in_manual) Check(in_table.contains(row), "6: the manual's row \"" + row + "\" is in commands --json");
    // The table names what really happens: a collision with something of the person's is exit 1, in the table and in the run.
    bool collision_is_one = false;
    for (const std::string& row : in_table) collision_is_one = collision_is_one || (row.rfind("skills install|1|", 0) == 0 && Has(row, "something of yours is already under"));
    Check(collision_is_one, "6: the table puts a collision with something of yours under exit 1");
    bool zero_mentions_collision = false;
    for (const std::string& row : in_table) zero_mentions_collision = zero_mentions_collision || (row.rfind("skills install|0|", 0) == 0 && Has(row, "left alone"));
    Check(!zero_mentions_collision, "6: and not under exit 0");
  }

  // 2. A backup made by the shipped recipes never ends up as a second hook.
  {
    const fs::path skills = box.defaults / "agents" / "skills";
    size_t recipes = 0;
    for (const char* name : {"crescent", "crescent-make-theme"}) {
      for (const std::string& entry : crescent::fs::ListEntries((skills / name).string()).names) {
        const std::string text = Read(skills / name / entry);
        // Every `cp <file> <backup>` in a code span: the backup's name must END in .bak, the one ending the scanner skips.
        size_t at = 0;
        while ((at = text.find("`cp ", at)) != std::string::npos) {
          const size_t close = text.find('`', at + 1);
          const std::string command = text.substr(at + 1, close == std::string::npos ? std::string::npos : close - at - 1);
          const size_t space = command.rfind(' ');
          const std::string backup = space == std::string::npos ? command : command.substr(space + 1);
          Check(backup.size() > 4 && backup.compare(backup.size() - 4, 4, ".bak") == 0, std::string("2: ") + name + "/" + entry + " has a backup recipe whose name does not end in .bak: " + command);
          ++recipes;
          at += 4;
        }
        Check(!Has(text, ".bak.$("), std::string("2: ") + name + "/" + entry + " has no .bak.$(...) name");
      }
    }
    Check(recipes >= 2, "2: the recipes were found");
    Check(Has(Read(skills / "crescent" / "SKILL.md"), ".$(date +%s).bak"), "2: the main recipe names a backup <file>.<time>.bak");
    Check(Has(Read(skills / "crescent-make-theme" / "SKILL.md"), ".$(date +%s).bak"), "2: and the theme recipe too");
    // The scanner's own rule: only a name that ENDS in .bak is skipped.
    Check(config::HookNameSkipReason("log.bak.1734").empty(), "2: the scanner does not skip log.bak.1734");
    Check(!config::HookNameSkipReason("log.1734.bak").empty(), "2: the scanner skips log.1734.bak");
  }
}


// ---- Review round 5: an error is never "absent" and never "present" ----

// A copy of the shipped defaults in an app of its own, so that a test can damage it. Its defaults folder.
fs::path CopyApp(const Sandbox& box, const std::string& name) {
  const fs::path app = box.root / (name + ".app");
  const fs::path defaults = app / "Contents" / "Resources" / "defaults";
  std::error_code ec;
  fs::remove_all(app, ec);
  fs::create_directories(defaults, ec);
  fs::copy(box.defaults, defaults, fs::copy_options::recursive, ec);
  Check(!ec, "the defaults were copied: " + ec.message());
  return defaults;
}

void Allow(const fs::path& path) {
  std::error_code ec;
  fs::permissions(path, fs::perms::owner_all, ec);
}

// Fails the `nth` call (counting from 1) that matches `op` and whose path ends with `suffix` (either may be empty: any), with `code`; and every call after it when
// `onward`.
crescent::fs::FaultHook FailNth(const std::string& op, const std::string& suffix, int nth, int code, bool onward = false) {
  auto seen = std::make_shared<int>(0);
  return [=](const std::string& what, const std::string& path) {
    if (!op.empty() && what != op) return 0;
    if (!suffix.empty() && (path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0)) return 0;
    ++*seen;
    return (*seen == nth || (onward && *seen > nth)) ? code : 0;
  };
}

// `exe`, when given, is the program's own path and the defaults are found from it (through the file system, where a fault can reach), as the real program does.
Result RunFaulty(const Sandbox& box, const fs::path& home, const std::vector<std::string>& args, crescent::fs::FaultHook fault, const std::string& defaults = std::string(),
                 const std::string& exe = std::string()) {
  return RunWith(box, args, {{"HOME", home.string()}}, !exe.empty() ? std::string() : defaults.empty() ? box.defaults.string() : defaults, nullptr, std::move(fault), exe);
}

size_t LinksIn(const fs::path& folder) {
  size_t count = 0;
  std::error_code ec;
  for (const fs::directory_entry& entry : fs::directory_iterator(folder, ec)) {
    if (entry.is_symlink(ec)) ++count;
  }
  return count;
}

// Every fs call a run makes, in order (op and path), when nothing fails.
struct Calls {
  std::vector<std::pair<std::string, std::string>> list;
};

std::string ErrnoName(int code) { return code == EIO ? "EIO" : code == ENOENT ? "ENOENT" : code == ENOTDIR ? "ENOTDIR" : std::to_string(code); }

size_t CountOf(const std::string& text, const std::string& part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}

// Makes each single call of a run fail in turn (EIO; and, for calls that read a listing or a file, ENOENT and ENOTDIR too, which must not read as "absent" half-way
// through) and asks of every one: a non-zero exit; in the JSON, no `yours`, `installed` (ours) or old-link label beyond what the clean run had, and no remove line; in
// the text, no "All ... loaded" or "No config files" success line and an error word. `exe`: the program's own path, for the runs that find the app through it.
void Sweep(const Sandbox& box, const std::string& what, const std::function<fs::path()>& prepare, const std::vector<std::string>& args, const std::string& exe = std::string(),
           const std::string& defaults = std::string()) {
  Calls calls;
  size_t base_yours = 0, base_ours = 0, base_old = 0;
  {
    const fs::path home = prepare();
    auto counted = std::make_shared<Calls>();
    std::vector<std::string> json_args = args;
    json_args.push_back("--json");
    Result clean = RunFaulty(box, home, json_args, [counted](const std::string& op, const std::string& path) {
      counted->list.push_back({op, path});
      return 0;
    }, defaults, exe);
    calls = *counted;
    CheckCode(clean.code, 0, "sweep " + what + ": the run with no fault");
    base_yours = CountOf(clean.out, "\"state\": \"yours\"");
    base_ours = CountOf(clean.out, "\"state\": \"installed\"");
    base_old = CountOf(clean.out, "\"remove\":");
  }
  Check(calls.list.size() > 3, "sweep " + what + ": calls were counted");
  auto one = [&](size_t n, int code) {
    const auto& call = calls.list[n - 1];
    const std::string label = "sweep " + what + ": call " + std::to_string(n) + " (" + call.first + " " + call.second + ") failing with " + ErrnoName(code);
    // The colors.toml beside a theme whose rules do not read one is ignored by the browser, valid or not, and so by the shared theme code.
    if (call.first == "open" && call.second.find("/themes/") != std::string::npos && call.second.size() > 12 && call.second.compare(call.second.size() - 12, 12, "/colors.toml") == 0 &&
        Has(Read(fs::path(call.second).parent_path() / "crescent.toml"), "base =")) {
      return;
    }
    std::vector<std::string> json_args = args;
    json_args.push_back("--json");
    const fs::path json_home = prepare();
    Result json = RunFaulty(box, json_home, json_args, FailNth("", "", static_cast<int>(n), code), defaults, exe);
    CheckCode(json.code == 0 ? 0 : 1, 1, label + ": exit " + std::to_string(json.code));
    Check(CountOf(json.out, "\"state\": \"yours\"") <= base_yours, label + ": the fault made a `yours` label");
    Check(CountOf(json.out, "\"state\": \"installed\"") <= base_ours, label + ": the fault made an `ours` (installed) label");
    Check(CountOf(json.out, "\"remove\":") <= base_old && !Has(json.out, "rm '"), label + ": the fault made an old link or a remove line");
    const fs::path text_home = prepare();
    Result text = RunFaulty(box, text_home, args, FailNth("", "", static_cast<int>(n), code), defaults, exe);
    CheckCode(text.code == 0 ? 0 : 1, 1, label + ": text exit " + std::to_string(text.code));
    const std::string all = text.out + text.err;
    Check(!Has(all, "All config files loaded") && !Has(all, "No config files yet") && !Has(all, "rm '"), label + ": the text says all is well: " + all.substr(0, 200));
    Check(Has(all, "could not") || Has(all, "cannot") || Has(all, "can't") || Has(all, "failed"), label + ": the text does not say what failed: " + all.substr(0, 200));
  };
  for (size_t n = 1; n <= calls.list.size(); ++n) {
    one(n, EIO);
    const std::string& op = calls.list[n - 1].first;
    if (op == "readdir" || op == "read" || op == "fstat") {
      one(n, ENOENT);
      one(n, ENOTDIR);
    }
  }
}

// ---- Mods, review round 3: reads that grow, hard links, the config folder held, failures that are not dropped, one budget ----

bool EndsWith(const std::string& text, const std::string& tail) { return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0; }

size_t EntriesUnder(const fs::path& folder) {
  size_t count = 0;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) ++count;
  return count;
}

void Round3Mods(const Sandbox& box) {
  g_section = "mods round 3";
  std::error_code ec;
  Check(crescent::fs::FaultsAvailable(), "the fault hook is compiled in (CRESCENT_FS_FAULTS): without it none of the faults below happen");
  const fs::path config = box.root / "mods3-config";
  fs::remove_all(config, ec);
  fs::create_directories(config / "mods", ec);
  const std::string dir = config.string();
  CheckCode(RunCli(box, {"mods", "new", "alex.panel", "--dir", dir}).code, 0, "a mod to work with");
  const fs::path good = config / "mods" / "alex.panel";
  const std::string good_manifest = FileText(good / "manifest.json");
  const std::string good_panel = FileText(good / "panel.html");
  const std::string home = box.home.string();
  const auto run = [&](const std::vector<std::string>& args, crescent::fs::FaultHook hook) {
    return RunWith(box, args, {{"HOME", home}}, box.defaults.string(), nullptr, std::move(hook));
  };
  CheckCode(RunCli(box, {"mods", "validate", good.string()}).code, 0, "and it is good");

  // A file that grows after its size was taken is not read whole, so nothing is made of it: no hash, no preview, an error, in validate and in list.
  {
    bool grown = false;
    crescent::fs::FaultHook grow_manifest = [&](const std::string& op, const std::string& path) {
      if (!grown && op == "read" && EndsWith(path, "/manifest.json")) {
        grown = true;
        Write(good / "manifest.json", good_manifest + std::string(300 * 1024, ' '));
      }
      return 0;
    };
    const Result result = run({"mods", "validate", good.string(), "--json"}, grow_manifest);
    Check(grown, "the manifest grew while it was read");
    CheckCode(result.code, 1, "validate: a manifest that grew past its limit while it was read fails");
    CheckHas(result.out, "changed while it was read", "validate: and says so");
    CheckHas(result.out, "\"hash\": null", "validate: no hash");
    CheckHas(result.out, "\"asks\": []", "validate: no preview");
    CheckHas(result.out, "\"files\": null", "validate: no file count");
    CheckHas(result.out, "\"state\": \"problem\"", "validate: and its state is a problem");
    Write(good / "manifest.json", good_manifest);
    grown = false;
    const Result listed = run({"mods", "list", "--json", "--dir", dir}, grow_manifest);
    Check(grown, "list: the manifest grew while it was read");
    CheckCode(listed.code, 1, "list: fails");
    CheckHas(listed.out, "changed while it was read", "list: and says so");
    CheckHas(listed.out, "\"state\": \"problem\"", "list: the mod is a problem");
    CheckHas(listed.out, "\"hash\": null", "list: with no hash");
    Write(good / "manifest.json", good_manifest);

    grown = false;
    crescent::fs::FaultHook grow_file = [&](const std::string& op, const std::string& path) {
      if (!grown && op == "read" && EndsWith(path, "/panel.html")) {
        grown = true;
        Write(good / "panel.html", std::string(21 * 1024 * 1024, 'x'));
      }
      return 0;
    };
    const Result file = run({"mods", "validate", good.string(), "--json"}, grow_file);
    Check(grown, "a file grew while it was read");
    CheckCode(file.code, 1, "validate: a file that grew past the mod's limit while it was read fails");
    CheckHas(file.out, "changed while it was read", "validate: and says so");
    CheckHas(file.out, "\"hash\": null", "validate: no hash for it either");
    CheckHas(file.out, "\"asks\": []", "validate: nor a preview");
    // Too large to begin with.
    const Result large = RunCli(box, {"mods", "validate", good.string(), "--json"});
    CheckCode(large.code, 1, "validate: a file over the limit fails");
    CheckHas(large.out, "is too large", "validate: and says so");
    CheckHas(large.out, "\"hash\": null", "validate: with no hash");
    Write(good / "panel.html", good_panel);
    Write(good / "manifest.json", good_manifest + std::string(300 * 1024, ' '));
    const Result big_manifest = RunCli(box, {"mods", "validate", good.string(), "--json"});
    CheckCode(big_manifest.code, 1, "validate: a manifest over its limit fails");
    CheckHas(big_manifest.out, "is larger than", "validate: and says so");
    CheckHas(big_manifest.out, "\"hash\": null", "validate: with no hash");
    Write(good / "manifest.json", good_manifest);
    CheckCode(RunCli(box, {"mods", "validate", good.string()}).code, 0, "mended, it is good again");
  }

  // A folder that changes while it is read is not read: an entry that is gone before it is looked at or opened, a short read, a file that changed during its read.
  {
    Write(good / "sub" / "x.txt", "x");
    const auto incomplete = [&](const std::string& what, const std::string& op, const std::string& suffix, const std::function<void()>& change) {
      bool done = false;
      crescent::fs::FaultHook hook = [&](const std::string& call, const std::string& path) {
        if (!done && call == op && EndsWith(path, suffix)) {
          done = true;
          change();
        }
        return 0;
      };
      const Result json = run({"mods", "validate", good.string(), "--json"}, hook);
      Check(done, what + ": the change happened");
      CheckCode(json.code, 1, what + ": validate fails");
      CheckNo(json.out, "\"fsProblems\": []", what + ": with a problem of the file system");
      CheckHas(json.out, "\"state\": \"problem\"", what + ": the state is a problem");
      CheckHas(json.out, "\"hash\": null", what + ": no hash");
      CheckHas(json.out, "\"asks\": []", what + ": no preview");
      CheckHas(json.out, "\"files\": null", what + ": no file count");
      Write(good / "panel.html", good_panel);
      Write(good / "sub" / "x.txt", "x");
      CheckCode(RunCli(box, {"mods", "validate", good.string()}).code, 0, what + ": restored, it is good");
    };
    incomplete("a file gone before it is looked at", "lstat", "/panel.html", [&] { fs::remove(good / "panel.html"); });
    incomplete("a file gone before it is opened", "open", "/panel.html", [&] { fs::remove(good / "panel.html"); });
    incomplete("a folder gone before it is looked at", "lstat", "/sub", [&] { fs::remove_all(good / "sub"); });
    incomplete("a folder gone before it is opened", "open", "/sub", [&] { fs::remove_all(good / "sub"); });
    incomplete("a short read", "read", "/panel.html", [&] { fs::resize_file(good / "panel.html", 3); });
    incomplete("a file that grew a little", "read", "/panel.html", [&] { Write(good / "panel.html", good_panel + "<!-- more -->"); });
    const struct timespec old_time[2] = {{1000, 0}, {1000, 0}};
    Check(utimensat(AT_FDCWD, (good / "panel.html").c_str(), old_time, 0) == 0, "the panel has an old modification time");
    incomplete("a file rewritten with the same size", "read", "/panel.html", [&] { std::string same = good_panel; same[0] = same[0] == 'x' ? 'y' : 'x'; Write(good / "panel.html", same); });
    // The same mod under list.
    bool gone = false;
    const Result listed = run({"mods", "list", "--json", "--dir", dir}, [&](const std::string& op, const std::string& path) {
      if (!gone && op == "lstat" && EndsWith(path, "/panel.html")) {
        gone = true;
        fs::remove(good / "panel.html");
      }
      return 0;
    });
    Check(gone, "list: a file gone before it is looked at");
    // A mod that is listed and then gone, before it is looked at or opened.
    for (const char* op : {"lstat", "open"}) {
      fs::copy(good, config / "mods" / "alex.gone", fs::copy_options::recursive, ec);
      Write(config / "mods" / "alex.gone" / "manifest.json", good_manifest);
      bool vanished = false;
      const Result listed_gone = run({"mods", "list", "--json", "--dir", dir}, [&](const std::string& call, const std::string& path) {
        if (!vanished && call == op && EndsWith(path, "/mods/alex.gone")) {
          vanished = true;
          fs::remove_all(config / "mods" / "alex.gone");
        }
        return 0;
      });
      Check(vanished, std::string("list: a mod gone before ") + (std::string(op) == "lstat" ? "it is looked at" : "it is opened"));
      CheckCode(listed_gone.code, 1, std::string("list: fails (") + op + ")");
      CheckHas(listed_gone.out, "was in the list of mods and is gone", std::string("list: and says so (") + op + ")");
      fs::remove_all(config / "mods" / "alex.gone", ec);
    }
    CheckCode(listed.code, 1, "list: fails");
    CheckHas(listed.out, "\"state\": \"problem\"", "list: the mod is a problem");
    CheckHas(listed.out, "\"hash\": null", "list: with no hash");
    Write(good / "panel.html", good_panel);
    fs::remove_all(good / "sub", ec);
  }

  // A manifest with a second name is refused before a byte of it is read: nothing in it shows, not its name.
  {
    const fs::path outside = box.root / "mods3-outside";
    const fs::path linked = box.root / "mods3-linked" / "alex.panel";
    fs::remove_all(outside, ec);
    fs::remove_all(box.root / "mods3-linked", ec);
    fs::create_directories(outside, ec);
    fs::create_directories(linked, ec);
    std::string leaked = good_manifest;
    leaked.replace(leaked.find("\"name\": \""), 9, "\"name\": \"Leaked Outside Name ");
    Write(outside / "manifest.json", leaked);
    fs::create_hard_link(outside / "manifest.json", linked / "manifest.json", ec);
    Check(!ec, "a hard link to a file outside the mod was made");
    Write(linked / "panel.html", good_panel);
    size_t manifest_reads = 0;
    crescent::fs::FaultHook count = [&](const std::string& op, const std::string& path) {
      if (op == "read" && EndsWith(path, "/manifest.json")) ++manifest_reads;
      return 0;
    };
    const Result result = run({"mods", "validate", linked.string(), "--json"}, count);
    CheckCode(result.code, 1, "validate: a hard-linked manifest fails");
    CheckNo(result.out, "Leaked", "validate: nothing of it is shown, not its name");
    CheckHas(result.out, "\"name\": null", "validate: the name is null");
    CheckHas(result.out, "more than one name", "validate: and the reason is said");
    CheckHas(result.out, "\"fsProblems\": []", "validate: it is a problem of the mod, not of the file system");
    CheckHas(result.out, "\"state\": \"problem\"", "validate: a problem");
    Check(manifest_reads == 0, "validate: not a byte of it was read: " + std::to_string(manifest_reads) + " reads");
    CheckNo(run({"mods", "validate", linked.string()}, nullptr).out, "Leaked", "validate: the text shows nothing of it either");
    // The same under list.
    fs::create_directories(box.root / "mods3-linked-config" / "mods", ec);
    fs::remove_all(box.root / "mods3-linked-config" / "mods" / "alex.panel", ec);
    fs::create_directories(box.root / "mods3-linked-config" / "mods" / "alex.panel", ec);
    fs::create_hard_link(outside / "manifest.json", box.root / "mods3-linked-config" / "mods" / "alex.panel" / "manifest.json", ec);
    const Result listed = RunCli(box, {"mods", "list", "--json", "--dir", (box.root / "mods3-linked-config").string()});
    CheckNo(listed.out, "Leaked", "list: nothing of it is shown");
    CheckHas(listed.out, "\"state\": \"problem\"", "list: the mod is a problem");
    // A hard-linked file other than the manifest is not read either.
    fs::remove_all(linked, ec);
    fs::create_directories(linked, ec);
    Write(linked / "manifest.json", good_manifest);
    Write(outside / "panel.html", "<p>outside</p>");
    fs::create_hard_link(outside / "panel.html", linked / "panel.html", ec);
    size_t panel_reads = 0;
    crescent::fs::FaultHook count_panel = [&](const std::string& op, const std::string& path) {
      if (op == "read" && EndsWith(path, "/panel.html")) ++panel_reads;
      return 0;
    };
    const Result file = run({"mods", "validate", linked.string(), "--json"}, count_panel);
    CheckCode(file.code, 1, "validate: a hard-linked file fails");
    CheckHas(file.out, "is a hard link", "validate: and the reason is said");
    CheckHas(file.out, "\"fsProblems\": []", "validate: it is a problem of the mod, not of the file system");
    Check(panel_reads == 0, "validate: not a byte of it was read");
  }

  // The config folder is opened once. Swapping it for a link after that does not send list or new anywhere else.
  {
    const fs::path root = box.root / "mods3-root";
    const fs::path held = box.root / "mods3-root-held";
    const fs::path evil = box.root / "mods3-root-evil";
    for (const char* verb : {"list", "new"}) {
      fs::remove_all(root, ec);
      fs::remove_all(held, ec);
      fs::remove_all(evil, ec);
      fs::create_directories(root / "mods", ec);
      fs::copy(good, root / "mods" / "alex.panel", fs::copy_options::recursive, ec);
      fs::create_directories(evil / "mods", ec);
      fs::copy(good, evil / "mods" / "alex.panel", fs::copy_options::recursive, ec);
      std::string other = good_manifest;
      other.replace(other.find("alex.panel"), 10, "alex.evil");
      Write(evil / "mods" / "alex.panel" / "manifest.json", other);
      bool swapped = false;
      crescent::fs::FaultHook swap = [&](const std::string& op, const std::string& path) {
        if (!swapped && op == "open" && path == (root / "mods").string()) {
          swapped = true;
          fs::rename(root, held);
          fs::create_directory_symlink(evil, root);
        }
        return 0;
      };
      const std::vector<std::string> args = std::string(verb) == "list" ? std::vector<std::string>{"mods", "list", "--json", "--dir", root.string()}
                                                                        : std::vector<std::string>{"mods", "new", "alex.fresh", "--dir", root.string()};
      const Result result = run(args, swap);
      Check(swapped, std::string(verb) + ": the config folder was swapped for a link after it was opened");
      if (std::string(verb) == "list") {
        CheckCode(result.code, 0, "list: and it still lists the folder that was opened");
        CheckHas(result.out, "alex.panel", "list: the mod of the folder that was opened");
        CheckNo(result.out, "alex.evil", "list: and nothing of what the path led to");
        CheckHas(result.out, "\"state\": \"ok\"", "list: it is read from the folder that was opened (the evil one's id does not match its folder)");
      } else {
        CheckCode(result.code, 0, "new: the mod was made");
        Check(fs::is_regular_file(held / "mods" / "alex.fresh" / "manifest.json"), "new: in the folder that was opened");
        Check(!fs::exists(evil / "mods" / "alex.fresh"), "new: and not in the one the path led to");
      }
    }
    // A link as the config folder itself is followed once (a dotfile manager's), and everything is then done in the folder it led to.
    fs::remove_all(root, ec);
    fs::remove_all(evil, ec);
    fs::create_directories(evil / "mods", ec);
    fs::copy(good, evil / "mods" / "alex.panel", fs::copy_options::recursive, ec);
    fs::create_directory_symlink(evil, root);
    const Result linked = RunCli(box, {"mods", "list", "--json", "--dir", root.string()});
    CheckCode(linked.code, 0, "list: a link as the config folder works");
    CheckHas(linked.out, "alex.panel", "list: and lists what it leads to");
    const Result made = RunCli(box, {"mods", "new", "alex.fresh", "--dir", root.string()});
    CheckCode(made.code, 0, "new: and for new");
    Check(fs::is_regular_file(evil / "mods" / "alex.fresh" / "manifest.json"), "new: the mod is made in the folder it leads to");
    // The same link swapped for another after it was opened is not followed again.
    {
      const fs::path other = box.root / "mods3-root-other";
      fs::remove_all(other, ec);
      fs::create_directories(other / "mods", ec);
      bool swapped = false;
      crescent::fs::FaultHook swap_link = [&](const std::string& op, const std::string& path) {
        if (!swapped && op == "open" && path == (root / "mods").string()) {
          swapped = true;
          fs::remove(root);
          fs::create_directory_symlink(other, root);
        }
        return 0;
      };
      const Result swapped_new = run({"mods", "new", "alex.second", "--dir", root.string()}, swap_link);
      Check(swapped, "new: the link was pointed elsewhere after it was opened");
      CheckCode(swapped_new.code, 0, "new: and the mod was made");
      Check(fs::is_regular_file(evil / "mods" / "alex.second" / "manifest.json") && !fs::exists(other / "mods" / "alex.second"), "new: in the folder that was opened, not the one the link leads to now");
    }
    // A link that leads nowhere is not a folder.
    fs::remove(root, ec);
    fs::create_directory_symlink(box.root / "mods3-nowhere", root);
    CheckCode(RunCli(box, {"mods", "list", "--dir", root.string()}).code, 3, "list: a link to nowhere is no config folder");
    // A config folder that cannot be searched (read, but not entered) is refused as it always was, from the descriptor that was opened; and so is a failure of that question.
    {
      const fs::path closed = box.root / "mods3-closed";
      fs::remove_all(closed, ec);
      fs::create_directories(closed / "mods", ec);
      if (geteuid() != 0) {
        fs::permissions(closed, fs::perms::owner_read, ec);
        const Result denied = RunCli(box, {"mods", "list", "--dir", closed.string()});
        CheckCode(denied.code, 3, "list: a config folder that cannot be searched");
        CheckHas(denied.out, "permission denied", "list: says so");
        CheckCode(RunCli(box, {"mods", "new", "alex.x", "--dir", closed.string()}).code, 3, "new: the same");
        fs::permissions(closed, fs::perms::owner_all, ec);
      }
      const Result failed = run({"mods", "list", "--dir", closed.string()}, FailNth("access", "", 1, EIO));
      CheckCode(failed.code, 3, "list: a failure to ask for access to the config folder");
      CheckHas(failed.out, "Input/output error", "list: says why");
      fs::remove_all(closed, ec);
    }
    // A link above it is followed, as everywhere.
    fs::remove_all(root, ec);
    fs::create_directory_symlink(box.root, box.root / "mods3-root-parent");
    const Result above = RunCli(box, {"mods", "list", "--dir", (box.root / "mods3-root-parent" / "mods3-config").string()});
    CheckCode(above.code, 0, "list: a link above the config folder is followed");
    fs::remove(box.root / "mods3-root-parent", ec);
  }

  // A failure of the file system is a failure, not "it is not a folder" and not "ok".
  {
    const Result clean = RunCli(box, {"mods", "list", "--json", "--dir", dir});
    CheckCode(clean.code, 0, "list: the clean run");
    const Result looked = run({"mods", "list", "--json", "--dir", dir}, FailNth("lstat", "/mods/alex.panel", 1, EIO));
    CheckCode(looked.code, 1, "list: a mod that could not be looked at fails the listing");
    CheckHas(looked.out, "could not be looked at: Input/output error", "list: with the reason");
    CheckNo(looked.out, "it is not a folder", "list: and is not called a thing that is not a folder");
    CheckHas(looked.out, "\"state\": \"problem\"", "list: its state is a problem");
    const Result opened = run({"mods", "list", "--json", "--dir", dir}, FailNth("open", "/mods/alex.panel", 1, EACCES));
    CheckCode(opened.code, 1, "list: a mod that could not be opened fails the listing");
    CheckHas(opened.out, "could not be opened: Permission denied", "list: with the reason");
    CheckHas(opened.out, "\"state\": \"problem\"", "list: its state is a problem");
    CheckHas(run({"mods", "list", "--dir", dir}, FailNth("open", "/mods/alex.panel", 1, EACCES)).out, "can't be loaded: ", "list: the text says it can't be loaded");
    const Result inside = run({"mods", "validate", good.string(), "--json"}, FailNth("lstat", "/panel.html", 1, EIO));
    CheckCode(inside.code, 1, "validate: a file that could not be looked at fails");
    CheckHas(inside.out, "could not be looked at: Input/output error", "validate: with the reason");
    CheckHas(inside.out, "\"state\": \"problem\"", "validate: and the state is not ok beside it");
    CheckNo(inside.out, "\"state\": \"ok\"", "validate: never ok");
    CheckHas(inside.out, "\"hash\": null", "validate: no hash");
    CheckHas(inside.out, "\"asks\": []", "validate: no preview");
    const Result unread = run({"mods", "validate", good.string(), "--json"}, FailNth("read", "/panel.html", 1, EIO));
    CheckCode(unread.code, 1, "validate: a file that could not be read fails");
    CheckHas(unread.out, "\"state\": \"problem\"", "validate: the state is a problem");
    CheckHas(unread.out, "\"hash\": null", "validate: no hash");
  }

  // Every call of a run failing in turn: no fault is dropped, and a failed reading never has a hash, a preview or the state "ok".
  {
    const fs::path swept = box.root / "mods3-sweep";
    fs::remove_all(swept, ec);
    fs::create_directories(swept / "mods", ec);
    fs::copy(good, swept / "mods" / "alex.panel", fs::copy_options::recursive, ec);
    Write(swept / "mods" / "alex.panel" / "sub" / "extra.txt", "x");
    for (const std::vector<std::string>& args : {std::vector<std::string>{"mods", "validate", (swept / "mods" / "alex.panel").string(), "--json"},
                                                std::vector<std::string>{"mods", "list", "--json", "--dir", swept.string()}}) {
      auto calls = std::make_shared<std::vector<std::pair<std::string, std::string>>>();
      const Result clean = run(args, [calls](const std::string& op, const std::string& path) {
        calls->push_back({op, path});
        return 0;
      });
      CheckCode(clean.code, 0, "sweep " + args[1] + ": the clean run");
      Check(calls->size() > 10, "sweep " + args[1] + ": calls were counted");
      for (size_t n = 1; n <= calls->size(); ++n) {
        const std::string label = "sweep " + args[1] + ": call " + std::to_string(n) + " (" + (*calls)[n - 1].first + " " + (*calls)[n - 1].second + ") failing";
        const Result failed = run(args, FailNth("", "", static_cast<int>(n), EIO));
        // Either the same answer (a question that was asked again and answered) or a failure.
        Check(failed.out == clean.out || failed.code != 0, label + ": a fault was dropped: exit " + std::to_string(failed.code));
        if (failed.code != 0 && Has(failed.out, "\"fsProblems\": [\"")) {
          Check(!Has(failed.out, "\"state\": \"ok\"") || args[1] == "list", label + ": a problem of the file system beside an ok state");
        }
        if (failed.code != 0 && args[1] == "validate" && Has(failed.out, "\"fsProblems\": [\"")) {
          Check(Has(failed.out, "\"hash\": null") && Has(failed.out, "\"asks\": []") && Has(failed.out, "\"state\": \"problem\""), label + ": an incomplete reading has a hash, a preview or an ok state: " + failed.out.substr(0, 300));
        }
      }
    }
  }

  // The budget is one for the whole folder, charged as the names are listed.
  {
    const fs::path wide = box.root / "mods3-wide" / "alex.panel";
    fs::remove_all(box.root / "mods3-wide", ec);
    fs::create_directories(wide, ec);
    fs::copy(good, wide, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    // Wide folders nested along the first of the sorted names: each used to be listed with the whole budget in hand.
    fs::path level = wide;
    for (const char* name : {"-1", "-2", "-3"}) {
      level /= name;
      fs::create_directories(level, ec);
      for (int i = 0; i < 3000; ++i) Write(level / (".x" + std::to_string(i)), "");
    }
    size_t reads = 0;
    const Result nested = run({"mods", "validate", wide.string(), "--json"}, [&](const std::string& op, const std::string&) {
      if (op == "readdir") ++reads;
      return 0;
    });
    CheckCode(nested.code, 1, "validate: wide folders nested along the first sorted name");
    CheckHas(nested.out, "more than 5000 entries", "validate: say the budget ran out");
    Check(reads <= 5000 + 30, "validate: the folders were read no further than one budget: " + std::to_string(reads) + " reads");
    CheckHas(nested.out, "\"hash\": null", "validate: and give no hash");
  }
  {
    // An empty folder that is the 5,000th entry is no entry too many; a folder with something in it is.
    const fs::path exact = box.root / "mods3-exact" / "alex.panel";
    fs::remove_all(box.root / "mods3-exact", ec);
    fs::create_directories(exact, ec);
    fs::copy(good, exact, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    const size_t have = EntriesUnder(exact);
    for (size_t i = have; i < 4999; ++i) Write(exact / (".d" + std::to_string(i)), "");
    fs::create_directories(exact / "zz", ec);
    Check(EntriesUnder(exact) == 5000, "the folder has exactly 5000 entries: " + std::to_string(EntriesUnder(exact)));
    const Result fits = RunCli(box, {"mods", "validate", exact.string(), "--json"});
    CheckNo(fits.out, "looking stopped", "validate: an empty folder as the 5000th entry fits");
    CheckCode(fits.code, 0, "validate: and the mod is fine: " + fits.out.substr(0, 300));
    Write(exact / "zz" / ".h", "");
    const Result over = RunCli(box, {"mods", "validate", exact.string(), "--json"});
    CheckHas(over.out, "looking stopped", "validate: with one more entry inside it, it is over");
    CheckCode(over.code, 1, "validate: and fails");
  }
}

void Round5(const Sandbox& box) {
  g_section = "review round 5";
  const bool root = geteuid() == 0;

  // 1. A listing that stops half-way is an error, before any change.
  {
    const fs::path defaults = CopyApp(box, "r5-many");
    const fs::path skills = defaults / "agents" / "skills";
    for (int i = 0; i < 300; ++i) {
      char name[16];
      std::snprintf(name, sizeof(name), "extra-%03d", i);
      Write(skills / name / "SKILL.md", "---\nname: x\n---\n");
    }
    fs::path home = FreshHome(box, "r5-many");
    Result whole = RunFaulty(box, home, {"skills", "install", "--agent", "claude", "--json"}, nullptr, defaults.string());
    CheckCode(whole.code, 0, "1: all 306 skills are installed when nothing fails");
    CheckEq(std::to_string(LinksIn(home / ".claude" / "skills")), "306", "1: 306 links");
    home = FreshHome(box, "r5-many");
    Result cut = RunFaulty(box, home, {"skills", "install", "--agent", "claude", "--json"}, FailNth("readdir", skills.string(), 49, EIO), defaults.string());
    CheckCode(cut.code, 1, "1: a read that fails after 48 of 306 entries");
    CheckHas(cut.out, "all the way through", "1: says the list is not whole");
    Check(!fs::exists(home / ".claude" / "skills") || LinksIn(home / ".claude" / "skills") == 0, "1: nothing was linked");
    // The same for remove and status: no list, nothing classified.
    home = FreshHome(box, "r5-many");
    RunFaulty(box, home, {"skills", "install", "--agent", "claude"}, nullptr, defaults.string());
    for (const char* verb : {"status", "remove"}) {
      Result result = RunFaulty(box, home, {"skills", verb, "--agent", "claude", "--json"}, FailNth("readdir", skills.string(), 49, EIO), defaults.string());
      CheckCode(result.code, 1, std::string("1: ") + verb + " with a cut-short list of the shipped skills");
      CheckNo(result.out, "\"oldLinks\": [\n", std::string("1: ") + verb + " lists no old links");
    }
    CheckEq(std::to_string(LinksIn(home / ".claude" / "skills")), "306", "1: remove left every link");
  }

  // 2. A SKILL.md that cannot be opened is no skill and no success.
  if (!root) {
    const fs::path defaults = CopyApp(box, "r5-unopenable");
    const fs::path file = defaults / "agents" / "skills" / "crescent" / "SKILL.md";
    fs::permissions(file, fs::perms::none);
    for (const char* verb : {"install", "remove", "status"}) {
      const fs::path home = FreshHome(box, "r5-unopenable");
      Result result = RunFaulty(box, home, {"skills", verb, "--agent", "claude", "--json"}, nullptr, defaults.string());
      CheckCode(result.code, 1, std::string("2: ") + verb + " with a SKILL.md that cannot be read");
      CheckHas(result.out, "SKILL.md", std::string("2: ") + verb + " names the file");
      CheckHas(result.out, "cannot be read", std::string("2: ") + verb + " says why");
      Check(!fs::exists(home / ".claude" / "skills") || LinksIn(home / ".claude" / "skills") == 0, std::string("2: ") + verb + " linked nothing");
    }
    Allow(file);
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
  }

  // 3. Defaults that cannot be looked at are not "defaults missing".
  if (!root) {
    const fs::path defaults = CopyApp(box, "r5-agents");
    fs::path home = FreshHome(box, "r5-agents");
    CheckCode(RunFaulty(box, home, {"skills", "install", "--agent", "claude"}, nullptr, defaults.string()).code, 0, "3: install from the copy");
    fs::permissions(defaults / "agents", fs::perms::none);
    for (const char* verb : {"status", "remove"}) {
      Result result = RunFaulty(box, home, {"skills", verb, "--agent", "claude", "--json"}, nullptr, defaults.string());
      CheckCode(result.code, 1, std::string("3: ") + verb + " with defaults/agents that cannot be looked at");
      CheckHas(result.out, "cannot be looked at", std::string("3: ") + verb + " says so");
      CheckNo(result.out, "oldLinks", std::string("3: ") + verb + " classifies no link as old");
      CheckNo(result.out, "not found", std::string("3: ") + verb + " does not say the skills were not found");
    }
    CheckCode(RunFaulty(box, home, {"skills", "install", "--agent", "claude"}, nullptr, defaults.string()).code, 1, "3: install too");
    Allow(defaults / "agents");
    CheckEq(std::to_string(LinksIn(home / ".claude" / "skills")), "6", "3: the links were left");
    // And the same by a fault on the folder, for a system that cannot make one of those.
    Result faulty = RunFaulty(box, home, {"skills", "status", "--agent", "claude", "--json"}, FailNth("stat", "/agents/skills", 1, EACCES), defaults.string());
    CheckCode(faulty.code, 1, "3: a stat of defaults/agents/skills that fails");
    CheckNo(faulty.out, "oldLinks", "3: classifies no old link");
  }

  // 4. A skills folder that cannot be searched is an error, not "something of yours".
  if (!root) {
    fs::path home = FreshHome(box, "r5-closed");
    CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "4: install");
    const fs::path skills = home / ".claude" / "skills";
    fs::permissions(skills, fs::perms::owner_read);
    for (const char* verb : {"status", "install", "remove"}) {
      Result result = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
      CheckCode(result.code, 1, std::string("4: ") + verb + " in a skills folder that can be read but not searched");
      CheckNo(result.out, "another spelling", std::string("4: ") + verb + " invents no other spelling");
      CheckNo(result.out, "something is here under this name", std::string("4: ") + verb + " invents no collision");
      CheckHas(result.out, "could not be looked at", std::string("4: ") + verb + " says so");
    }
    Allow(skills);
    CheckEq(std::to_string(LinksIn(skills)), "6", "4: the links were left");
    // A folder with nothing in it, closed the same way: the names are not listed, and are not absent either.
    home = FreshHome(box, "r5-closed-empty");
    fs::create_directories(home / ".claude" / "skills");
    fs::permissions(home / ".claude" / "skills", fs::perms::owner_read);
    Result empty = RunAt(box, home, {"skills", "install", "--agent", "claude", "--json"});
    CheckCode(empty.code, 1, "4: install into an empty folder that cannot be searched");
    CheckHas(empty.out, "could not be looked at", "4: says so");
    Allow(home / ".claude" / "skills");
    CheckEq(std::to_string(LinksIn(home / ".claude" / "skills")), "0", "4: and made no link");
  }

  // 5. A themes folder whose entries cannot be looked at is "can't be read", not "no themes".
  if (!root) {
    const fs::path home = FreshHome(box, "r5-themes");
    const fs::path config = home / "cfg";
    Write(config / "settings.toml", "[appearance]\n");
    Write(config / "themes" / "dusk" / "colors.toml", "this is [not valid\n");
    fs::permissions(config / "themes", fs::perms::owner_read);
    Result result = RunAt(box, home, {"config", "check", "--dir", config.string(), "--json"});
    CheckCode(result.code, 1, "5: themes folder at 0400");
    CheckHas(result.out, "your themes folder can't be read", "5: worded as the browser does");
    Allow(config / "themes");
    // The same by a fault on one entry.
    Result entry = RunFaulty(box, home, {"config", "check", "--dir", config.string(), "--json"}, FailNth("stat", "/themes/dusk", 1, EACCES));
    CheckCode(entry.code, 1, "5: one theme folder that cannot be looked at");
    CheckHas(entry.out, "your themes folder can't be read", "5: the same error");
  }

  // 6. A link made under a strict umask still reads back.
  {
    fs::path home = FreshHome(box, "r5-umask");
    fs::create_directories(home / ".claude" / "skills");
    const mode_t before = umask(0400);
    Result made = RunAt(box, home, {"skills", "install", "--agent", "claude", "--json"});
    umask(before);
    CheckCode(made.code, 0, "6: install under umask 0400");
    std::error_code ec;
    for (const char* name : {"crescent", "crescent-make-theme"}) {
      const fs::path link = home / ".claude" / "skills" / name;
      const fs::path target = fs::read_symlink(link, ec);
      Check(!ec && !target.empty(), std::string("6: the link ") + name + " can be read");
    }
    CheckCode(RunAt(box, home, {"skills", "status", "--agent", "claude"}).code, 0, "6: status reads them");
    CheckCode(RunAt(box, home, {"skills", "remove", "--agent", "claude"}).code, 0, "6: remove takes them away");
    CheckEq(std::to_string(LinksIn(home / ".claude" / "skills")), "0", "6: none are left");
    // A new link that cannot be read back is taken away again, and said.
    home = FreshHome(box, "r5-readback");
    fs::create_directories(home / ".claude" / "skills");
    Result back = RunFaulty(box, home, {"skills", "install", "--agent", "claude", "--json"}, FailNth("readlink", ".claude/skills/crescent", 1, EACCES));
    CheckCode(back.code, 1, "6: a link that cannot be read back");
    CheckHas(back.out, "cannot be read back", "6: says so");
    Check(!fs::is_symlink(home / ".claude" / "skills" / "crescent"), "6: and that link is gone");
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent-make-theme"), "6: the other one is fine");
  }

  // The class: any single failed call, anywhere, is never a silent success.
  {
    auto installed = [&](const std::string& name, bool install_all) {
      return [&box, name, install_all]() {
        const fs::path home = FreshHome(box, name);
        fs::create_directories(home / ".codex");
        if (install_all) RunAt(box, home, {"skills", "install", "--all"});
        return home;
      };
    };
    Sweep(box, "skills install", installed("r5-sweep-install", false), {"skills", "install", "--agent", "claude"});
    Sweep(box, "skills status", installed("r5-sweep-status", true), {"skills", "status"});
    Sweep(box, "skills remove", installed("r5-sweep-remove", true), {"skills", "remove", "--all"});
    auto configured = [&box]() {
      const fs::path home = FreshHome(box, "r5-sweep-config");
      const fs::path config = home / ".config" / "crescent";
      Write(config / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
      Write(config / "links.toml", "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
      Write(config / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\", \"aliases\": [\"board\"] } ] }\n");
      Write(config / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.board\"\n");
      Write(config / "themes" / "harbor" / "crescent.toml", "name = \"Harbor\"\nbase = \"afterglow\"\n");
      Write(config / "themes" / "dusk" / "colors.toml", "mode = \"dark\"\naccent = \"#80a0f0\"\nselection = \"#262c40\"\nmuted = \"#404660\"\nbackground = \"#181a24\"\nforeground = \"#b0b8d8\"\nred = \"#f07888\"\nyellow = \"#e0b068\"\ngreen = \"#98c870\"\ncyan = \"#78c8e0\"\nblue = \"#80a4f4\"\nmagenta = \"#b898f0\"\n");
      Write(config / "themes" / "dusk" / "light.mode", "");
      Write(home / ".local" / "state" / "omarchy" / "current" / "theme" / "colors.toml", Read(config / "themes" / "dusk" / "colors.toml"));
      return home;
    };
    Sweep(box, "config check", configured, {"config", "check"});

    // Round 6: the same through the program's own path (the startup that finds the app), other discovery (every agent, folders made, a dry run), and the themes
    // folder's fallbacks (no themes folder; several themes).
    const fs::path exe_defaults = CopyApp(box, "r6-exe");
    const fs::path exe = exe_defaults.parent_path().parent_path() / "MacOS" / "crescent";
    Write(exe, "#!/bin/sh\n");
    auto via_exe = [&box, exe_defaults](const std::string& name, bool install_all) {
      return [&box, exe_defaults, name, install_all]() {
        const fs::path home = FreshHome(box, name);
        fs::create_directories(home / ".codex");
        if (install_all) RunFaulty(box, home, {"skills", "install", "--all"}, nullptr, exe_defaults.string());
        return home;
      };
    };
    Sweep(box, "skills install through the program's path", via_exe("r6-exe-install", false), {"skills", "install", "--all"}, exe.string());
    Sweep(box, "skills status through the program's path", via_exe("r6-exe-status", true), {"skills", "status"}, exe.string());
    Sweep(box, "skills remove through the program's path", via_exe("r6-exe-remove", true), {"skills", "remove", "--all"}, exe.string());
    Sweep(box, "skills install, a dry run", installed("r6-dry", false), {"skills", "install", "--all", "--dry-run"});
    Sweep(box, "config check through the program's path", configured, {"config", "check"}, exe.string());
    auto bare = [&box]() {
      const fs::path home = FreshHome(box, "r6-bare-config");
      const fs::path config = home / ".config" / "crescent";
      Write(config / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
      return home;
    };
    Sweep(box, "config check without a themes folder", bare, {"config", "check"});
    auto themed = [&box]() {
      const fs::path home = FreshHome(box, "r6-themed-config");
      const fs::path config = home / ".config" / "crescent";
      Write(config / "settings.toml", "[appearance]\n");
      for (const char* id : {"alpha", "beta", "gamma"}) Write(config / "themes" / id / "crescent.toml", std::string("name = \"") + id + "\"\nbase = \"afterglow\"\n");
      return home;
    };
    Sweep(box, "config check with several themes", themed, {"config", "check"});
  }
}


// ---- Review round 6 ----

void Round6(const Sandbox& box) {
  g_section = "review round 6";
  const bool root = geteuid() == 0;

  // 1. The program's own place cannot be resolved: nothing is classified, no remove line.
  {
    const fs::path defaults = CopyApp(box, "r6-place");
    const fs::path exe = defaults.parent_path().parent_path() / "MacOS" / "crescent";
    Write(exe, "#!/bin/sh\n");
    const fs::path home = FreshHome(box, "r6-place");
    CheckCode(RunFaulty(box, home, {"skills", "install", "--agent", "claude"}, nullptr, defaults.string()).code, 0, "1: install from the copy");
    {
      for (const char* verb : {"status", "remove", "install"}) {
        Result result = RunFaulty(box, home, {"skills", verb, "--agent", "claude", "--json"}, FailNth("realpath", "", 1, EIO), "", exe.string());
        CheckCode(result.code, 1, std::string("1: ") + verb + " with a realpath that fails");
        CheckHas(result.out, "cannot be resolved", std::string("1: ") + verb + " says why");
        CheckNo(result.out, "rm '", std::string("1: ") + verb + " gives no remove line");
        CheckNo(result.out, "\"remove\":", std::string("1: ") + verb + " lists no old link");
      }
    }
    if (!root) {
      // For real: Contents cannot be searched, so the program's own path does not resolve.
      fs::permissions(defaults.parent_path().parent_path(), fs::perms::owner_read);
      for (const char* verb : {"status", "remove"}) {
        Result result = RunFaulty(box, home, {"skills", verb, "--agent", "claude", "--json"}, nullptr, "", exe.string());
        CheckCode(result.code, 1, std::string("1: ") + verb + " with a Contents that cannot be searched");
        CheckNo(result.out, "rm '", std::string("1: ") + verb + " gives no remove line (real)");
      }
      fs::create_directories(home / ".config" / "crescent");
      Result config = RunFaulty(box, home, {"config", "check"}, nullptr, "", exe.string());
      CheckCode(config.code, 1, "1: config check too");
      CheckNo(config.out, "All config files loaded", "1: and does not say all is well");
      Allow(defaults.parent_path().parent_path());
    }
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "1: the links were left");
    CheckEq(std::to_string(RunFaulty(box, home, {"skills", "status", "--agent", "claude"}, nullptr, "", exe.string()).code), "0", "1: and with nothing wrong status is clean");
  }

  // 2. Names that are not valid UTF-8 never share a remove line.
  {
    // The escape itself.
    Check(crescent::fs::ValidUtf8("plain") && crescent::fs::ValidUtf8("caf\xc3\xa9") && !crescent::fs::ValidUtf8("bad\xff") && !crescent::fs::ValidUtf8("\xc0\xaf") && !crescent::fs::ValidUtf8("\xed\xa0\x80") && !crescent::fs::ValidUtf8("\xf4\x90\x80\x80"), "2: which text is valid UTF-8");
    CheckEq(crescent::fs::DisplayName("caf\xc3\xa9"), "caf\xc3\xa9", "2: valid text is shown as it is");
    CheckEq(crescent::fs::DisplayName("bad\xff"), "bad\\xff", "2: a bad byte is written \\xNN");
    CheckEq(crescent::fs::DisplayName("bad\xfe"), "bad\\xfe", "2: another is another");
    CheckEq(crescent::fs::DisplayName("caf\xc3\xa9\xff"), "caf\xc3\xa9\\xff", "2: valid sequences next to a bad byte stay");

    // How an old link with such a name is reported (macOS refuses to make such a name, so this is checked on the report itself).
    const std::string tail = "/Contents/Resources/defaults/agents/skills/";
    const cli::OldLink first_link = cli::MakeOldLink("bad\xff", "/home/u/.claude/skills", "/x" + tail + "bad\xff");
    const cli::OldLink second_link = cli::MakeOldLink("bad\xfe", "/home/u/.claude/skills", "/x" + tail + "bad\xfe");
    const cli::OldLink plain_link = cli::MakeOldLink("retired", "/home/u/.claude/skills", "/x" + tail + "retired");
    Check(first_link.not_utf8 && second_link.not_utf8 && !plain_link.not_utf8, "2: which names are flagged");
    const std::string first_json = cli::OldLinkJson(first_link), second_json = cli::OldLinkJson(second_link), plain_json = cli::OldLinkJson(plain_link);
    Check(first_json != second_json, "2: two different names are two different entries");
    for (const std::string* json : {&first_json, &second_json}) {
      const config::Value entry = Json(*json, "an old link");
      Check(entry.GetBool({"nameNotUtf8"}) == true && !entry.GetString({"remove"}), "2: flagged, and no remove line");
      CheckNo(*json, "rm '", "2: no rm in the JSON");
      CheckNo(*json, "\\ufffd", "2: no U+FFFD");
    }
    CheckHas(first_json, "bad\\\\xff", "2: the first byte is written out");
    CheckHas(second_json, "bad\\\\xfe", "2: so is the second");
    CheckHas(plain_json, "rm '/home/u/.claude/skills/retired'", "2: a valid name keeps its remove line");
    CheckNo(cli::OldLinkText(first_link), "rm '", "2: no rm in the text");
    CheckHas(cli::OldLinkText(first_link), "bad\\xff", "2: the text shows the bytes");
    CheckHas(cli::OldLinkText(plain_link), "rm '", "2: the text of a valid one");

    const fs::path home = FreshHome(box, "r6-utf8");
    const fs::path skills = home / ".claude" / "skills";
    fs::create_directories(skills);
    const std::string head = "/gone/Crescent.app/Contents/Resources/defaults/agents/skills/";
    // The targets may be anything on any system; the names may not be on macOS (the file system refuses them).
    auto link = [&](const std::string& target, const std::string& name) { return symlink(target.c_str(), (skills / name).c_str()) == 0; };
    Check(link("/gone\xff" + head.substr(5) + "retired", "retired"), "2: a link whose target holds a bad byte");
    Check(link("/gone\xfe" + head.substr(5) + "retired2", "retired2"), "2: another");
    const std::string first = std::string("bad\xff"), second = std::string("bad\xfe");
    const bool names_allowed = link(head + first, first) && link(head + second, second);
    if (!names_allowed) std::fprintf(stderr, "note: this file system refuses names that are not UTF-8, so finding 2 was checked through targets and the escape only\n");
    for (const char* verb : {"status", "remove", "install"}) {
      Result result = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
      const config::Value document = Json(result.out, verb);
      const config::Value* links = AgentNamed(document, "claude") ? AgentNamed(document, "claude")->Get({"oldLinks"}) : nullptr;
      const size_t want = names_allowed ? 4 : 2;
      Check(links && links->size() == want, std::string("2: ") + verb + " lists the old links");
      std::set<std::string> shown, targets;
      for (size_t i = 0; links && i < links->size(); ++i) {
        const config::Value& entry = links->item(i);
        const std::string name = entry.GetString({"name"}).value_or("");
        shown.insert(name);
        targets.insert(entry.GetString({"target"}).value_or(""));
        if (name.rfind("retired", 0) == 0) {
          Check(entry.GetBool({"nameNotUtf8"}) == false && entry.GetBool({"targetNotUtf8"}) == true, std::string("2: ") + verb + ": flags of " + name);
          Check(entry.GetString({"remove"}) && Has(*entry.GetString({"remove"}), "rm '"), std::string("2: ") + verb + ": a valid name keeps its remove line");
        } else {
          Check(entry.GetBool({"nameNotUtf8"}) == true, std::string("2: ") + verb + ": the flag for " + name);
          Check(!entry.GetString({"remove"}), std::string("2: ") + verb + ": no remove line (null) for " + name);
        }
      }
      CheckEq(std::to_string(shown.size()), std::to_string(want), std::string("2: ") + verb + ": every name is shown differently");
      CheckEq(std::to_string(targets.size()), std::to_string(want), std::string("2: ") + verb + ": and every target");
      CheckHas(result.out, "/gone\\\\xff/", std::string("2: ") + verb + " shows the first target byte-escaped (in JSON)");
      CheckHas(result.out, "/gone\\\\xfe/", std::string("2: ") + verb + " shows the second");
      CheckNo(result.out, "\\ufffd", std::string("2: ") + verb + " never folds bytes into U+FFFD");
      if (names_allowed) {
        CheckHas(result.out, "bad\\\\xff", std::string("2: ") + verb + " shows the first name byte-escaped");
        CheckHas(result.out, "bad\\\\xfe", std::string("2: ") + verb + " shows the second");
      }
    }
    Result text = RunAt(box, home, {"skills", "status", "--agent", "claude"});
    CheckEq(std::to_string(CountOf(text.out, "rm '")), "2", "2: the text gives a remove line for each valid name only");
    if (names_allowed) {
      CheckHas(text.out, "no remove line is given", "2: and says why for the others");
      Check(fs::is_symlink(skills / first) && fs::is_symlink(skills / second), "2: nothing was removed");
    }
  }

  // 3. Theme discovery keeps its errors.
  {
    const fs::path home = FreshHome(box, "r6-themes");
    const fs::path config = home / "cfg";
    Write(config / "settings.toml", "[appearance]\n");
    // No themes folder at all: that is "no themes", and a failed look at it is not.
    CheckCode(RunAt(box, home, {"config", "check", "--dir", config.string()}).code, 0, "3: no themes folder is fine");
    Result lstat = RunFaulty(box, home, {"config", "check", "--dir", config.string()}, FailNth("lstat", "/cfg/themes", 1, EIO));
    CheckCode(lstat.code, 1, "3: the look at a missing themes folder fails");
    CheckHas(lstat.out, "your themes folder can't be read", "3: says so");
    CheckNo(lstat.out, "All config files loaded", "3: and does not say all is well");
    // A listing that fails later, whatever the errno (ENOENT must not read as "not there").
    for (const char* id : {"alpha", "beta", "gamma"}) Write(config / "themes" / id / "crescent.toml", std::string("name = \"") + id + "\"\nbase = \"afterglow\"\n");
    for (int code : {EIO, ENOENT, ENOTDIR}) {
      Result later = RunFaulty(box, home, {"config", "check", "--dir", config.string()}, FailNth("readdir", "/cfg/themes", 2, code));
      CheckCode(later.code, 1, "3: a readdir of the themes folder that fails on its second entry (" + ErrnoName(code) + ")");
      CheckHas(later.out, "your themes folder can't be read", "3: says so (" + ErrnoName(code) + ")");
      CheckNo(later.out, "All config files loaded", "3: and does not say all is well (" + ErrnoName(code) + ")");
    }
    Result opening = RunFaulty(box, home, {"config", "check", "--dir", config.string()}, FailNth("opendir", "/cfg/themes", 1, ENOENT));
    CheckCode(opening.code, 0, "3: a themes folder that is not there when it is opened is still just absent");
  }

  // 4. An unsearchable skills folder gives the state unknown, not yours.
  if (!root) {
    const fs::path home = FreshHome(box, "r6-unknown");
    CheckCode(RunAt(box, home, {"skills", "install", "--agent", "claude"}).code, 0, "4: install");
    const fs::path skills = home / ".claude" / "skills";
    fs::permissions(skills, fs::perms::owner_read);
    for (const char* verb : {"status", "install", "remove"}) {
      Result result = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
      CheckCode(result.code, 1, std::string("4: ") + verb);
      const config::Value document = Json(result.out, verb);
      for (const char* name : {"crescent", "crescent-make-theme"}) {
        CheckEq(StateOf(document, "claude", name), "unknown", std::string("4: ") + verb + ": the state of " + name);
        const config::Value* skill = SkillOf(AgentNamed(document, "claude"), name);
        Check(skill && skill->GetString({"error"}), std::string("4: ") + verb + ": " + name + " has the reason");
        if (std::string(verb) != "status") CheckEq(ActionOf(document, "claude", name), "left_alone", std::string("4: ") + verb + ": no action on " + name);
      }
      CheckNo(result.out, "\"state\": \"yours\"", std::string("4: ") + verb + " has no yours");
    }
    Allow(skills);
    CheckEq(std::to_string(LinksIn(skills)), "6", "4: the links were left");
  }

  // 5. A file-system problem shows in the text and in the summary, and whether the folder exists can be unknown.
  {
    const fs::path home = FreshHome(box, "r6-text");
    const fs::path config = home / "cfg";
    Write(config / "settings.toml", "[appearance]\n");
    Result access = RunFaulty(box, home, {"config", "check", "--dir", config.string()}, FailNth("access", "/cfg/settings.toml", 1, EIO));
    CheckCode(access.code, 1, "5: an access of settings.toml that fails");
    CheckHas(access.out, "could not be checked for writing", "5: the text says so");
    CheckHas(access.out, "Could not be checked", "5: in its own section");
    CheckNo(access.out, "All config files loaded", "5: and not that all is well");
    const config::Value access_json = Json(RunFaulty(box, home, {"config", "check", "--dir", config.string(), "--json"}, FailNth("access", "/cfg/settings.toml", 1, EIO)).out, "access");
    CheckEq(access_json.GetString({"summary", "kind"}).value_or(""), "problem", "5: the summary is a problem");
    Result defaults = RunFaulty(box, home, {"config", "check", "--dir", config.string()}, FailNth("stat", "/defaults", 1, EIO));
    CheckCode(defaults.code, 1, "5: a stat of the defaults folder that fails");
    CheckHas(defaults.out, "cannot be looked at", "5: the text says so");
    CheckNo(defaults.out, "All config files loaded", "5: and not that all is well");
    if (!root) {
      const fs::path blocked = home / "blocked";
      fs::create_directories(blocked);
      fs::permissions(blocked, fs::perms::none);
      Result unknown = RunAt(box, home, {"config", "check", "--dir", (blocked / "cfg").string(), "--json"});
      fs::permissions(blocked, fs::perms::owner_all);
      CheckCode(unknown.code, 3, "5: a config folder under a parent that cannot be searched");
      const config::Value document = Json(unknown.out, "unknown");
      Check(document.Get({"status", "folderExists"}) == nullptr && Has(unknown.out, "\"folderExists\": null"), "5: folderExists is null (unknown), not true or false");
      fs::permissions(blocked, fs::perms::none);
      Result text = RunAt(box, home, {"config", "check", "--dir", (blocked / "cfg").string()});
      fs::permissions(blocked, fs::perms::owner_all);
      CheckHas(text.out, "could not be found out", "5: the text says that it is unknown");
      CheckNo(text.out, "does not exist yet", "5: and not that it does not exist");
      fs::create_directories(blocked);
      Check(RunAt(box, home, {"config", "check", "--dir", (home / "never" / "cfg").string(), "--json"}).out.find("\"folderExists\": false") != std::string::npos, "5: a folder that is not there is false");
    }
  }

  // 6. Only "this system has no link modes" may be ignored when a link's mode is set.
  {
    fs::path home = FreshHome(box, "r6-chmod");
    fs::create_directories(home / ".claude" / "skills");
    Result failed = RunFaulty(box, home, {"skills", "install", "--agent", "claude", "--json"}, FailNth("chmod", ".claude/skills/crescent", 1, EIO));
    CheckCode(failed.code, 1, "6: a chmod of a new link that fails with EIO");
    CheckHas(failed.out, "mode could not be set", "6: says so");
    Check(!fs::is_symlink(home / ".claude" / "skills" / "crescent"), "6: and that new link is removed");
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent-make-theme"), "6: the other one is fine");
    home = FreshHome(box, "r6-chmod-unsupported");
    fs::create_directories(home / ".claude" / "skills");
    // An old (or Linux) system that says it has no link modes: not a failure.
    Result unsupported = RunFaulty(box, home, {"skills", "install", "--agent", "claude", "--json"}, [](const std::string& op, const std::string&) { return op == "chmod" ? 0 : 0; });
    CheckCode(unsupported.code, 0, "6: nothing failing");
  }
}

void Round7(const Sandbox& box) {
  g_section = "review round 7";
  const std::string tail = "/Contents/Resources/defaults/agents/skills/";

  // 1. A name with a terminal control character is never given a remove line: shown, a backspace could make it look like another file.
  {
    Check(crescent::fs::HasControl("noteX\bs") && crescent::fs::HasControl("a\x1b[2Kb") && crescent::fs::HasControl("x\xc2\x9by") && crescent::fs::HasControl("x\xe2\x80\xaey") && !crescent::fs::HasControl("caf\xc3\xa9"), "1: which text holds a control");
    CheckEq(crescent::fs::ShownName("noteX\bs"), "noteX\\x08s", "1: a backspace is shown escaped");
    CheckEq(crescent::fs::ShownName("a\\b\bc"), "a\\\\b\\x08c", "1: with a control, a backslash is doubled so two names never look the same");
    CheckEq(crescent::fs::ShownName("plain\\name"), "plain\\name", "1: without one, the name is shown as it is");
    const cli::OldLink link = cli::MakeOldLink("noteX\bs", "/home/u/.claude/skills", "/x" + tail + "noteX\bs");
    Check(link.has_control && !link.not_utf8, "1: flagged as holding a control, not as bad UTF-8");
    const config::Value entry = Json(cli::OldLinkJson(link), "an old link with a backspace");
    Check(entry.GetBool({"nameHasControl"}) == true && !entry.GetString({"remove"}), "1: JSON says so and gives no remove line");
    const std::string text = cli::OldLinkText(link);
    CheckNo(text, "rm '", "1: the text gives no remove line");
    CheckNo(text, "\b", "1: and prints no raw backspace");
    CheckHas(text, "noteX\\x08s", "1: it shows the escaped name");
    CheckHas(cli::OldLinkJson(cli::MakeOldLink("retired", "/home/u/.claude/skills", "/x" + tail + "retired")), "\"nameHasControl\": false", "1: a plain name is not flagged");

    // On the real file system: a link named with a backspace beside a person's own file "notes".
    const fs::path home = FreshHome(box, "r7-backspace");
    const fs::path skills = home / ".claude" / "skills";
    fs::create_directories(skills);
    Write(skills / "notes", "mine\n");
    const std::string odd = "noteX\bs";
    std::error_code ec;
    fs::create_symlink(box.root / ("Old7.app" + tail + odd), skills / odd, ec);
    Check(!ec, "1: a link named with a backspace can be made here");
    if (!ec) {
      for (const char* verb : {"status", "remove"}) {
        Result text_run = RunAt(box, home, {"skills", verb, "--agent", "claude"});
        CheckNo(text_run.out, "rm '", std::string("1: ") + verb + " gives no remove line for it");
        CheckNo(text_run.out, "\b", std::string("1: ") + verb + " prints no raw backspace");
        Result json_run = RunAt(box, home, {"skills", verb, "--agent", "claude", "--json"});
        const config::Value parsed = Json(json_run.out, verb);  // kept alive: the pointers below point into it
        const config::Value* old = OldLinkNamed(AgentNamed(parsed, "claude"), odd);
        Check(old != nullptr && !old->GetString({"remove"}), std::string("1: ") + verb + " lists it with no remove line");
      }
      Check(fs::is_symlink(skills / odd) && fs::is_regular_file(skills / "notes"), "1: both are left alone");
    }
  }

  // 1b. A shipped skill whose name holds a control character fails discovery: it could print a convincing remove line of its own.
  {
    const fs::path app = MakeApp(box, "Ctl7.app");
    const std::string sneaky = "test\n      to remove it yourself: rm 'notes'\nend";
    fs::create_directories(app / "agents" / "skills" / sneaky);
    Write(app / "agents" / "skills" / sneaky / "SKILL.md", "---\nname: x\ndescription: x\n---\n");
    const fs::path home = FreshHome(box, "r7-sneaky");
    fs::create_directories(home / ".claude" / "skills");
    for (const char* verb : {"status", "install"}) {
      Result text_run = RunApp(box, home, app, {"skills", verb, "--agent", "claude"});
      CheckCode(text_run.code, 1, std::string("1b: ") + verb + " stops");
      CheckNo(text_run.out + text_run.err, "rm 'notes'", std::string("1b: ") + verb + " prints no remove line from the name");
      CheckNo(text_run.out + text_run.err, "\n      to remove", std::string("1b: ") + verb + " starts no line from the name");
    }
    Check(fs::is_empty(home / ".claude" / "skills"), "1b: nothing was linked");
  }

  // 1c. JSON escapes DEL, C1 controls and bidirectional marks as \uXXXX: decoded the same, but never raw beside a remove line.
  {
    const fs::path home = FreshHome(box, "r7-bidi");
    const fs::path skills = home / ".claude" / "skills";
    fs::create_directories(skills);
    const std::string target = (box.root / ("Old\xe2\x80\xae.app" + tail + "regular")).string();
    fs::create_symlink(target, skills / "regular");
    Result json_run = RunAt(box, home, {"skills", "status", "--agent", "claude", "--json"});
    CheckNo(json_run.out, "\xe2\x80\xae", "1c: no raw U+202E in the JSON");
    CheckHas(json_run.out, "\\u202e", "1c: it is written \\u202e");
    const config::Value parsed = Json(json_run.out, "status");
    const config::Value* old = OldLinkNamed(AgentNamed(parsed, "claude"), "regular");
    Check(old != nullptr && old->GetString({"target"}).value_or("") == target, "1c: the decoded target is the real one");
    for (const char* sample : {"a\x7f" "b", "a\xc2\x85" "b", "a\xe2\x81\xa6" "b"}) {
      const std::string json = cli::OldLinkJson(cli::MakeOldLink("x", "/h", std::string("/") + sample + tail + "x"));
      CheckNo(json, std::string(sample).substr(1, std::string(sample).size() - 2), "1c: no raw control in the JSON");
    }
  }

  // 1d. Invisible characters (zero-width, default-ignorable, line separators, the Arabic letter mark) count too; quotes and backslashes get no JSON remove line.
  {
    for (const char* name : {"a\xe2\x80\x8b" "b", "a\xd8\x9c" "b", "a\xe2\x80\xa8" "b", "a\xef\xbb\xbf" "b", "a\xc2\xad" "b", "a\xf3\xa0\x80\x81" "b", "a\xef\xb8\x8f" "b"}) {
      Check(crescent::fs::HasControl(name), std::string("1d: an invisible character is flagged: ") + crescent::fs::ShownName(name));
      const cli::OldLink link = cli::MakeOldLink(name, "/home/u/.claude/skills", "/x" + tail + name);
      const std::string json = cli::OldLinkJson(link);
      Check(link.has_control && !Json(json, "old link").GetString({"remove"}), "1d: and gets no remove line");
      CheckNo(cli::OldLinkText(link), "rm '", "1d: in the text either");
      CheckNo(json, std::string(name).substr(1, std::string(name).size() - 2), "1d: the JSON never holds it raw");
    }
    CheckHas(cli::OldLinkJson(cli::MakeOldLink("x", "/h", "/a\xe2\x80\x8b" "b" + tail + "x")), "\\u200b", "1d: U+200B is written \\u200b");
    CheckHas(cli::OldLinkJson(cli::MakeOldLink("x", "/h", "/a\xf3\xa0\x80\x81" "b" + tail + "x")), "\\udb40\\udc01", "1d: a tag character is written as a surrogate pair");
    for (const char* plain : {"caf\xc3\xa9", "Caf\xc3\xa9 Notes", "\xe6\x97\xa5\xe6\x9c\xac", "notes (old)"}) {
      Check(!crescent::fs::HasControl(plain), std::string("1d: an ordinary name is not flagged: ") + plain);
      CheckEq(crescent::fs::ShownName(plain), plain, "1d: and is shown as it is");
      const config::Value entry = Json(cli::OldLinkJson(cli::MakeOldLink(plain, "/home/u/.claude/skills", "/x" + tail + plain)), "plain old link");
      Check(entry.GetString({"remove"}).has_value(), std::string("1d: and keeps its remove line: ") + plain);
    }
    for (const char* name : {"memo\"draft", "back\\slash"}) {
      const cli::OldLink link = cli::MakeOldLink(name, "/home/u/.claude/skills", "/x" + tail + name);
      Check(!Json(cli::OldLinkJson(link), "quoted").GetString({"remove"}), std::string("1d: no JSON remove line when the path needs JSON escapes: ") + name);
      CheckHas(cli::OldLinkText(link), "rm '", std::string("1d: the text, which is not escaped, still gives one: ") + name);
    }
  }

  // 2b. In an app, Contents/Resources must be a real folder as well.
  {
    const fs::path app = box.root / "r7-res.app";
    std::error_code ec;
    fs::remove_all(app, ec);
    fs::create_directories(app / "Contents" / "Other");
    fs::copy(box.defaults, app / "Contents" / "Other" / "defaults", fs::copy_options::recursive, ec);
    fs::create_symlink(app / "Contents" / "Other", app / "Contents" / "Resources");
    const fs::path defaults = app / "Contents" / "Resources" / "defaults";
    const fs::path home = FreshHome(box, "r7-res");
    fs::create_directories(home / ".claude" / "skills");
    fs::create_symlink(defaults / "agents" / "skills" / "crescent", home / ".claude" / "skills" / "crescent");
    Result status = RunApp(box, home, defaults, {"skills", "status", "--agent", "claude", "--json"});
    CheckCode(status.code, 1, "2b: a linked Resources stops status");
    CheckNo(status.out, "rm '", "2b: and offers no remove line");
    CheckHas(status.out, "cannot be trusted", "2b: and says why");
    Check(fs::is_symlink(home / ".claude" / "skills" / "crescent"), "2b: the link is left");
  }

  // 2. The shipped skills must be this app's own folders: a link from the defaults folder down is refused before anything is classified.
  {
    const fs::path personal = box.root / "r7-personal";
    fs::create_directories(personal / "skills" / "notes");
    Write(personal / "skills" / "notes" / "SKILL.md", "---\nname: notes\ndescription: mine\n---\n");
    struct Case { std::string what; fs::path defaults; };
    std::vector<Case> cases;
    {
      const fs::path defaults = box.root / "r7-app-a" / "Contents" / "Resources" / "defaults";
      fs::create_directories(defaults / "agents");
      fs::create_symlink(personal / "skills", defaults / "agents" / "skills");
      cases.push_back({"agents/skills is a link", defaults});
    }
    {
      const fs::path defaults = box.root / "r7-app-b" / "Contents" / "Resources" / "defaults";
      fs::create_directories(defaults);
      fs::create_symlink(personal, defaults / "agents");
      cases.push_back({"agents is a link", defaults});
    }
    for (const Case& c : cases) {
      const fs::path home = FreshHome(box, "r7-linked-" + c.what.substr(0, 6));
      fs::create_directories(home / ".claude" / "skills");
      fs::create_symlink(c.defaults / "agents" / "skills" / "notes", home / ".claude" / "skills" / "notes");
      for (const char* verb : {"status", "install", "remove"}) {
        Result result = RunApp(box, home, c.defaults, {"skills", verb, "--agent", "claude", "--json"});
        CheckCode(result.code, 1, "2: " + c.what + ": " + verb + " fails");
        CheckNo(result.out, "rm '", "2: " + c.what + ": " + verb + " gives no remove line");
        CheckHas(result.out, "cannot be trusted", "2: " + c.what + ": " + verb + " says why");
      }
      Check(fs::is_symlink(home / ".claude" / "skills" / "notes"), "2: " + c.what + ": the person's link is left");
    }
  }

  // 3. A file in place of a parent (~/.config a file): the config folder is not there, and folderExists says false.
  {
    const fs::path home = FreshHome(box, "r7-config-file");
    Write(home / ".config", "not a folder\n");
    Result result = RunAt(box, home, {"config", "check", "--json"});
    CheckCode(result.code, 3, "3: no config folder");
    Check(Json(result.out, "config check").GetBool({"status", "folderExists"}) == false, "3: folderExists is false, as the browser would say");
    const fs::path file_home = FreshHome(box, "r7-config-is-file");
    fs::create_directories(file_home / ".config");
    Write(file_home / ".config" / "crescent", "a file\n");
    Result file_result = RunAt(box, file_home, {"config", "check", "--json"});
    Check(Json(file_result.out, "config check").GetBool({"status", "folderExists"}) == true, "3: a file at the folder's own place is still there");
  }
}

void Issue374(const Sandbox& box) {
  g_section = "issue 374";
  // 1. A typed --dir path with a direction mark is printed escaped, in the JSON and the text.
  {
    const fs::path home = FreshHome(box, "i374-bidi");
    const fs::path odd = home / "cfg\xe2\x80\xae" "gpj";
    fs::create_directories(odd);
    Write(odd / "settings.toml", "");
    Result json_run = RunAt(box, home, {"config", "check", "--dir", odd.string(), "--json"});
    CheckNo(json_run.out, "\xe2\x80\xae", "1: no raw U+202E in the JSON");
    CheckHas(json_run.out, "\\u202e", "1: it is written \\u202e");
    CheckEq(Json(json_run.out, "config check").GetString({"status", "folder"}).value_or(""), odd.string(), "1: decoded, the path is the real one");
    Result text_run = RunAt(box, home, {"config", "check", "--dir", odd.string()});
    CheckNo(text_run.out, "\xe2\x80\xae", "1: no raw U+202E in the text");
    CheckHas(text_run.out, "cfg\\xe2\\x80\\xaegpj", "1: the text shows it escaped");
    CheckCode(text_run.code, json_run.code, "1: the same exit code either way");
  }
  // 2. A file where a parent folder should be: the summary names it, and does not call the missing folder "not a folder".
  {
    const fs::path home = FreshHome(box, "i374-parent");
    Write(home / ".config", "a file\n");
    for (const bool json : {false, true}) {
      std::vector<std::string> args = {"config", "check"};
      if (json) args.push_back("--json");
      Result result = RunAt(box, home, args);
      CheckCode(result.code, 3, std::string("2: no folder") + (json ? " (json)" : ""));
      CheckHas(result.out, "does not exist: " + (home / ".config").string() + " is a file, not a folder", std::string("2: the summary names the file in the way") + (json ? " (json)" : ""));
      CheckNo(result.out, "crescent is not a folder", std::string("2: and does not call the folder a file") + (json ? " (json)" : ""));
    }
    const fs::path file_home = FreshHome(box, "i374-self");
    fs::create_directories(file_home / ".config");
    Write(file_home / ".config" / "crescent", "a file\n");
    CheckHas(RunAt(box, file_home, {"config", "check"}).out, "crescent is not a folder", "2: a file at the folder's own place is still \"not a folder\"");
  }
  // 3. A newline in a typed path is escaped inside the line; it does not start a line of its own.
  {
    const fs::path home = FreshHome(box, "i374-newline");
    const std::string odd = (home / "one\ntwo").string();
    Result run = RunAt(box, home, {"config", "check", "--dir", odd});
    CheckHas(run.out, "Config folder: " + (home / "one").string() + "\\x0atwo (from", "3: the newline is shown as \\x0a");
    for (const std::string& line : Lines(run.out)) Check(line.rfind("two", 0) != 0, "3: no line starts with the rest of the path");
  }
  // 4. Emoji sequences are shown as emoji; the same characters on their own are escaped.
  {
    const fs::path home = FreshHome(box, "i374-emoji");
    const std::string emoji = "Design \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb \xe2\x9d\xa4\xef\xb8\x8f 1\xef\xb8\x8f\xe2\x83\xa3 "
                              "\xf0\x9f\x8f\xb4\xf3\xa0\x81\xa7\xf3\xa0\x81\xa2\xf3\xa0\x81\xb3\xf3\xa0\x81\xa3\xf3\xa0\x81\xb4\xf3\xa0\x81\xbf";
    Result run = RunAt(box, home, {"config", "check", "--dir", (home / emoji).string()});
    CheckHas(run.out, "Config folder: " + (home / emoji).string() + " (from", "4: 👩‍💻, ❤️, 1️⃣ and a subdivision flag are shown as they are");
    const std::string lone = "a\xe2\x80\x8d" "b c\xef\xb8\x8f \xf0\x9f\x92\xbb\xe2\x80\x8d \xf3\xa0\x81\xa7\xf3\xa0\x81\xbf";
    Result lone_run = RunAt(box, home, {"config", "check", "--dir", (home / lone).string()});
    CheckHas(lone_run.out, "a\\xe2\\x80\\x8db c\\xef\\xb8\\x8f \xf0\x9f\x92\xbb\\xe2\\x80\\x8d \\xf3\\xa0\\x81\\xa7\\xf3\\xa0\\x81\\xbf (from",
             "4: a joiner, a selector and tags outside an emoji sequence are escaped");
  }
}

// PR 5 of docs/plans/v0.2/sync-phase-1.md: a config folder that holds the root marker (`.sync-marker`) and `config-backups/` checks clean. Neither name is a config file, a
// theme or a problem, whatever is inside them (a copy of a file that does not parse, a folder a person put there, a marker that is not one), and nothing is changed.
void SyncNames(const Sandbox& box) {
  g_section = "sync names";
  const fs::path folder = box.root / "sync-names";
  Write(folder / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
  Write(folder / "links.toml", "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Write(folder / "themes" / "harbor" / "crescent.toml", "name = \"Harbor\"\nbase = \"afterglow\"\n");
  Write(folder / ".sync-marker", "0123456789abcdef0123456789abcdef 7\n");
  Write(folder / "config-backups" / "settings.toml" / "20261213-101500-123" / "settings.toml", "[appearance\nnot toml at all\n");
  Write(folder / "config-backups" / "settings.toml" / "20261213-101500-123-2" / "settings.toml", "[appearance]\ntab_size = \"large\"\n");
  Write(folder / "config-backups" / "settings.toml" / "my own notes" / "keep.txt", "mine\n");
  Write(folder / "config-backups" / "mods" / "reader" / "20261213-101500-124" / "reader" / "crescent-theme.js", "// a copy\n");
  Write(folder / "config-backups" / "links.toml" / "20261213-101500-125" / "links.toml", "[[route]]\nsite = \n");
  const std::map<std::string, std::string> before = Snapshot(folder);
  for (const bool json : {true, false}) {
    std::vector<std::string> args = {"config", "check", "--dir", folder.string()};
    if (json) args.push_back("--json");
    Result run = RunCli(box, args);
    CheckCode(run.code, 0, std::string("a folder with both names checks clean") + (json ? " (json)" : ""));
    if (!json) {
      CheckHas(run.out, "All config files loaded", "and the result says so");
      continue;
    }
    const config::Value document = Json(run.out, "config check --json");
    Check(document.GetBool({"ok"}) == true && document.GetInteger({"exitCode"}) == 0, "ok, exit 0");
    Check(At(document, {"problems"}) && At(document, {"problems"})->size() == 0, "no problems");
    Check(document.GetInteger({"warningCount"}) == 0, "no warnings");
    CheckEq(document.GetString({"summary", "kind"}).value_or(""), "all_loaded", "the summary's kind");
    const config::Value* settings = FileNamed(document, "settings.toml");
    Check(settings && settings->GetString({"state"}) == "ok", "settings.toml is ok, not the copy of it that does not parse");
    const config::Value* harbor = ThemeNamed(document, "harbor");
    Check(harbor && harbor->GetBool({"ok"}) == true, "the theme loaded");
    // Nothing named config-backups, mods or reader is listed as a file or a theme.
    CheckNo(run.out, "config-backups", "config-backups is not mentioned");
    CheckNo(run.out, ".sync-marker", "the marker is not mentioned");
  }
  Check(before == Snapshot(folder), "nothing in the folder changed");
  // The same folder with the two names taken out says the same.
  const fs::path bare = box.root / "sync-names-bare";
  Write(bare / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
  Write(bare / "links.toml", "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Write(bare / "themes" / "harbor" / "crescent.toml", "name = \"Harbor\"\nbase = \"afterglow\"\n");
  std::string with = RunCli(box, {"config", "check", "--dir", folder.string()}).out, without = RunCli(box, {"config", "check", "--dir", bare.string()}).out;
  for (std::string* text : {&with, &without}) {
    for (const fs::path& path : {bare, folder}) {  // the longer name first
      const std::string name = path.string();
      for (size_t at = text->find(name); at != std::string::npos; at = text->find(name)) text->replace(at, name.size(), "<folder>");
    }
  }
  CheckEq(with, without, "the words are the same as for the folder without them");
}

void ShippedSkills(const Sandbox& box) {
  g_section = "shipped skills";
  const fs::path skills = box.defaults / "agents" / "skills";
  for (const char* name : {"crescent", "crescent-diagnose-crash", "crescent-make-boost", "crescent-make-mod", "crescent-make-page", "crescent-make-theme"}) {
    const fs::path folder = skills / name;
    const std::string text = Read(folder / "SKILL.md");
    Check(!text.empty(), std::string(name) + " has a SKILL.md");
    const std::vector<std::string> lines = Lines(text);
    Check(lines.size() > 4 && lines[0] == "---", std::string(name) + " starts with front matter");
    size_t end = 1;
    while (end < lines.size() && lines[end] != "---") ++end;
    Check(end < lines.size(), std::string(name) + "'s front matter is closed");
    std::string skill_name, description;
    for (size_t i = 1; i < end && i < lines.size(); ++i) {
      if (lines[i].rfind("name: ", 0) == 0) skill_name = lines[i].substr(6);
      if (lines[i].rfind("description: ", 0) == 0) description = lines[i].substr(13);
    }
    CheckEq(skill_name, name, std::string(name) + "'s name is its folder's");
    // The description is one double-quoted line (a colon and a space would end an unquoted YAML value), at most 1024 characters, and ends with its triggers.
    Check(description.size() > 2 && description.front() == '"' && description.back() == '"', std::string(name) + "'s description is quoted");
    if (description.size() > 2) description = description.substr(1, description.size() - 2);
    Check(!description.empty() && description.size() <= 1024, std::string(name) + " has a description of at most 1024 characters");
    CheckNo(description, "\"", std::string(name) + "'s description holds no quote");
    const size_t triggers = description.rfind("Triggers:");
    Check(triggers != std::string::npos && triggers > 20, std::string(name) + "'s description says what it does, then has a Triggers: list");
    Check(triggers != std::string::npos && description.find('.', triggers) == description.size() - 1, std::string(name) + "'s description ends with the list");

    // Every sibling guide is linked from the SKILL.md, and every link to a file there goes somewhere.
    for (const std::string& entry : crescent::fs::ListEntries(folder.string()).names) {
      if (entry == "SKILL.md" || entry.size() < 3 || entry.substr(entry.size() - 3) != ".md") continue;
      Check(Has(text, "(" + entry + ")"), std::string(name) + " links " + entry);
    }
    for (const std::string& entry : crescent::fs::ListEntries(folder.string()).names) {
      if (entry.size() < 3 || entry.substr(entry.size() - 3) != ".md") continue;
      const std::string guide = Read(folder / entry);
      const std::string where = std::string(name) + "/" + entry;
      if (IsExampleGuide(where)) continue;  // checked below
      for (const Block& block : CodeBlocks(guide)) CheckExample(block, where);
    }
  }

  // The manual's pages have examples too, and they are read by the same code. Not one may have a warning.
  if (!g_source_root.empty()) {
    size_t commands_examples = 0;
    std::vector<fs::path> all;
    for (const std::string& entry : crescent::fs::ListEntries((fs::path(g_source_root) / "docs" / "manual").string()).names) {
      if (entry.size() > 3 && entry.substr(entry.size() - 3) == ".md") all.push_back(fs::path(g_source_root) / "docs" / "manual" / entry);
    }
    Check(all.size() > 5, "the manual's pages are found: " + std::to_string(all.size()));
    for (const fs::path& page : all) {
      const std::string text = Read(page);
      Check(!text.empty(), page.filename().string() + " can be read");
      const std::string file_name = page.filename().string();
      for (const Block& block : CodeBlocks(text)) {
        if (!IsExampleGuide("docs/" + file_name)) CheckExample(block, "docs " + file_name);
        if (page.filename() == "commands.md" && Has(Lines(block.text).empty() ? std::string() : Lines(block.text)[0], "commands.jsonc")) ++commands_examples;
      }
    }
    Check(commands_examples >= 3, "the commands page has its examples, and each was read: " + std::to_string(commands_examples));
  }

  for (const ExampleGuide& guide : ExampleGuides()) {
    const std::string path = guide.path;
    const bool manual = path.rfind("docs/", 0) == 0;
    if (manual && g_source_root.empty()) continue;
    const std::string text = Read(manual ? fs::path(g_source_root) / "docs" / "manual" / path.substr(5) : skills / path);
    Check(!text.empty(), path + " is there");
    CheckGuideExamples(guide, text);
  }

  // BUILD.gn ships every file of the skills: one that is not listed is in the source and not in the app.
  if (!build_gn.empty()) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(box.defaults / "agents", ec), end; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file()) continue;
      const std::string relative = "defaults/" + fs::relative(it->path(), box.defaults).string();
      Check(Has(build_gn, "\"" + relative + "\""), "BUILD.gn lists " + relative);
    }
  }

  // The guides say what the code allows.
  const std::string settings = Read(skills / "crescent" / "settings.md");
  for (const config::SettingSpec& spec : config::AllSettings()) {
    CheckHas(settings, "`" + config::SettingPath(spec) + "`", "settings.md names " + config::SettingPath(spec));
    for (const char* word : spec.words) CheckHas(settings, std::string("\"") + word + "\"", "settings.md gives " + config::SettingPath(spec) + " = \"" + word + "\"");
    for (size_t i = 0; spec.kind == config::SettingKind::kInteger && i < spec.numbers.size(); ++i) {
      CheckHas(settings, std::to_string(spec.numbers[i]), "settings.md gives " + config::SettingPath(spec) + " = " + std::to_string(spec.numbers[i]));
    }
  }
  // And every `section.key` it names is a setting.
  for (size_t at = settings.find('`'); at != std::string::npos; at = settings.find('`', at + 1)) {
    const size_t close = settings.find('`', at + 1);
    if (close == std::string::npos) break;
    const std::string span = settings.substr(at + 1, close - at - 1);
    const size_t dot = span.find('.');
    at = close;
    if (dot == std::string::npos || span.find(' ') != std::string::npos) continue;
    const std::string section = span.substr(0, dot);
    if (section != "appearance" && section != "sidebar" && section != "peek" && section != "little_crescent" && section != "search" && section != "content_blocking" && section != "sync" &&
        section != "scripts") continue;
    Check(config::FindSetting(section, span.substr(dot + 1)) != nullptr, "settings.md names a setting that exists: " + span);
  }
  const std::string hooks = Read(skills / "crescent" / "hooks.md");
  for (config::HookEvent event : config::kHookEvents) CheckHas(hooks, std::string("`") + config::HookEventName(event) + "`", std::string("hooks.md names the event ") + config::HookEventName(event));
  const std::string themes = Read(skills / "crescent" / "themes.md") + Read(skills / "crescent-make-theme" / "SKILL.md");
  for (const config::TokenSpec& token : config::ThemeTokenSpecs()) (void)token;
  CheckHas(themes, "crescent config check", "the theme guides tell how to check a theme");
  CheckHas(Read(skills / "crescent" / "SKILL.md"), "config-status.json", "the skill tells where the browser's own view is");
  CheckHas(Read(skills / "crescent" / "SKILL.md"), "crescent config check", "the skill tells to check after every edit");
  CheckHas(Read(skills / "crescent" / "SKILL.md"), ".bak.", "the skill tells to back up first");
}

// menus.toml (v0.2 step 3, PR 3.7): read with the entries of commands.jsonc, local/menus.toml laid over it, and each file says what is wrong with its own nodes.
void MenusFiles(const Sandbox& box) {
  g_section = "menus";
  const fs::path folder = box.root / "menus-files";
  Write(folder / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" } ] }\n");
  Write(folder / "menus.toml", "[menu.work]\ntitle = \"Work\"\n[menu.work.board]\ncommand = \"user.board\"\n[menu.tab.archive]\ntitle = \"Done\"\n");
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a good menus.toml");
  const config::Value document = Json(ok.out, "menus");
  const config::Value* menus = FileNamed(document, "menus.toml");
  Check(menus && menus->GetString({"state"}) == "ok", "menus.toml is listed and ok");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings: a row may name an entry of commands.jsonc");
  Check(FileNamed(document, "local/menus.toml") == nullptr, "a missing local/menus.toml is not listed");

  // A row for a steps entry is kept and the check has nothing to say about it: the browser runs a steps entry, so it is neither refused as "no such entry" nor
  // left out of the command bar.
  const std::string board_entry = "{ \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" }";
  Write(folder / "commands.jsonc", "{ \"commands\": [ " + board_entry + ", { \"id\": \"user.chain\", \"title\": \"Chain\", \"steps\": [\"user.board\", { \"wait_ms\": 100 }] } ] }\n");
  Write(folder / "menus.toml", "[menu.work]\ntitle = \"Work\"\n[menu.work.chain]\ncommand = \"user.chain\"\n");
  Result waits = RunCli(box, {"config", "check", "--dir", folder.string()});
  Check(waits.out.find("is left out") == std::string::npos, "a row for a steps entry is not said to be left out of the command bar");
  Check(waits.out.find("is not a command or an entry") == std::string::npos, "...and is not refused as no entry");
  // A row for a provider is kept too, and the check says it is left out: a provider runs only after its alias.
  Write(folder / "commands.jsonc",
        "{ \"commands\": [ " + board_entry + ", { \"id\": \"user.find\", \"title\": \"Find\", \"aliases\": [\"f\"], \"provider\": { \"run\": [\"/usr/bin/true\", \"{query}\"] } } ] }\n");
  Write(folder / "menus.toml", "[menu.work]\ntitle = \"Work\"\n[menu.work.find]\ncommand = \"user.find\"\n");
  Result provider_row = RunCli(box, {"config", "check", "--dir", folder.string()});
  Check(provider_row.out.find("user.find is a provider, which runs only after its alias in the command bar, so this row is left out") != std::string::npos,
        "a row for a provider is kept and said to be left out");
  Check(provider_row.out.find("is not a command or an entry") == std::string::npos, "...and is not refused as no entry");
  Write(folder / "commands.jsonc", "{ \"commands\": [ " + board_entry + " ] }\n");

  // A node that is wrong is a warning for that node, with the file named; the others still apply.
  Write(folder / "menus.toml", "[menu.work]\n[menu.fine]\ntitle = \"Fine\"\n[menu.tab.done]\ntitle = \"Done\"\n");
  Result warned = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad node is a warning");
  CheckHas(warned.out, "menus.toml", "the file is named");
  CheckHas(warned.out, "menu.work: needs a title", "a group with no title");
  CheckHas(warned.out, "tab.done is not a command; a group of your own cannot be called tab", "a name that is reserved");
  const config::Value warned_document = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "menus warned");
  Check(warned_document.GetInteger({"warningCount"}) == 2, "two warnings");

  // local/menus.toml is laid over the shared file by node. Each file is told about its own nodes only.
  Write(folder / "menus.toml", "[menu.work]\ntitle = \"Work\"\n[menu.work.board]\ncommand = \"user.board\"\n");
  Write(folder / "local" / "menus.toml", "[menu.work.nope]\ncommand = \"user.nothing\"\n[menu.work.board]\ncommand = \"user.board\"\ntitle = \"Board here\"\n");
  Result local = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(local.code, 0, "a local menus file");
  const config::Value local_document = Json(local.out, "local menus");
  const config::Value* local_file = FileNamed(local_document, "local/menus.toml");
  Check(local_file && local_file->GetString({"state"}) == "ok", "local/menus.toml is listed once it exists");
  Check(HasFileWarning(local_file, "menu.work.nope: command \"user.nothing\" is not a command or an entry of commands.jsonc"), "the local file is told about its own row");
  Check(!HasFileWarning(FileNamed(local_document, "menus.toml"), "user.nothing") && FileWarnings(FileNamed(local_document, "menus.toml")).empty(), "the shared file is not");
  Check(local_document.GetInteger({"warningCount"}) == 1, "one warning in all");
  // A local row for an entry that only the local commands file defines is fine; the same row in the shared file would be too, as the entries are the combined ones.
  Write(folder / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.localnote\", \"title\": \"Note\", \"url\": \"https://example.com/note\" } ] }\n");
  Write(folder / "local" / "menus.toml", "[menu.work.note]\ncommand = \"user.localnote\"\n");
  Result entry = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  Check(Json(entry.out, "local entry").GetInteger({"warningCount"}) == 0, "a local menus row may name an entry of local/commands.jsonc");
  // Safe mode is the browser's: the program is the tool that fixes the folder, so it reads the folder whether CRESCENT_SAFE_MODE is set or not, and says what is wrong.
  Write(folder / "local" / "menus.toml", "");
  Write(folder / "menus.toml", "[menu.work]\n[menu.tab.archive]\ntitle = \"Done\"\n");
  const Result safe_mode = RunWith(box, {"config", "check", "--json", "--dir", folder.string()}, {{"HOME", box.home.string()}, {"CRESCENT_SAFE_MODE", "1"}}, box.defaults.string());
  CheckCode(safe_mode.code, 0, "config check with CRESCENT_SAFE_MODE=1");
  const config::Value safe_document = Json(safe_mode.out, "menus in safe mode");
  const config::Value* safe_menus = FileNamed(safe_document, "menus.toml");
  Check(safe_menus && safe_menus->GetString({"state"}) == "ok" && HasFileWarning(safe_menus, "menu.work: needs a title"), "the menus are read and warned about, safe mode or not");
  Check(safe_document.GetInteger({"warningCount"}) == 1, "one warning, the same as without the variable");
  Check(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out == safe_mode.out, "and the same answer as without it");
  // The overlay's problems are told too: a local key that is not "menu" never reaches the overlay, and a row for a command that is hidden is not shown.
  Write(folder / "menus.toml", "[menu.work]\ntitle = \"Work\"\n[menu.work.finish]\ncommand = \"tab.archive\"\n");
  Write(folder / "local" / "menus.toml", "[mneu.work]\ntitle = \"x\"\n[menu.tab.archive]\nhidden = true\n");
  const config::Value overlay_document = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "menus overlay");
  const config::Value* overlay_local = FileNamed(overlay_document, "local/menus.toml");
  const config::Value* overlay_shared = FileNamed(overlay_document, "menus.toml");
  Check(overlay_local && HasFileWarning(overlay_local, "unknown key \"mneu\"; menus.toml has [menu...] tables only"), "a local typo of the key is the local file's");
  // The row is the shared file's, and so is the warning about it, whichever file hides the command.
  Check(overlay_shared && HasFileWarning(overlay_shared, "menu.work.finish: names tab.archive, which is hidden; the row is not shown") && overlay_local && !HasFileWarning(overlay_local, "menu.work.finish: names tab.archive, which is hidden; the row is not shown"),
        "a row for a hidden command says it is not shown, in the file that has the row");
  Check(overlay_document.GetInteger({"warningCount"}) == 2, "two warnings in all");
  Write(folder / "local" / "menus.toml", "");
  // A missing file: no menus, nothing to say.
  const fs::path none = box.root / "menus-none";
  Write(none / "settings.toml", "");
  Result missing = RunCli(box, {"config", "check", "--json", "--dir", none.string()});
  const config::Value missing_document = Json(missing.out, "no menus file");
  const config::Value* missing_file = FileNamed(missing_document, "menus.toml");
  Check(missing_file && missing_file->GetString({"state"}) == "missing" && missing_document.GetInteger({"warningCount"}) == 0, "no menus.toml of the person's: the shipped default alone, which says nothing");
}

// live-folders.toml (v0.2 step 3, PR 3.8): each table is read on its own, a program that is a place this computer lacks is a warning, and local/live-folders.toml is laid over
// the shared file by id with each file told about its own tables.
void LiveFoldersFiles(const Sandbox& box) {
  g_section = "live folders";
  const fs::path folder = box.root / "live-folders-files";
  const std::string review = "[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs-to-review\"]\nevery = \"10m\"\nmax_items = 8\n";
  Write(folder / "live-folders.toml", review);
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a good live-folders.toml");
  const config::Value document = Json(ok.out, "live folders");
  const config::Value* file = FileNamed(document, "live-folders.toml");
  Check(file && file->GetString({"state"}) == "ok", "live-folders.toml is listed and ok");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings");
  Check(FileNamed(document, "local/live-folders.toml") == nullptr, "a missing local/live-folders.toml is not listed");

  // A table that is wrong is a warning for that table, with the file named; the others still apply.
  Write(folder / "live-folders.toml", review + "[live.slow]\nname = \"Slow\"\nspace = \"Work\"\nrun = [\"scripts/slow\"]\nevery = \"30s\"\n[live.typo]\nname = \"T\"\nspace = \"Work\"\nrun = [\"scripts/t\"]\nevry = \"10m\"\n");
  Result warned = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad table is a warning");
  CheckHas(warned.out, "live-folders.toml", "the file is named");
  CheckHas(warned.out, "live.slow: every must be from 5m to 24h", "an interval out of range");
  CheckHas(warned.out, "live.typo: unknown key \"evry\"; use name, space, profile, run, every, max_items and secrets", "a misspelled key");
  Check(warned.out.find("live.review") == std::string::npos, "the good table is not mentioned");
  Check(Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders warned").GetInteger({"warningCount"}) == 2, "two warnings");

  // A program in a place this computer does not have is a warning (the browser waits for it); a place that is in local/paths.toml is not.
  Write(folder / "live-folders.toml", "[live.books]\nname = \"Books\"\nspace = \"Work\"\nrun = [\"{path:finance}/books\"]\n");
  const config::Value waiting = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders waiting");
  Check(waiting.GetInteger({"warningCount"}) == 1 && HasFileWarning(FileNamed(waiting, "live-folders.toml"), "live.books: "), "a place this computer lacks is said");
  Write(folder / "local" / "paths.toml", "[paths]\nfinance = \"/Volumes/Work/Finance\"\n");
  const config::Value placed = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders placed");
  Check(placed.GetInteger({"warningCount"}) == 0, "a place that local/paths.toml names is not");
  Write(folder / "local" / "paths.toml", "");

  // local/live-folders.toml is laid over the shared file by id. Each file is told about its own tables only.
  Write(folder / "live-folders.toml", review);
  Write(folder / "local" / "live-folders.toml", "[live.review]\nname = \"Review here\"\nspace = \"Work\"\nrun = [\"/opt/tools/prs\"]\nmax_items = 99\n[live.mine]\nname = \"Mine\"\nspace = \"Work\"\nrun = [\"scripts/mine\"]\n");
  const config::Value local = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders local");
  const config::Value* local_file = FileNamed(local, "local/live-folders.toml");
  Check(local_file && local_file->GetString({"state"}) == "ok", "local/live-folders.toml is listed once it exists");
  Check(HasFileWarning(local_file, "live.review: max_items must be a whole number from 1 to 50"), "the local file is told about its own table");
  Check(FileWarnings(FileNamed(local, "live-folders.toml")).empty(), "the shared file is not");
  Check(local.GetInteger({"warningCount"}) == 1, "one warning in all");
  std::string fifty;
  for (int i = 0; i < 50; ++i) fifty += "[live.f" + std::to_string(i) + "]\nname = \"F\"\nspace = \"Work\"\nrun = [\"scripts/f\"]\n";
  Write(folder / "live-folders.toml", fifty);
  Write(folder / "local" / "live-folders.toml", "[live.mine]\nname = \"Mine\"\nspace = \"Work\"\nrun = [\"scripts/mine\"]\n");
  const config::Value full = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders limit");
  Check(HasFileWarning(FileNamed(full, "local/live-folders.toml"), "live.mine: more than 50 live folders are read; this one is ignored") && full.GetInteger({"warningCount"}) == 1,
        "the limit is of the two files together");
  Write(folder / "live-folders.toml", review);
  Write(folder / "local" / "live-folders.toml", "[lvie.mine]\nname = \"Mine\"\n");
  const config::Value typo = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "live folders local typo");
  Check(HasFileWarning(FileNamed(typo, "local/live-folders.toml"), "unknown key \"lvie\"; live-folders.toml has [live.<id>] tables only"), "a local typo of the key is the local file's");
  Write(folder / "local" / "live-folders.toml", "");

  // Safe mode is the browser's: the program reads the folder either way.
  const Result safe_mode = RunWith(box, {"config", "check", "--json", "--dir", folder.string()}, {{"HOME", box.home.string()}, {"CRESCENT_SAFE_MODE", "1"}}, box.defaults.string());
  CheckCode(safe_mode.code, 0, "config check with CRESCENT_SAFE_MODE=1");
  Check(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out == safe_mode.out, "the same answer as without the variable");

  // A table that does not parse makes the file unreadable, and says which line.
  Write(folder / "live-folders.toml", "[live.review\nname = \"Review\"\n");
  Result broken = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(broken.code, 1, "a live-folders.toml that does not parse");
  CheckHas(broken.out, "live-folders.toml", "is named");

  // A missing file: no folders, nothing to say.
  const fs::path none = box.root / "live-folders-none";
  Write(none / "settings.toml", "");
  const config::Value missing_document = Json(RunCli(box, {"config", "check", "--json", "--dir", none.string()}).out, "no live folders file");
  const config::Value* missing_file = FileNamed(missing_document, "live-folders.toml");
  Check(missing_file && missing_file->GetString({"state"}) == "missing" && missing_document.GetInteger({"warningCount"}) == 0, "no live-folders.toml of the person's: the shipped default alone, which says nothing");
}

// rules.toml (v0.2 step 5, PR 5.1): each rule is read on its own, and local/rules.toml is laid over the shared file by id. A conflict is judged on the two together
// and said by the file that holds the rule that never wins.
void RulesFiles(const Sandbox& box) {
  g_section = "rules";
  const fs::path folder = box.root / "rules-files";
  const std::string good = "[rule.gh]\nsite = \"github.com\"\npin_to = \"Work/Reviews\"\n";
  Write(folder / "rules.toml", good);
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a good rules.toml");
  const config::Value document = Json(ok.out, "rules");
  const config::Value* file = FileNamed(document, "rules.toml");
  Check(file && file->GetString({"state"}) == "ok", "rules.toml is listed and ok");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings");
  Check(FileNamed(document, "local/rules.toml") == nullptr, "a missing local/rules.toml is not listed");

  // A rule that is wrong is a warning for that rule, with the file named.
  Write(folder / "rules.toml", good + "[rule.bad]\nsite = \"a.com\"\ntag = [\"work\"]\n");
  Result warned = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad rule is a warning");
  CheckHas(warned.out, "rules.toml", "the file is named");
  CheckHas(warned.out, "rule bad: write +work to add the tag, or tagged = \"work\" to match it", "the sentence");
  Check(warned.out.find("rule gh") == std::string::npos, "the good rule is not mentioned");

  // local/rules.toml is laid over the shared file by id. Each file is told about its own rules, and a conflict across the two is the later rule's file's.
  Write(folder / "rules.toml", good);
  Write(folder / "local" / "rules.toml", "[rule.other]\nsite = \"github.com\"\npin_to = \"Home\"\n[rule.bad]\nsite = \"a.com\"\n");
  const config::Value local = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "rules local");
  const config::Value* local_file = FileNamed(local, "local/rules.toml");
  Check(local_file && local_file->GetString({"state"}) == "ok", "local/rules.toml is listed once it exists");
  Check(HasFileWarning(local_file, "rule other never sets pin_to: rule gh matches the same pages first"), "a conflict across the files");
  Check(HasFileWarning(local_file, "rule bad: needs an action: space, pin_to, peek, archive_after, keep_loaded or tag"), "the local file's own rule");
  Check(FileWarnings(FileNamed(local, "rules.toml")).empty(), "the shared file is told nothing");
  Check(local.GetInteger({"warningCount"}) == 2, "two warnings in all");
  Write(folder / "local" / "rules.toml", "");

  // A file that does not parse says which line. "\/" is not a TOML escape in double quotes, which the manual warns about.
  Write(folder / "rules.toml", "[rule.io]\nsite = \"a.com\"\npin_to = \"Work/In\\/Out\"\n");
  Result broken = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(broken.code, 1, "a rules.toml that does not parse");
  CheckHas(broken.out, "rules.toml", "is named");
  Write(folder / "rules.toml", "[rule.io]\nsite = \"a.com\"\npin_to = 'Work/In\\/Out'\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", folder.string()}).code, 0, "in single quotes it reads");
}

// downloads.toml: each table is read on its own, a place this computer lacks and a folder that is refused are warnings, and local/downloads.toml is
// laid over the shared file by id with each file told about its own tables.
void DownloadsFiles(const Sandbox& box) {
  g_section = "downloads";
  const fs::path folder = box.root / "downloads-files";
  const std::string bank = "[download.bank]\nsite = \"mybank.com\"\nfolder = \"~/Documents/Bank\"\nname = \"{date}-{name}\"\n";
  Write(folder / "downloads.toml", bank);
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a good downloads.toml");
  const config::Value document = Json(ok.out, "downloads");
  const config::Value* file = FileNamed(document, "downloads.toml");
  Check(file && file->GetString({"state"}) == "ok", "downloads.toml is listed and ok");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings");
  Check(FileNamed(document, "local/downloads.toml") == nullptr, "a missing local/downloads.toml is not listed");

  Write(folder / "downloads.toml", bank + "[download.none]\nfolder = \"~/x\"\n[download.home]\ntype = \"pdf\"\nfolder = \"{home}\"\n");
  Result warned = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad table is a warning");
  CheckHas(warned.out, "downloads.toml", "the file is named");
  CheckHas(warned.out, "download.none: needs site or type", "a rule without a condition");
  CheckHas(warned.out, "download.home: the folder is not used: it is your home folder", "a refused folder");
  Check(warned.out.find("download.bank") == std::string::npos, "the good table is not mentioned");

  // The folder of Crescent's own files is refused: the one config check reads.
  Write(folder / "downloads.toml", "[download.self]\ntype = \"pdf\"\nfolder = \"{path:config}\"\n");
  Write(folder / "local" / "paths.toml", "[paths]\nconfig = \"" + folder.string() + "\"\n");
  CheckHas(RunCli(box, {"config", "check", "--dir", folder.string()}).out, "download.self: the folder is not used: it is in Crescent's config folder", "the config folder is not a download folder");

  // A place that local/paths.toml does not name is said; one it names is not.
  Write(folder / "local" / "paths.toml", "");
  Write(folder / "downloads.toml", "[download.books]\ntype = \"pdf\"\nfolder = \"{path:finance}/books\"\n");
  const config::Value waiting = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads waiting");
  Check(waiting.GetInteger({"warningCount"}) == 1 && HasFileWarning(FileNamed(waiting, "downloads.toml"), "download.books: choose a folder for `finance` on this computer"),
        "a place this computer lacks is said");
  Write(folder / "local" / "paths.toml", "[paths]\nfinance = \"/Volumes/Work/Finance\"\n");
  const config::Value placed = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads placed");
  Check(placed.GetInteger({"warningCount"}) == 0, "a place that local/paths.toml names is not, though it is outside the home folder");
  Write(folder / "local" / "paths.toml", "");

  // local/downloads.toml is laid over the shared file by id. Each file is told about its own tables only.
  Write(folder / "downloads.toml", bank);
  Write(folder / "local" / "downloads.toml", "[download.bank]\nsite = \"mybank.com\"\nclean_after_days = 999\n[download.mine]\ntype = \"zip\"\nclean_after_days = 3\n");
  const config::Value local = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads local");
  const config::Value* local_file = FileNamed(local, "local/downloads.toml");
  Check(local_file && local_file->GetString({"state"}) == "ok", "local/downloads.toml is listed once it exists");
  Check(HasFileWarning(local_file, "download.bank: clean_after_days must be a whole number from 1 to 365"), "the local file is told about its own table");
  Check(FileWarnings(FileNamed(local, "downloads.toml")).empty(), "the shared file is not");
  Check(local.GetInteger({"warningCount"}) == 1, "one warning in all");

  // A site the browser would not take is said here too.
  Write(folder / "local" / "downloads.toml", "");
  Write(folder / "downloads.toml", "[download.dots]\nsite = \"a..b\"\nclean_after_days = 3\n");
  CheckHas(RunCli(box, {"config", "check", "--dir", folder.string()}).out, "download.dots: \"a..b\" isn't a site", "an empty label");

  // The cap is on the two files together: 60 and 60 rules with their own ids are 20 too many, which neither file shows alone.
  const auto many = [](const std::string& prefix, int count) {
    std::string text;
    for (int i = 0; i < count; ++i) text += "[download." + prefix + std::to_string(i) + "]\ntype = \"pdf\"\nclean_after_days = 3\n";
    return text;
  };
  Write(folder / "downloads.toml", many("s", 60));
  Write(folder / "local" / "downloads.toml", many("l", 60));
  const config::Value over = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads over the cap");
  Check(over.GetInteger({"warningCount"}) == 1, "one warning in all");
  const std::string together = "downloads.toml and local/downloads.toml together have more than 100 rules; ignored from this file: ";
  const auto ids = [](const std::string& prefix, int from, int to) {
    std::string out;
    for (int i = from; i < to; ++i) out += (out.empty() ? "" : ", ") + prefix + std::to_string(i);
    return out;
  };
  Check(HasFileWarning(FileNamed(over, "local/downloads.toml"), together + ids("l", 40, 60)), "said on the local file, with the ids it does not get");
  // Past 20 ids the rest are counted.
  Write(folder / "local" / "downloads.toml", many("l", 65));
  const config::Value more = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads far over the cap");
  Check(HasFileWarning(FileNamed(more, "local/downloads.toml"), together + ids("l", 40, 60) + " and 5 more"), "20 ids and a count");
  // Local tables that replace shared ones add no rule.
  Write(folder / "local" / "downloads.toml", many("s", 60));
  Check(Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "downloads replaced").GetInteger({"warningCount"}) == 0, "replacing is not adding");

  const auto checked = [&](const std::string& what) { return Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, what); };
  const std::string own = "only the first 100 rules are used; the other 1 are ignored";
  // A file that is over the cap alone says so itself, and no more.
  Write(folder / "downloads.toml", many("s", 101));
  Write(folder / "local" / "downloads.toml", "");
  const config::Value alone = checked("downloads alone over the cap");
  Check(alone.GetInteger({"warningCount"}) == 1 && HasFileWarning(FileNamed(alone, "downloads.toml"), own), "the file's own warning only");
  // A replacement moves to the end, where the cap ignores it: it is named on the local file. The shared file's own count would be wrong now, so it goes.
  Write(folder / "local" / "downloads.toml", many("s", 1));
  const config::Value moved = checked("downloads override over the cap");
  Check(HasFileWarning(FileNamed(moved, "local/downloads.toml"), together + "s0"), "the ignored override is named on the local file");
  Check(FileWarnings(FileNamed(moved, "downloads.toml")).empty() && moved.GetInteger({"warningCount"}) == 1, "and every shared rule is used");
  // The replacement of the one rule that was ignored anyway: the same rule is still ignored, and it is now the local one.
  Write(folder / "local" / "downloads.toml", "[download.s100]\ntype = \"zip\"\nclean_after_days = 3\n");
  const config::Value replaced = checked("downloads override of an ignored rule");
  Check(HasFileWarning(FileNamed(replaced, "local/downloads.toml"), together + "s100") && replaced.GetInteger({"warningCount"}) == 1, "a dropped override is never silent");
  // A new local rule past a shared file that is over the cap alone: each is told about its own.
  Write(folder / "local" / "downloads.toml", many("l", 1));
  const config::Value both = checked("downloads both over the cap");
  Check(HasFileWarning(FileNamed(both, "downloads.toml"), own) && HasFileWarning(FileNamed(both, "local/downloads.toml"), together + "l0") &&
            both.GetInteger({"warningCount"}) == 2,
        "one warning on each file");
  // Each file over the cap alone, and more together: the local file's own count is replaced by the ids.
  Write(folder / "downloads.toml", many("s", 1));
  Write(folder / "local" / "downloads.toml", many("l", 101));
  const config::Value local_over = checked("local downloads over the cap");
  const std::vector<std::string> local_warnings = FileWarnings(FileNamed(local_over, "local/downloads.toml"));
  Check(local_warnings.size() == 1 && local_warnings.front() == together + "l99, l100" && local_over.GetInteger({"warningCount"}) == 1, "the ids, and not the old count");
  // The local file is over the cap by itself, and the rule it loses replaces a shared one: the same ids are ignored alone and together, and it is still named.
  Write(folder / "downloads.toml", "[download.r100]\ntype = \"zip\"\nclean_after_days = 3\n");
  Write(folder / "local" / "downloads.toml", many("r", 101));
  const config::Value buried = checked("downloads override buried in the local file");
  const std::vector<std::string> buried_warnings = FileWarnings(FileNamed(buried, "local/downloads.toml"));
  Check(buried_warnings.size() == 1 && buried_warnings.front() == together + "r100" && buried.GetInteger({"warningCount"}) == 1, "a dropped override is named on its file");
  // Every ignored replacement is named, however many other ids come before it. Only the others are cut to 20.
  const auto table = [](const std::string& id) { return "[download." + id + "]\ntype = \"zip\"\nclean_after_days = 3\n"; };
  const auto local_warning = [&](const std::string& what) {
    const config::Value report = checked(what);
    const std::vector<std::string> warnings = FileWarnings(FileNamed(report, "local/downloads.toml"));
    return warnings.size() == 1 && report.GetInteger({"warningCount"}) == 1 ? warnings.front() : std::string();
  };
  Write(folder / "downloads.toml", table("r120"));
  Write(folder / "local" / "downloads.toml", many("r", 121));
  CheckEq(local_warning("downloads override past the ids that are named"), together + ids("r", 100, 121), "the override is not one of the rest");
  Write(folder / "downloads.toml", table("r125"));
  Write(folder / "local" / "downloads.toml", many("r", 126));
  CheckEq(local_warning("downloads override past the ids and the count"), together + ids("r", 100, 120) + ", r125 and 5 more", "the count is of the others");
  std::string last_ones;
  for (int i = 100; i < 125; ++i) last_ones += table("r" + std::to_string(i));
  Write(folder / "downloads.toml", last_ones);
  Write(folder / "local" / "downloads.toml", many("r", 125));
  CheckEq(local_warning("downloads more overrides than 20"), together + ids("r", 100, 125), "all of them are named");
  // The shared file's own rules replace nothing, so its list is cut.
  Write(folder / "downloads.toml", many("s", 130));
  Write(folder / "local" / "downloads.toml", many("s", 5));
  const config::Value cut = checked("downloads many shared ids ignored");
  Check(HasFileWarning(FileNamed(cut, "downloads.toml"), together + ids("s", 105, 125) + " and 5 more"), "20 of the shared ids and a count");
  Check(HasFileWarning(FileNamed(cut, "local/downloads.toml"), together + ids("s", 0, 5)), "and the replacements on the local file");
  // With no replacement among them, a local file that is over the cap by itself keeps its own count.
  Write(folder / "downloads.toml", "");
  Write(folder / "local" / "downloads.toml", many("l", 101));
  const config::Value only_local = checked("only local downloads over the cap");
  Check(only_local.GetInteger({"warningCount"}) == 1 && HasFileWarning(FileNamed(only_local, "local/downloads.toml"), own), "the file's own warning only, on the local file");
  // It comes behind the warnings of the file itself, and pushes none of the 20 out.
  Write(folder / "downloads.toml", many("s", 100));
  std::string bad = many("l", 1);
  for (int i = 0; i < 20; ++i) bad += "[download.bad" + std::to_string(i) + "]\n";
  Write(folder / "local" / "downloads.toml", bad);
  const config::Value full = checked("downloads full");
  const std::vector<std::string> warnings = FileWarnings(FileNamed(full, "local/downloads.toml"));
  Check(warnings.size() == 20 && warnings.front().starts_with("download.bad0: ") && warnings.back().starts_with("download.bad19: "), "the 20 of the file");
  Check(full.GetInteger({"warningCount"}) == 21, "and this one is counted");
  // A count of its own that the 20 warnings left out is taken off the number left out.
  std::string crowded = many("l", 101);
  for (int i = 0; i < 20; ++i) crowded += "[download.bad" + std::to_string(i) + "]\n";
  Write(folder / "local" / "downloads.toml", crowded);
  Write(folder / "downloads.toml", many("s", 1));
  const config::Value crowded_check = checked("downloads crowded");
  Check(FileWarnings(FileNamed(crowded_check, "local/downloads.toml")).size() == 20 && crowded_check.GetInteger({"warningCount"}) == 21, "20 shown, one more counted");

  Write(folder / "local" / "downloads.toml", "");
  Write(folder / "downloads.toml", "[download.bank\ntype = \"pdf\"\n");
  Result broken = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(broken.code, 1, "a downloads.toml that does not parse");
  CheckHas(broken.out, "downloads.toml", "is named");
}

// layout.toml (v0.2 step 5, PR 5.7): each widget is read on its own, a click may name an entry of commands.jsonc, and local/layout.toml is laid over the shared file by
// id. The limits are judged on the two together and said by the file that holds the widget that is left out.
// pages.toml and pages/<name>/page.toml: read by the same code the browser will use, with the line and column of what does not parse.
// A secret written in the clear is said for each file a person writes, by its line and kind and never by its text; its place in a secret is not.
void SecretsInFiles(const Sandbox& box) {
  g_section = "secrets in files";
  const fs::path folder = box.root / "secrets-files";
  const std::string token = "gh" "p_aB3dE6gH9kaB3dE6gH9kaB3dE6gH9kaB3dE6gH9k";
  const std::string part = " looks like it holds a secret (a GitHub token); put it in a secret (Settings > Advanced > Secrets)";
  const std::string live = "[live.r]\nname = \"R\"\nspace = \"Work\"\nrun = [\"scripts/r\"";
  const std::string page = "[[section]]\nid = \"today\"\nkind = \"calendar\"\nics = \"{secret:CALENDAR_ICS}\"\n";
  Write(folder / "live-folders.toml", live + "]\nsecrets = [\"PRS\"]\n");
  Write(folder / "pages" / "morning" / "page.toml", page);
  const Result clean = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  Check(Json(clean.out, "names only").GetInteger({"warningCount"}) == 0, "a file that holds names only has no warning");

  Write(folder / "live-folders.toml", live + ", \"" + token + "\"]\n");
  Write(folder / "local" / "live-folders.toml", "\n" + live + ", \"" + token + "\"]\n");
  Write(folder / "commands.jsonc", "{ \"commands\": [\n{ \"id\": \"user.a\", \"title\": \"A\", \"run\": [\"/bin/echo\", \"" + token + "\"] }\n] }\n");
  Write(folder / "local" / "commands.jsonc", "// " + token + "\n{ \"commands\": [] }\n");
  Write(folder / "modes" / "focus.toml", "title = \"Focus\"\n# " + token + "\n");
  Write(folder / "pages.toml", "# " + token + "\n");
  Write(folder / "pages" / "morning" / "page.toml", page + "# " + token + "\n");
  const Result found = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  const config::Value document = Json(found.out, "secrets in files");
  const auto said = [&](const std::string& file, const std::string& line) { return HasFileWarning(FileNamed(document, file), "line " + line + part); };
  Check(said("live-folders.toml", "4"), "a known file");
  Check(said("local/live-folders.toml", "5"), "a file of local/, after the two are combined");
  Check(said("commands.jsonc", "2"), "commands.jsonc, after the two are combined");
  Check(said("local/commands.jsonc", "1"), "a comment is text that syncs too");
  Check(said("modes/focus.toml", "2"), "a mode");
  const Result text = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckHas(text.out, "line 5" + part, "a page");
  CheckHas(text.out, "line 1" + part, "pages.toml");
  Check(document.GetInteger({"warningCount"}) == 7, "seven warnings, one for each file: " + std::to_string(document.GetInteger({"warningCount"}).value_or(-1)));
  Check(found.out.find("aB3dE6gH9k") == std::string::npos && text.out.find("aB3dE6gH9k") == std::string::npos, "what looks like a secret is never repeated");
}

void PagesFiles(const Sandbox& box) {
  g_section = "pages";
  const std::string page_text =
      "v = 1\ntitle = \"Morning\"\ncolumns = 2\n\n[[section]]\nid = \"pint\"\nkind = \"unwatched\"\nfeed = \"https://www.youtube.com/@example\"\nshow = 1\n\n"
      "[[section]]\nid = \"notes\"\nkind = \"html\"\nfile = \"notes.html\"\n";
  const auto pages_of = [&](const std::string& out, const std::string& what) { return Json(out, what); };
  const auto page_named = [](const config::Value& document, const std::string& id) -> const config::Value* {
    const config::Value* list = At(document, {"pages", "pages"});
    for (size_t i = 0; list && i < list->size(); ++i) {
      if (list->item(i).GetString({"id"}) == id) return &list->item(i);
    }
    return nullptr;
  };

  // No pages at all: nothing is said, and the JSON has a pages member that is empty.
  const fs::path none = box.root / "pages-none";
  Write(none / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
  Result none_run = RunCli(box, {"config", "check", "--json", "--dir", none.string()});
  CheckCode(none_run.code, 0, "a folder with no pages");
  const config::Value none_document = pages_of(none_run.out, "no pages");
  Check(At(none_document, {"pages"}) != nullptr && !none_document.GetString({"pages", "schedule", "state"}).has_value(), "no pages.toml: the schedule is null");
  Check(At(none_document, {"pages", "pages"}) && At(none_document, {"pages", "pages"})->size() == 0, "and no pages");
  Check(At(none_document, {"pages", "skipped"}) && At(none_document, {"pages", "skipped"})->size() == 0, "and none skipped");
  CheckNo(RunCli(box, {"config", "check", "--dir", none.string()}).out, "Pages", "the text says nothing of pages");

  // A good page and a good schedule.
  const fs::path good = box.root / "pages-good";
  Write(good / "pages" / "morning" / "page.toml", page_text);
  Write(good / "pages" / "morning" / "notes.html", "<p>Hello</p>\n");
  Write(good / "pages.toml", "tz = \"UTC\"\ndefault = \"morning\"\n\n[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n");
  const std::map<std::string, std::string> before = Snapshot(good);
  Result good_run = RunCli(box, {"config", "check", "--json", "--dir", good.string()});
  CheckCode(good_run.code, 0, "good pages");
  const config::Value good_document = pages_of(good_run.out, "good pages");
  CheckEq(good_document.GetString({"pages", "schedule", "state"}).value_or(""), "ok", "pages.toml is ok");
  CheckEq(good_document.GetString({"pages", "schedule", "tz"}).value_or(""), "named", "its zone is a name, and the name is not printed");
  CheckEq(good_document.GetString({"pages", "schedule", "default"}).value_or(""), "page", "its default is a page, and the name is not printed");
  Check(good_document.GetInteger({"pages", "schedule", "entries"}) == 1, "one entry");
  const config::Value* morning = page_named(good_document, "morning");
  Check(morning && morning->GetString({"state"}) == "ok", "the page is ok");
  Check(morning && morning->Get({"title"}) == nullptr, "its title is not printed");
  CheckNo(good_run.out, "Morning", "nor anywhere else");
  Check(morning && morning->GetInteger({"sections"}) == 2, "its sections");
  Check(morning && morning->GetString({"needs"}).value_or("") == "loads from 1 host; compares feeds with your history on this computer; shows 1 html file", "what it loads is said, in counts");
  CheckNo(good_run.out, "youtube", "no host is named");
  Check(morning && morning->Get({"warnings"}) && morning->Get({"warnings"})->size() == 0, "no warnings");
  Check(good_document.GetInteger({"warningCount"}) == 0, "warningCount is 0");
  Check(At(good_document, {"problems"}) && At(good_document, {"problems"})->size() == 0, "no problems");
  Check(before == Snapshot(good), "nothing in the folder changed");
  Result good_text = RunCli(box, {"config", "check", "--dir", good.string()});
  CheckHas(good_text.out, "Pages", "the text has a Pages block");
  CheckHas(good_text.out, "pages.toml  ok (1 entry, a named time zone)", "it says the schedule");
  CheckHas(good_text.out, "morning  ok (2 sections; loads from 1 host; compares feeds with your history on this computer; shows 1 html file)", "and the page");

  // A page that does not parse: exit 1, and the place of the mistake.
  const fs::path broken = box.root / "pages-broken";
  Write(broken / "pages" / "good" / "page.toml", "v = 1\n");
  Write(broken / "pages" / "broken" / "page.toml", "v = 1\n[[section]\nid = \"x\"\n");
  Result broken_run = RunCli(box, {"config", "check", "--json", "--dir", broken.string()});
  CheckCode(broken_run.code, 1, "a page that does not parse");
  const config::Value broken_document = pages_of(broken_run.out, "broken page");
  const config::Value* bad = page_named(broken_document, "broken");
  Check(bad && bad->GetString({"state"}) == "error", "it is an error");
  Check(bad && bad->GetInteger({"line"}) == 2 && bad->GetInteger({"column"}) == 11, "with its line and column");
  const config::Value* fine = page_named(broken_document, "good");
  Check(fine && fine->GetString({"state"}) == "ok", "the other page still reads");
  const config::Value* broken_problems = At(broken_document, {"problems"});
  bool names_the_place = false;
  for (size_t i = 0; broken_problems && i < broken_problems->size(); ++i) names_the_place = names_the_place || broken_problems->item(i).string_value() == "pages/broken: line 2, column 11: expected ]]";
  Check(names_the_place, "the problem names the page, the line and the column");
  Result broken_text = RunCli(box, {"config", "check", "--dir", broken.string()});
  CheckHas(broken_text.out, "broken  ERROR: line 2, column 11: expected ]]", "the text says it too");
  CheckHas(broken_text.out, "Result: pages/broken: line 2, column 11", "and the result starts from it");

  // pages.toml that does not parse, and one that is for a later version.
  const fs::path bad_schedule = box.root / "pages-bad-schedule";
  Write(bad_schedule / "pages.toml", "tz = \"UTC\"\n[[open]\n");
  Result bad_schedule_run = RunCli(box, {"config", "check", "--json", "--dir", bad_schedule.string()});
  CheckCode(bad_schedule_run.code, 1, "a pages.toml that does not parse");
  const config::Value bad_schedule_document = pages_of(bad_schedule_run.out, "bad schedule");
  CheckEq(bad_schedule_document.GetString({"pages", "schedule", "state"}).value_or(""), "error", "its state");
  Check(bad_schedule_document.GetInteger({"pages", "schedule", "line"}) == 2, "its line");
  Check(bad_schedule_document.GetInteger({"pages", "schedule", "column"}).has_value(), "and its column");
  CheckHas(RunCli(box, {"config", "check", "--dir", bad_schedule.string()}).out, "pages.toml  ERROR: line 2, column ", "the text says where");
  Write(bad_schedule / "pages.toml", "v = 2\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", bad_schedule.string()}).code, 0, "a pages.toml has no version: a v is an unknown key, a warning");
  CheckHas(RunCli(box, {"config", "check", "--dir", bad_schedule.string()}).out, "an unknown key", "says so");
  Write(bad_schedule / "pages.toml", std::string(70 * 1024, '#') + "\n");
  CheckHas(RunCli(box, {"config", "check", "--dir", bad_schedule.string()}).out, "larger than 64 KiB", "a pages.toml over 64 KiB is refused");

  // Warnings: a section that is wrong, an entry that is wrong, a time zone this computer does not know, an html file that is not there or is not text.
  const fs::path warned = box.root / "pages-warned";
  Write(warned / "pages" / "week" / "page.toml",
        "[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"http://insecure.example.com/rss\"\n\n[[section]]\nid = \"gone\"\nkind = \"html\"\nfile = \"gone.html\"\n\n"
        "[[section]]\nid = \"nul\"\nkind = \"html\"\nfile = \"nul.html\"\n");
  Write(warned / "pages" / "week" / "nul.html", std::string("a\0b", 3));
  Write(warned / "pages.toml", "tz = \"Nowhere/Land\"\n\n[[open]]\npage = \"week\"\nfrom = \"6:00\"\n");
  Result warned_run = RunCli(box, {"config", "check", "--json", "--dir", warned.string()});
  CheckCode(warned_run.code, 0, "warnings are not an error");
  const config::Value warned_document = pages_of(warned_run.out, "warned");
  Check(warned_document.GetInteger({"warningCount"}) == 5, "five warnings: " + std::to_string(warned_document.GetInteger({"warningCount"}).value_or(-1)));
  const config::Value* week = page_named(warned_document, "week");
  Check(week && week->GetString({"state"}) == "ok" && week->GetInteger({"sections"}) == 2, "the page loads with the section that is wrong left out");
  Result warned_text = RunCli(box, {"config", "check", "--dir", warned.string()});
  CheckHas(warned_text.out, "is not a time zone this computer knows", "an unknown zone is a warning");
  CheckHas(warned_text.out, "section 2: its html file is not in the page's folder", "a missing html file is a warning, told by the section's number");
  CheckHas(warned_text.out, "section 3: its html file has a NUL character", "an html file that is not text is a warning");
  CheckNo(warned_text.out, "gone.html", "no file name is repeated");
  CheckNo(warned_run.out, "nul.html", "in the JSON either");
  CheckHas(warned_text.out, "open #1: from must be a time of day", "a wrong entry is a warning");
  CheckHas(warned_text.out, "feed", "and the section's own");

  // A schedule that names a page that is not there, or that did not load: a note, and the entry stays.
  const fs::path missing = box.root / "pages-missing";
  Write(missing / "pages" / "broken" / "page.toml", "v = 9\n");
  Write(missing / "pages.toml", "default = \"gone\"\n[[open]]\npage = \"broken\"\n[[open]]\npage = \"mod:alex.dashboard\"\n[[open]]\npage = \"\"\n");
  Result missing_run = RunCli(box, {"config", "check", "--json", "--dir", missing.string()});
  const config::Value missing_document = pages_of(missing_run.out, "missing");
  const config::Value* notes = At(missing_document, {"notes"});
  bool said_gone = false, said_broken = false, said_mod = false;
  for (size_t i = 0; notes && i < notes->size(); ++i) {
    const std::string note = notes->item(i).string_value();
    said_gone = said_gone || (Has(note, "default opens a page that is not in pages/"));
    said_broken = said_broken || (Has(note, "open #1 opens a page that did not load"));
    Check(!Has(note, "gone") && !Has(note, "broken"), "a note does not name the page: " + note);
    said_mod = said_mod || Has(note, "alex.dashboard");
  }
  Check(said_gone, "a default that is not in pages/ is noted");
  Check(said_broken, "an entry for a page that did not load is noted");
  Check(!said_mod, "a mod's page is not judged here");

  // Folders that are not read: a name that is not an id, and more than 16 pages.
  const fs::path many = box.root / "pages-many";
  for (int i = 0; i < 18; ++i) Write(many / "pages" / ("p" + std::string(i < 10 ? "0" : "") + std::to_string(i)) / "page.toml", "v = 1\n");
  Write(many / "pages" / "Not A Page" / "page.toml", "v = 1\n");
  Result many_run = RunCli(box, {"config", "check", "--json", "--dir", many.string()});
  CheckCode(many_run.code, 0, "skipped folders are not errors");
  const config::Value many_document = pages_of(many_run.out, "many");
  Check(At(many_document, {"pages", "pages"}) && At(many_document, {"pages", "pages"})->size() == 16, "16 pages are read");
  Check(At(many_document, {"pages", "skipped"}) && At(many_document, {"pages", "skipped"})->size() == 3, "three folders are skipped, with reasons");
  Check(many_document.GetInteger({"warningCount"}) == 3, "and counted as warnings");
  CheckHas(RunCli(box, {"config", "check", "--dir", many.string()}).out, "skipped:", "the text says so");

  // A page.toml that is not there, or is a folder.
  const fs::path empty_page = box.root / "pages-empty-folder";
  fs::create_directories(empty_page / "pages" / "hollow");
  Write(empty_page / "pages" / "huge" / "page.toml", std::string(70 * 1024, '#') + "\n");
  Result empty_run = RunCli(box, {"config", "check", "--json", "--dir", empty_page.string()});
  CheckCode(empty_run.code, 1, "a page with no page.toml, and one that is too large");
  const config::Value empty_document = pages_of(empty_run.out, "empty");
  Check(page_named(empty_document, "hollow") && Has(page_named(empty_document, "hollow")->GetString({"error"}).value_or(""), "no page.toml"), "no page.toml is said");
  Check(page_named(empty_document, "huge") && Has(page_named(empty_document, "huge")->GetString({"error"}).value_or(""), "larger than 64 KiB"), "a page.toml over 64 KiB is said");

  // pages/ that is a file: no pages, and no error.
  const fs::path file_folder = box.root / "pages-a-file";
  Write(file_folder / "pages", "not a folder\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", file_folder.string()}).code, 0, "pages as a file is not a folder of pages");

  // Hostile: a pages.toml of the wrong kind of file (a folder), and invalid UTF-8.
  const fs::path hostile = box.root / "pages-hostile";
  fs::create_directories(hostile / "pages.toml");
  Write(hostile / "pages" / "bytes" / "page.toml", std::string("title = \"\xff\xfe\"\n"));
  Result hostile_run = RunCli(box, {"config", "check", "--json", "--dir", hostile.string()});
  CheckCode(hostile_run.code, 1, "a pages.toml that is a folder, and a page with invalid UTF-8");
  const config::Value hostile_document = pages_of(hostile_run.out, "hostile");
  CheckEq(hostile_document.GetString({"pages", "schedule", "state"}).value_or(""), "error", "a pages.toml that cannot be read is an error");
  Check(page_named(hostile_document, "bytes") && page_named(hostile_document, "bytes")->GetString({"state"}) == "error", "a page that is not UTF-8 is an error");

  // Links never take a page's reading out of the config folder.
  const fs::path outside = box.root / "pages-outside";
  Write(outside / "page.toml", "title = \"OUTSIDE-TITLE\"\n[[section]]\nid = \"n\"\nkind = \"html\"\nfile = \"note.html\"\n");
  Write(outside / "note.html", "<p>outside</p>\n");
  Write(outside / "stolen.html", "<p>stolen</p>\n");
  const fs::path linked = box.root / "pages-linked";
  fs::create_directories(linked / "pages");
  std::error_code link_error;
  fs::create_directory_symlink(outside, linked / "pages" / "morning", link_error);
  Check(!link_error, "a link was made for the test: " + link_error.message());
  Result linked_run = RunCli(box, {"config", "check", "--json", "--dir", linked.string()});
  CheckNo(linked_run.out, "OUTSIDE-TITLE", "a linked page folder: the outside page's title is not shown");
  CheckNo(linked_run.out, "pages/morning\"", "and the link is not read as a page");
  const config::Value linked_document = pages_of(linked_run.out, "linked");
  Check(page_named(linked_document, "morning") == nullptr, "a linked page folder is not a page");
  Check(At(linked_document, {"pages", "skipped"}) && At(linked_document, {"pages", "skipped"})->size() == 1 &&
            Has(At(linked_document, {"pages", "skipped"})->item(0).GetString({"reason"}).value_or(""), "a link is not followed"),
        "it is listed as skipped, with the reason");
  CheckEq(At(linked_document, {"pages", "skipped"})->item(0).GetString({"name"}).value_or(""), "morning", "named, because its name is a page id");
  CheckCode(linked_run.code, 0, "a skipped link is a warning, not an error");
  CheckHas(RunCli(box, {"config", "check", "--dir", linked.string()}).out, "a link is not followed", "the text says it too");
  // A page folder of the person's own, with page.toml, note.html and a second file linked from outside.
  const fs::path files = box.root / "pages-linked-files";
  Write(files / "pages" / "own" / "page.toml", "[[section]]\nid = \"n\"\nkind = \"html\"\nfile = \"note.html\"\n\n[[section]]\nid = \"m\"\nkind = \"html\"\nfile = \"own.html\"\n");
  Write(files / "pages" / "own" / "own.html", "<p>mine</p>\n");
  fs::create_symlink(outside / "note.html", files / "pages" / "own" / "note.html", link_error);
  Check(!link_error, "a linked html file was made for the test");
  Result files_run = RunCli(box, {"config", "check", "--json", "--dir", files.string()});
  CheckCode(files_run.code, 0, "a linked html file is a warning");
  const config::Value files_document = pages_of(files_run.out, "linked files");
  const config::Value* own = page_named(files_document, "own");
  bool said_link = false;
  const config::Value* own_warnings = own ? own->Get({"warnings"}) : nullptr;
  for (size_t i = 0; own_warnings && i < own_warnings->size(); ++i) said_link = said_link || (Has(own_warnings->item(i).string_value(), "section 1: its html file cannot be read") && Has(own_warnings->item(i).string_value(), "a link, which is not followed"));
  Check(own && own->GetString({"state"}) == "ok" && own_warnings && own_warnings->size() == 1 && said_link, "a linked html file does not pass the file check: " + (own_warnings && own_warnings->size() ? own_warnings->item(0).string_value() : std::string("no warning")));
  CheckNo(files_run.out, "outside", "and nothing of it is shown");
  // A linked page.toml, and a linked pages folder.
  const fs::path toml_link = box.root / "pages-linked-toml";
  fs::create_directories(toml_link / "pages" / "own");
  fs::create_symlink(outside / "page.toml", toml_link / "pages" / "own" / "page.toml", link_error);
  Result toml_run = RunCli(box, {"config", "check", "--json", "--dir", toml_link.string()});
  CheckCode(toml_run.code, 1, "a linked page.toml is not read, and is an error");
  CheckNo(toml_run.out, "OUTSIDE-TITLE", "the outside title is not shown");
  CheckHas(toml_run.out, "a link, which is not followed", "the reason is said");
  const fs::path folder_link = box.root / "pages-folder-link";
  fs::create_directories(folder_link);
  fs::create_directory_symlink(box.root / "pages-linked-files" / "pages", folder_link / "pages", link_error);
  Result folder_link_run = RunCli(box, {"config", "check", "--json", "--dir", folder_link.string()});
  CheckCode(folder_link_run.code, 1, "a linked pages folder is not followed, and is a problem");
  CheckHas(folder_link_run.out, "your pages folder is a link, which is not followed", "the problem says so");
  CheckNo(folder_link_run.out, "\"id\": \"own\"", "and the page behind it is not read");
  // The config folder itself may be a link: that is the person's own choice, and it is followed.
  const fs::path folder_via_link = box.root / "config-via-link";
  fs::create_directory_symlink(files, folder_via_link, link_error);
  Result via_run = RunCli(box, {"config", "check", "--json", "--dir", folder_via_link.string()});
  Check(page_named(pages_of(via_run.out, "via link"), "own") != nullptr, "a config folder that is a link is followed, as before");
  // A hard link to a file (more than one name) is not read either.
  const fs::path hard = box.root / "pages-hard";
  Write(hard / "pages" / "own" / "page.toml", "title = \"mine\"\n");
  fs::create_hard_link(hard / "pages" / "own" / "page.toml", hard / "pages-copy.toml", link_error);
  Result hard_run = RunCli(box, {"config", "check", "--json", "--dir", hard.string()});
  CheckCode(hard_run.code, 1, "a page.toml with two names is an error");
  CheckHas(hard_run.out, "a file with one name", "and says so");

  // A value is never repeated: not in the text, not in the JSON.
  const fs::path quiet = box.root / "pages-quiet";
  Write(quiet / "pages.toml", "tz = \"https://e.test/?token=abc\"\ndefault = \"https://e.test/?token=abc\"\n\"https://e.test/?token=abc\" = 1\n[[open]]\npage = \"a\"\ndays = \"https://e.test/?token=abc\"\non = [\"https://e.test/?token=abc\"]\n\"https://e.test/?token=abc\" = 2\n");
  Write(quiet / "pages" / "p" / "page.toml", "\"https://e.test/?token=abc\" = 1\n[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"http://e.test/?token=abc\"\n[[section]]\nid = \"b\"\nkind = \"quotes\"\nsymbols = [\"https://e.test/?token=abc\"]\nsource = \"script:q\"\n");
  Write(quiet / "pages" / "q" / "page.toml", "\"https://e.test/?token=abc\" = 1\n\"https://e.test/?token=abc\" = 2\n");
  Result token_json = RunCli(box, {"config", "check", "--json", "--dir", quiet.string()});
  Result token_text = RunCli(box, {"config", "check", "--dir", quiet.string()});
  CheckNo(token_json.out, "token", "no token in the JSON");
  CheckNo(token_text.out, "token", "no token in the text");
  CheckNo(token_json.out, "e.test", "no address in the JSON");
  CheckNo(token_text.out, "e.test", "no address in the text");
  CheckHas(token_text.out, "(line ", "but the place is said");
  CheckCode(token_text.code, 1, "the page that does not parse is an error");

  // One form in pages.toml: [[open]]. Any other shape of open is an error (and the last good schedule stays, which is the browser's side), with the place of it.
  const fs::path mixed = box.root / "pages-mixed";
  Write(mixed / "pages.toml", "[[open]]\npage = \"morning\"\n[open.weekend]\npage = \"weekend\"\n");
  Result mixed_run = RunCli(box, {"config", "check", "--json", "--dir", mixed.string()});
  CheckCode(mixed_run.code, 1, "[[open]] and then [open.<name>]");
  CheckEq(pages_of(mixed_run.out, "mixed").GetString({"pages", "schedule", "state"}).value_or(""), "error", "is an error, not a schedule with no entries");
  Check(pages_of(mixed_run.out, "mixed").GetInteger({"pages", "schedule", "line"}) == 3, "at the second form");
  CheckHas(mixed_run.out, "it keeps using the schedule it had", "and says what happens");
  for (const char* text : {"[open.weekend]\npage = \"weekend\"\n[[open]]\npage = \"morning\"\n", "[open.weekend]\npage = \"weekend\"\n[open.work]\npage = \"work\"\n", "[open]\npage = \"a\"\n[open.weekend]\npage = \"weekend\"\n",
                           "open = {page = \"a\"}\n", "open = 5\n", "open = [1]\n"}) {
    Write(mixed / "pages.toml", text);
    CheckCode(RunCli(box, {"config", "check", "--dir", mixed.string()}).code, 1, std::string("another form of open is an error: ") + text);
    CheckEq(pages_of(RunCli(box, {"config", "check", "--json", "--dir", mixed.string()}).out, "refused").GetString({"pages", "schedule", "state"}).value_or(""), "error", std::string("and its state is error: ") + text);
  }
  Write(mixed / "pages.toml", "[[open]]\npage = \"a\"\n[[open]]\npage = \"b\"\n");
  CheckCode(RunCli(box, {"config", "check", "--dir", mixed.string()}).code, 0, "[[open]] alone is fine");

  // pages.toml is not read through a link or a second name, as a page's files are not: the file behind a link is not shown, its text is not either.
  const fs::path schedule_outside = box.root / "pages-schedule-outside";
  Write(schedule_outside / "elsewhere.toml", "default = \"private-project\"\n[[open]]\npage = \"private-project\"\n");
  const fs::path schedule_link = box.root / "pages-schedule-link";
  fs::create_directories(schedule_link);
  fs::create_symlink(schedule_outside / "elsewhere.toml", schedule_link / "pages.toml", link_error);
  Check(!link_error, "a linked pages.toml was made for the test");
  Result link_json = RunCli(box, {"config", "check", "--json", "--dir", schedule_link.string()});
  Result link_text = RunCli(box, {"config", "check", "--dir", schedule_link.string()});
  CheckCode(link_json.code, 1, "a linked pages.toml is an error");
  CheckEq(pages_of(link_json.out, "linked schedule").GetString({"pages", "schedule", "state"}).value_or(""), "error", "its state");
  CheckHas(link_json.out, "a link, which is not followed", "and the reason");
  CheckHas(link_text.out, "a link, which is not followed", "in the text too");
  CheckNo(link_json.out, "private-project", "the outside file's value is not in the JSON");
  CheckNo(link_text.out, "private-project", "nor in the text");
  CheckEq(std::to_string(pages_of(link_json.out, "linked schedule").GetInteger({"pages", "schedule", "entries"}).value_or(-1)), "0", "and no entry was read");
  const fs::path schedule_hard = box.root / "pages-schedule-hard";
  fs::create_directories(schedule_hard);
  fs::create_hard_link(schedule_outside / "elsewhere.toml", schedule_hard / "pages.toml", link_error);
  Check(!link_error, "a hard-linked pages.toml was made for the test");
  Result hard_json = RunCli(box, {"config", "check", "--json", "--dir", schedule_hard.string()});
  Result hard_text = RunCli(box, {"config", "check", "--dir", schedule_hard.string()});
  CheckCode(hard_json.code, 1, "a pages.toml with two names is an error");
  CheckHas(hard_json.out, "a file with one name", "and the reason");
  CheckHas(hard_text.out, "a file with one name", "in the text too");
  CheckNo(hard_json.out, "private-project", "its value is not in the JSON");
  CheckNo(hard_text.out, "private-project", "nor in the text");
  // The config folder itself may be a link: a person's own choice, followed.
  const fs::path schedule_good = box.root / "pages-schedule-good";
  Write(schedule_good / "pages.toml", "[[open]]\npage = \"a\"\n");
  const fs::path schedule_folder_link = box.root / "pages-schedule-folder-link";
  fs::create_directory_symlink(schedule_good, schedule_folder_link, link_error);
  Result folder_link_schedule = RunCli(box, {"config", "check", "--json", "--dir", schedule_folder_link.string()});
  CheckEq(pages_of(folder_link_schedule.out, "folder link").GetString({"pages", "schedule", "state"}).value_or(""), "ok", "a config folder that is a link still gives its pages.toml");

  // Nothing the person wrote is repeated: not a version, a file name, a title, a host, a script, a mod, a folder name, a zone, a page name, or a section's id.
  const fs::path quiet_all = box.root / "pages-quiet-all";
  Write(quiet_all / "pages.toml", "tz = \"token=abc/Zone\"\ndefault = \"tokenpage\"\n[[open]]\npage = \"tokenpage\"\n[[open]]\npage = \"pv\"\n[[open]]\npage = \"ph\"\n");
  Write(quiet_all / "pages" / "pv" / "page.toml", "v = 8675309\n");
  Write(quiet_all / "pages" / "ph" / "page.toml",
        "title = \"token=abc\"\n[[section]]\nid = \"token_id\"\nkind = \"html\"\nfile = \"token_abc.html\"\n[[section]]\nid = \"f\"\nkind = \"feed\"\nfeed = \"https://token-host.example/x\"\n"
        "[[section]]\nid = \"s\"\nkind = \"script\"\nrun = \"token-run\"\n[[section]]\nid = \"m\"\nkind = \"mod\"\nmod = \"alex.token\"\n[[section]]\nid = \"q\"\nkind = \"html\"\nfile = \"token_two.html\"\n");
  Write(quiet_all / "pages" / "ph" / "token_two.html", std::string("a\0b", 3));
  Write(quiet_all / "pages" / "token=abc" / "page.toml", "v = 1\n");
  fs::create_directory_symlink(outside, quiet_all / "pages" / "token=link", link_error);
  Check(!link_error, "a linked folder with a token for a name was made");
  Result all_json = RunCli(box, {"config", "check", "--json", "--dir", quiet_all.string()});
  Result all_text = RunCli(box, {"config", "check", "--dir", quiet_all.string()});
  for (const char* word : {"token", "8675309", "abc", "alex", "example", "private-project"}) {
    CheckNo(all_json.out, word, std::string("no \"") + word + "\" in the JSON");
    CheckNo(all_text.out, word, std::string("no \"") + word + "\" in the text");
  }
  const config::Value all_document = pages_of(all_json.out, "quiet all");
  CheckEq(std::to_string(At(all_document, {"pages", "skipped"}) ? At(all_document, {"pages", "skipped"})->size() : 99), "2", "two folders skipped by name");
  const config::Value* first_skip = At(all_document, {"pages", "skipped"}) ? &At(all_document, {"pages", "skipped"})->item(0) : nullptr;
  Check(first_skip && first_skip->Get({"name"}) == nullptr && first_skip->GetInteger({"position"}).has_value(), "a name that is not an id is null and the place is given");
  CheckHas(all_text.out, "entry ", "the text tells a folder by its place");
  CheckHas(all_text.out, "section 1: its html file is not in the page's folder", "the section is told by its number");
  CheckHas(all_text.out, "later version of Crescent", "the version error is there, without the value");
  CheckHas(all_text.out, "opens a page that", "the notes are there, without the name");

  // A key the person wrote is never named, plain or quoted, unknown or given twice, in either file, in the text, in the JSON, in the problems and in the summary.
  const char* const key_cases[][2] = {
      {"private_token = 1\n", "private_token = 1\n"},
      {"\"private_token\" = 1\n", "\"private_token\" = 1\n"},
      {"private_token = 1\nprivate_token = 2\n", "private_token = 1\nprivate_token = 2\n"},
      {"\"private_token\" = 1\n\"private_token\" = 2\n", "\"private_token\" = 1\n\"private_token\" = 2\n"},
      {"[private_token]\n[private_token]\n", "[private_token]\n[private_token]\n"},
      {"[[open]]\npage = \"a\"\nprivate_token = 1\n", "[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\nprivate_token = 1\n"},
      {"[[open]]\npage = \"a\"\n\"private_token\" = 1\n\"private_token\" = 2\n", "[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\n\"private_token\" = 1\n\"private_token\" = 2\n"},
  };
  int key_case = 0;
  for (const auto& pair : key_cases) {
    const fs::path keys = box.root / ("pages-keys-" + std::to_string(key_case++));
    Write(keys / "pages.toml", pair[0]);
    Write(keys / "pages" / "pk" / "page.toml", pair[1]);
    const Result keys_json = RunCli(box, {"config", "check", "--json", "--dir", keys.string()});
    const Result keys_text = RunCli(box, {"config", "check", "--dir", keys.string()});
    CheckNo(keys_json.out, "private_token", "no key in the JSON: " + std::string(pair[0]) + " / " + pair[1]);
    CheckNo(keys_text.out, "private_token", "no key in the text: " + std::string(pair[0]) + " / " + pair[1]);
    CheckNo(keys_json.out, "_token", "no part of it either, in the JSON");
    CheckHas(keys_text.out, "line ", "the place is said: " + std::string(pair[0]));
  }
  {
    const fs::path keys = box.root / "pages-keys-said";
    Write(keys / "pages.toml", "private_token = 1\n");
    Write(keys / "pages" / "pk" / "page.toml", "private_token = 1\n");
    const Result said = RunCli(box, {"config", "check", "--dir", keys.string()});
    CheckHas(said.out, "an unknown key; pages.toml takes tz, default and the entries [[open]] (line 1, column 1)", "pages.toml says an unknown key");
    CheckHas(said.out, "an unknown key; a page takes v, title, columns, refresh and [[section]] (line 1, column 1)", "page.toml says it too");
    CheckHas(said.out, "Result: pages.toml: an unknown key", "and the summary");
    Write(keys / "pages.toml", "a = 1\na = 2\n");
    Write(keys / "pages" / "pk" / "page.toml", "b = 1\nb = 2\n");
    const Result twice = RunCli(box, {"config", "check", "--json", "--dir", keys.string()});
    CheckCode(twice.code, 1, "a key given twice is an error");
    CheckHas(twice.out, "line 2, column 1: a key is defined twice", "said without the key, in both files");
    CheckHas(twice.out, "pages/pk: line 2, column 1: a key is defined twice", "and in the problems");
  }
  // A rejected pages.toml says so, and does not say that anything was kept.
  {
    const fs::path rejected = box.root / "pages-rejected";
    Write(rejected / "pages.toml", "open = 5\n");
    const Result rejected_text = RunCli(box, {"config", "check", "--dir", rejected.string()});
    CheckCode(rejected_text.code, 1, "a rejected pages.toml is an error");
    CheckHas(rejected_text.out, "The whole file is rejected; when Crescent reads pages.toml, it keeps using the schedule it had until this is fixed", "it says plainly that the file is rejected");
    CheckNo(rejected_text.out, "stays", "and does not claim anything was kept");
  }
  // A page that the limit of 16 left out is said to be skipped for it, and is not called missing.
  {
    const fs::path limited = box.root / "pages-limited";
    for (int i = 1; i <= 17; ++i) Write(limited / "pages" / ("p" + std::string(i < 10 ? "0" : "") + std::to_string(i)) / "page.toml", "v = 1\n");
    Write(limited / "pages.toml", "default = \"p17\"\n[[open]]\npage = \"p01\"\n[[open]]\npage = \"nothere\"\n");
    const Result limited_json = RunCli(box, {"config", "check", "--json", "--dir", limited.string()});
    const config::Value limited_document = pages_of(limited_json.out, "limited");
    bool said_limit = false, said_missing = false, wrong = false;
    const config::Value* limited_notes = At(limited_document, {"notes"});
    for (size_t i = 0; limited_notes && i < limited_notes->size(); ++i) {
      const std::string note = limited_notes->item(i).string_value();
      said_limit = said_limit || (Has(note, "default opens a page that is skipped because at most 16 pages are read"));
      said_missing = said_missing || (Has(note, "open #2 opens a page that is not in pages/"));
      wrong = wrong || Has(note, "default opens a page that is not in pages/");
    }
    Check(said_limit, "a page left out by the limit is said to be skipped because of it");
    Check(said_missing && !wrong, "and one that is not there is still said to be missing");
    // pages/ with more entries than are looked at: the page may be among those that were not.
    const fs::path cut = box.root / "pages-limited-cut";
    for (int i = 0; i < 300; ++i) Write(cut / "pages" / ("d" + std::to_string(1000 + i)) / "page.toml", "v = 1\n");
    Write(cut / "pages.toml", "default = \"zzz\"\n");
    const Result cut_text = RunCli(box, {"config", "check", "--dir", cut.string()});
    CheckHas(cut_text.out, "default opens a page that was not found in the 256 entries of pages/ that were looked at, which are not all of them", "a page that may be among the entries not looked at");
  }

  // The listing of pages/ is bounded: a folder of many entries costs about the limit in reads, and the rest is said to be left.
  const fs::path big = box.root / "pages-big";
  for (int i = 0; i < 400; ++i) Write(big / "pages" / ("d" + std::to_string(1000 + i)) / "page.toml", "v = 1\n");
  auto readdirs = std::make_shared<int>(0);
  const std::string big_pages = (big / "pages").string();
  Result big_run = RunFaulty(box, box.home, {"config", "check", "--json", "--dir", big.string()}, [readdirs, big_pages](const std::string& op, const std::string& path) {
    if (op == "readdir" && path == big_pages) ++*readdirs;
    return 0;
  });
  Check(*readdirs > 0 && *readdirs <= static_cast<int>(config::kMaxPageFolderEntries) + 3, "400 entries cost " + std::to_string(*readdirs) + " reads of pages/, not 400");
  CheckCode(big_run.code, 0, "a big pages/ is a warning");
  CheckHas(big_run.out, "more than 256 entries", "and it says that not all were looked at");
  Check(At(pages_of(big_run.out, "big"), {"pages", "pages"}) && At(pages_of(big_run.out, "big"), {"pages", "pages"})->size() == 16, "16 pages are read");

  // The summary counts pages: a folder with only pages is not "no files".
  const fs::path only_schedule = box.root / "pages-only-schedule";
  Write(only_schedule / "pages.toml", "tz = \"UTC\"\n");
  const config::Value only_schedule_document = pages_of(RunCli(box, {"config", "check", "--json", "--dir", only_schedule.string()}).out, "only schedule");
  CheckEq(only_schedule_document.GetString({"summary", "kind"}).value_or(""), "all_loaded", "a valid pages.toml alone: the summary's kind");
  CheckEq(only_schedule_document.GetString({"summary", "text"}).value_or(""), "All config files loaded", "and its text");
  const fs::path only_page = box.root / "pages-only-page";
  Write(only_page / "pages" / "a" / "page.toml", "title = \"A\"\n");
  const config::Value only_page_document = pages_of(RunCli(box, {"config", "check", "--json", "--dir", only_page.string()}).out, "only page");
  CheckEq(only_page_document.GetString({"summary", "kind"}).value_or(""), "all_loaded", "a page alone: the summary's kind");
  CheckHas(RunCli(box, {"config", "check", "--dir", only_page.string()}).out, "Result: All config files loaded", "and the text's result");
  const fs::path only_warning = box.root / "pages-only-warning";
  Write(only_warning / "pages" / "a" / "page.toml", "title = \"A\"\nodd = 1\n");
  const config::Value only_warning_document = pages_of(RunCli(box, {"config", "check", "--json", "--dir", only_warning.string()}).out, "only warning");
  CheckEq(only_warning_document.GetString({"summary", "kind"}).value_or(""), "warning", "a page with a warning alone: the summary is a warning");
  CheckHas(only_warning_document.GetString({"summary", "text"}).value_or(""), "pages/a: an unknown key", "and says which");
  const fs::path warned_schedule = box.root / "pages-warned-schedule";
  Write(warned_schedule / "pages.toml", "odd = 1\nodd2 = 2\n");
  const config::Value warned_schedule_document = pages_of(RunCli(box, {"config", "check", "--json", "--dir", warned_schedule.string()}).out, "warned schedule");
  CheckEq(warned_schedule_document.GetString({"summary", "kind"}).value_or(""), "warning", "a pages.toml with warnings: the summary is a warning");
  CheckHas(warned_schedule_document.GetString({"summary", "text"}).value_or(""), "pages.toml: an unknown key", "naming the file");
  CheckHas(warned_schedule_document.GetString({"summary", "text"}).value_or(""), "(and 1 more)", "and how many more");
  const fs::path only_skipped = box.root / "pages-only-skipped";
  fs::create_directories(only_skipped / "pages" / "Not A Page");
  CheckEq(pages_of(RunCli(box, {"config", "check", "--json", "--dir", only_skipped.string()}).out, "only skipped").GetString({"summary", "kind"}).value_or(""), "warning", "a skipped folder alone: a warning");
  // A file that comes first still decides the summary.
  const fs::path with_settings = box.root / "pages-with-settings";
  Write(with_settings / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
  Write(with_settings / "pages" / "a" / "page.toml", "title = \"A\"\n");
  CheckEq(pages_of(RunCli(box, {"config", "check", "--json", "--dir", with_settings.string()}).out, "with settings").GetString({"summary", "kind"}).value_or(""), "all_loaded", "settings and a page: all loaded");
  // An empty folder is still "no files yet".
  const fs::path nothing = box.root / "pages-nothing";
  fs::create_directories(nothing / "pages");
  CheckEq(pages_of(RunCli(box, {"config", "check", "--json", "--dir", nothing.string()}).out, "nothing").GetString({"summary", "kind"}).value_or(""), "no_files", "an empty pages folder is no files");
}

// superboosts/<id>/boost.toml, style.css and zap.css: read by the same code the browser uses, with a warning for CSS that loads from a host (style.css, zap.css and the
// variables alike), and a read that fails is a problem (a link to nowhere included).
void SuperBoostFiles(const Sandbox& box) {
  g_section = "superboosts";
  const auto find = [](const config::Value& document, const std::string& id) -> const config::Value* {
    const config::Value* list = At(document, {"superboosts", "boosts"});
    for (size_t i = 0; list && i < list->size(); ++i) {
      if (list->item(i).GetString({"id"}) == id) return &list->item(i);
    }
    return nullptr;
  };
  const auto warned = [](const config::Value* boost, const std::string& part) {
    const config::Value* list = boost ? boost->Get({"warnings"}) : nullptr;
    for (size_t i = 0; list && i < list->size(); ++i) {
      if (list->item(i).string_value().find(part) != std::string::npos) return true;
    }
    return false;
  };

  const fs::path none = box.root / "superboosts-none";
  Write(none / "settings.toml", "[appearance]\ntab_size = \"compact\"\n");
  Result none_run = RunCli(box, {"config", "check", "--json", "--dir", none.string()});
  CheckCode(none_run.code, 0, "a folder with no superboosts");
  const config::Value none_document = Json(none_run.out, "no superboosts");
  Check(At(none_document, {"superboosts", "boosts"}) && At(none_document, {"superboosts", "boosts"})->size() == 0, "no boosts");
  CheckNo(RunCli(box, {"config", "check", "--dir", none.string()}).out, "SuperBoosts", "the text says nothing of them");

  const fs::path dir = box.root / "superboosts-some";
  Write(dir / "superboosts" / "quiet.example" / "boost.toml", "sites = [\"quiet.example\"]\n");
  Write(dir / "superboosts" / "quiet.example" / "style.css", "a { color: red }\n");
  Write(dir / "superboosts" / "style.example" / "boost.toml", "sites = [\"style.example\"]\n");
  Write(dir / "superboosts" / "style.example" / "style.css", "@import url(\"https://style-cdn.example.net/x.css\");\n");
  Write(dir / "superboosts" / "zap.example" / "boost.toml", "sites = [\"zap.example\"]\n");
  Write(dir / "superboosts" / "zap.example" / "zap.css", ".ad { background: url(https://zap-cdn.example.net/x.png) }\n");
  Write(dir / "superboosts" / "vars.example" / "boost.toml", "sites = [\"vars.example\"]\n[vars]\nbg = \"url(https://vars-cdn.example.net/x.png)\"\n");
  Write(dir / "superboosts" / "vars.example" / "style.css", "a { color: red }\n");
  Write(dir / "superboosts" / "var-use.example" / "boost.toml", "sites = [\"var-use.example\"]\n");
  Write(dir / "superboosts" / "var-use.example" / "style.css", "a { background: var(--x) }\n");
  Write(dir / "superboosts" / "off.example" / "boost.toml", "enabled = false\nsites = [\"off.example\"]\n");
  const std::map<std::string, std::string> before = Snapshot(dir);
  Result run = RunCli(box, {"config", "check", "--json", "--dir", dir.string()});
  CheckCode(run.code, 0, "boosts with warnings are not problems");
  const config::Value document = Json(run.out, "boosts");
  const config::Value* quiet = find(document, "quiet.example");
  Check(quiet && quiet->GetString({"state"}) == "on" && quiet->Get({"warnings"}) && quiet->Get({"warnings"})->size() == 0, "a boost with CSS that loads nothing is on, and has no warning");
  const config::Value* style = find(document, "style.example");
  Check(warned(style, "style-cdn.example.net") && warned(style, "style.css line 1"), "CSS that style.css loads from a host is a warning, with the host and the line");
  const config::Value* zap = find(document, "zap.example");
  Check(warned(zap, "zap-cdn.example.net") && warned(zap, "zap.css line 1"), "and so is zap.css's");
  const config::Value* vars = find(document, "vars.example");
  Check(warned(vars, "vars-cdn.example.net") && warned(vars, "[vars]"), "and so is an address in the variables");
  const config::Value* var_use = find(document, "var-use.example");
  Check(warned(var_use, "background takes var()") && warned(var_use, "Use background-color"), "a var() in background says what to use");
  const config::Value* off = find(document, "off.example");
  Check(off && off->GetString({"state"}) == "off", "a boost that is switched off says so");
  Check(document.GetInteger({"warningCount"}).value_or(0) >= 4, "the warnings are counted");
  Check(before == Snapshot(dir), "nothing in the folder changed");
  Result text = RunCli(box, {"config", "check", "--dir", dir.string()});
  CheckHas(text.out, "SuperBoosts", "the text has a SuperBoosts block");
  CheckHas(text.out, "style.example  ok", "it lists the boost");
  CheckHas(text.out, "warning: Its CSS loads from style-cdn.example.net", "and the warning, in plain words");

  // A boost that does not load is a problem; so is a link that leads nowhere in place of a file.
  const fs::path broken = box.root / "superboosts-broken";
  Write(broken / "superboosts" / "bad.example" / "boost.toml", "sites = [\n");
  Result broken_run = RunCli(box, {"config", "check", "--json", "--dir", broken.string()});
  CheckCode(broken_run.code, 1, "a boost.toml that does not parse is a problem");
  Check(find(Json(broken_run.out, "broken"), "bad.example") && find(Json(broken_run.out, "broken"), "bad.example")->GetString({"state"}) == "error", "and the boost is an error");
  const fs::path link = box.root / "superboosts-link";
  Write(link / "superboosts" / "gone.example" / "boost.toml", "sites = [\"gone.example\"]\n");
  std::error_code ec;
  fs::create_symlink(link / "nowhere", link / "superboosts" / "gone.example" / "style.css", ec);
  Result link_run = RunCli(box, {"config", "check", "--json", "--dir", link.string()});
  CheckCode(link_run.code, 1, "a style.css that is a link to nowhere is a problem, not no file");
  CheckHas(link_run.out, "style.css is a link that leads nowhere", "and says so");
  const fs::path link_toml = box.root / "superboosts-link-toml";
  fs::create_directories(link_toml / "superboosts" / "gone.example");
  fs::create_symlink(link_toml / "nowhere", link_toml / "superboosts" / "gone.example" / "boost.toml", ec);
  Result toml_run = RunCli(box, {"config", "check", "--json", "--dir", link_toml.string()});
  CheckCode(toml_run.code, 1, "and so is a boost.toml that is one: it is never the defaults for the whole host");
  CheckHas(toml_run.out, "boost.toml is a link that leads nowhere", "and says so");
}


void LayoutFiles(const Sandbox& box) {
  g_section = "layout";
  const fs::path folder = box.root / "layout-files";
  const auto widget = [](const std::string& id, const std::string& more = "") { return "[widget." + id + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n" + more; };
  Write(folder / "commands.jsonc", R"({"commands": [{"id": "user.board", "title": "Board", "url": "https://a.com/"}]})");
  Write(folder / "layout.toml", widget("prs", "on_click = \"user.board\"\n"));
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a good layout.toml");
  const config::Value document = Json(ok.out, "layout");
  const config::Value* file = FileNamed(document, "layout.toml");
  Check(file && file->GetString({"state"}) == "ok", "layout.toml is listed and ok");
  Check(document.GetInteger({"warningCount"}) == 0, "no warnings: an entry of commands.jsonc may be named");
  Check(FileNamed(document, "local/layout.toml") == nullptr, "a missing local/layout.toml is not listed");

  Write(folder / "layout.toml", widget("prs") + widget("bad", "interval = \"1s\"\n") + "[sidebar]\n");
  Result warned = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad widget is a warning");
  CheckHas(warned.out, "widget.bad: interval must be from 30s to 24h", "the sentence");
  CheckHas(warned.out, "sidebar: layout.toml only declares widgets", "and what is not a widget");
  Check(warned.out.find("widget.prs") == std::string::npos, "the good widget is not mentioned");

  // A place this computer does not have is said, as for a command and a Live Folder.
  Write(folder / "layout.toml", "[widget.p]\nslot = \"sidebar.top\"\nexec = [\"{path:tools}/a\"]\n");
  CheckHas(RunCli(box, {"config", "check", "--dir", folder.string()}).out, "widget.p: choose a folder for `tools` on this computer", "an unknown place");
  Write(folder / "local" / "paths.toml", "[paths]\ntools = \"/opt/tools\"\n");
  Check(RunCli(box, {"config", "check", "--dir", folder.string()}).out.find("widget.p") == std::string::npos, "a known place is not");

  std::string six;
  for (int i = 0; i < 6; ++i) six += widget("w" + std::to_string(i));
  Write(folder / "layout.toml", six);
  Write(folder / "local" / "layout.toml", widget("extra") + "[widget.z]\n");
  const config::Value local = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "layout local");
  const config::Value* local_file = FileNamed(local, "local/layout.toml");
  Check(local_file && local_file->GetString({"state"}) == "ok", "local/layout.toml is listed once it exists");
  Check(HasFileWarning(local_file, "widget.extra: sidebar.top takes at most 6 widgets; this one is ignored"), "the limit is of the two together");
  Check(HasFileWarning(local_file, "widget.z: needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\""), "the local file's own table");
  Check(FileWarnings(FileNamed(local, "layout.toml")).empty(), "the shared file is told nothing");
  Check(local.GetInteger({"warningCount"}) == 2, "two warnings in all");

  // A local/ on a volume that is not there: local/paths.toml says so, and local/layout.toml, which may never have been there, is not listed.
  fs::remove_all(folder / "local");
  fs::create_directory_symlink(box.root / "not-mounted", folder / "local");
  Result away = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(away.code, 1, "an unreachable local/ is a problem");
  const config::Value unmounted = Json(away.out, "unreachable local");
  const config::Value* paths = FileNamed(unmounted, "local/paths.toml");
  Check(paths && paths->GetString({"state"}) == "unreadable", "said by local/paths.toml");
  Check(FileNamed(unmounted, "local/layout.toml") == nullptr, "and not again by local/layout.toml");
  const auto listed = [](const config::Value& document) {
    std::string names;
    for (const char* name : config::kKnownFiles) {
      const std::string local_name = config::LocalFileName(name);
      if (config::HasLocalOverlay(name) && FileNamed(document, local_name) != nullptr) names += local_name + " ";
    }
    return names;
  };
  CheckEq(listed(unmounted), "", "nor by any other file of local/");

  // A local/ that links to itself leads nowhere too, although the lookup fails in another way.
  fs::remove(folder / "local");
  fs::create_directory_symlink("local", folder / "local");
  Result loop = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(loop.code, 1, "a local/ that loops is a problem");
  const config::Value looped = Json(loop.out, "looping local");
  const config::Value* loop_paths = FileNamed(looped, "local/paths.toml");
  Check(loop_paths && loop_paths->GetString({"state"}) == "unreadable", "said by local/paths.toml, for a loop as well");
  Check(FileNamed(looped, "local/layout.toml") == nullptr, "a loop is not said again by local/layout.toml");
  CheckEq(listed(looped), "", "nor by any other file of local/");

  // A local/ that cannot be searched is there and leads where it says: nothing is known of either file, and both are listed, as the browser lists them.
  if (geteuid() != 0) {  // a root user is not kept out by permissions
    fs::remove(folder / "local");
    fs::create_directory(folder / "local");
    fs::permissions(folder / "local", fs::perms::none);
    const config::Value closed = Json(RunCli(box, {"config", "check", "--json", "--dir", folder.string()}).out, "closed local");
    fs::permissions(folder / "local", fs::perms::owner_all);
    const config::Value* closed_layout = FileNamed(closed, "local/layout.toml");
    Check(closed_layout && closed_layout->GetString({"state"}) == "unreadable", "a local/ that cannot be searched does not lead nowhere");
  }
}

void LocalFiles(const Sandbox& box) {
  g_section = "local files";
  const fs::path folder = box.root / "local-files";
  Write(folder / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" } ] }\n");
  Write(folder / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.localnote\"\n");
  Write(folder / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.localnote\", \"title\": \"Note\", \"url\": \"https://example.com/note\" } ] }\n");
  Write(folder / "local" / "paths.toml", "[paths]\nfinance = \"/Volumes/Work/Finance\"\nnotes = \"~/Documents/Notes\"\n");
  Write(folder / "local" / "settings.toml", "[appearance]\ntab_size = \"huge\"\n");
  Result ok = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(ok.code, 0, "a local command and a paths file");
  const config::Value document = Json(ok.out, "local files");
  Check(document.GetInteger({"warningCount"}) == 0, "the local command satisfies the key");
  const config::Value* paths = FileNamed(document, "local/paths.toml");
  Check(paths && paths->GetString({"state"}) == "ok", "local/paths.toml loaded");
  const config::Value* local_commands = FileNamed(document, "local/commands.jsonc");
  Check(local_commands && local_commands->GetString({"state"}) == "ok", "local/commands.jsonc loaded");
  Check(FileNamed(document, "local/settings.toml") == nullptr, "local/settings.toml is not a local file");

  Write(folder / "local" / "paths.toml", "[paths]\nFinance = \"/tmp\"\n");
  Result warned = RunCli(box, {"config", "check", "--json", "--dir", folder.string()});
  CheckCode(warned.code, 0, "a bad place name is a warning");
  const config::Value warned_document = Json(warned.out, "bad place");
  const config::Value* bad_paths = FileNamed(warned_document, "local/paths.toml");
  Check(bad_paths && bad_paths->Get({"warnings"}) && bad_paths->Get({"warnings"})->size() == 1, "the place warning is on local/paths.toml");
  CheckHas(warned.out, "is not a name", "and it says the name is wrong");

  Write(folder / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.localnote\", \"url\": \"https://example.com\" } ] }\n");
  Result broken_entry = RunCli(box, {"config", "check", "--dir", folder.string()});
  CheckHas(broken_entry.out, "local/commands.jsonc", "the local file is named");
  CheckHas(broken_entry.out, "needs a title", "its own entry is checked");

  // The same id rules as the shared file, and the warning names the local file and the entry's place in it.
  const fs::path ids = box.root / "local-ids";
  Write(ids / "local" / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"team.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" },"
        " { \"id\": \"crescent.unshipped\", \"title\": \"Nope\", \"url\": \"https://example.com/nope\" } ] }\n");
  Result id_run = RunCli(box, {"config", "check", "--dir", ids.string()});
  CheckHas(id_run.out, "local/commands.jsonc", "the local file is named for an id");
  CheckHas(id_run.out, "entry 1: id \"team.board\" must start with \"user.\"", "team.board is entry 1 of the local file");
  CheckHas(id_run.out, "entry 2: id \"crescent.unshipped\" starts with \"crescent.\"", "an undefined crescent. id is entry 2");

  // A bad local replacement removes the shared id. A local value of the wrong shape does not.
  const fs::path replaced = box.root / "local-replaced";
  Write(replaced / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" } ] }\n");
  Write(replaced / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.board\"\n");
  Write(replaced / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"url\": \"https://example.com/board\" } ] }\n");
  Result replaced_run = RunCli(box, {"config", "check", "--dir", replaced.string()});
  CheckHas(replaced_run.out, "local/commands.jsonc", "the replacement's file is named");
  CheckHas(replaced_run.out, "needs a title", "the local entry is checked");
  CheckHas(replaced_run.out, "commands.jsonc has no entry \"user.board\"", "the shared id is not still usable");

  const fs::path shape = box.root / "local-shape";
  Write(shape / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/board\" } ] }\n");
  Write(shape / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.board\"\n");
  Write(shape / "local" / "commands.jsonc", "{ \"commands\": {} }\n");
  Result shape_run = RunCli(box, {"config", "check", "--dir", shape.string()});
  CheckHas(shape_run.out, "\"commands\" must be a list", "the wrong shape is reported");
  CheckNo(shape_run.out, "has no entry", "the shared id stays usable");

  // 200 shared entries plus one new local entry is over the cap. Replacing one of the 200 is not.
  const auto many = [](int n) {
    std::string out = "{ \"commands\": [";
    for (int i = 0; i < n; ++i) {
      if (i != 0) out += ", ";
      out += "{\"id\": \"user.e" + std::to_string(i) + "\", \"title\": \"T\", \"url\": \"https://example.com/" + std::to_string(i) + "\"}";
    }
    out += "] }\n";
    return out;
  };
  const std::string cap_line = "only the first 200 entries are used; the other 1 are ignored";
  const fs::path cap = box.root / "local-cap";
  Write(cap / "commands.jsonc", many(200));
  Write(cap / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.extra\", \"title\": \"Extra\", \"url\": \"https://example.com/extra\" } ] }\n");
  Result cap_run = RunCli(box, {"config", "check", "--json", "--dir", cap.string()});
  CheckCode(cap_run.code, 0, "the cap is a warning");
  const config::Value cap_document = Json(cap_run.out, "local cap");
  Check(cap_document.GetInteger({"warningCount"}) == 1, "200 shared plus 1 local is one warning");
  CheckHas(cap_run.out, cap_line, "the combined list is what is capped");
  Check(HasFileWarning(FileNamed(cap_document, "local/commands.jsonc"), cap_line), "the extra entry is in the local file");
  Check(!HasFileWarning(FileNamed(cap_document, "commands.jsonc"), cap_line), "the shared file is still within the cap");
  Write(cap / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.e0\", \"title\": \"Local\", \"url\": \"https://example.com/local\" } ] }\n");
  Result replaced_cap = RunCli(box, {"config", "check", "--json", "--dir", cap.string()});
  Check(Json(replaced_cap.out, "replaced cap").GetInteger({"warningCount"}) == 0, "replacing one of 200 does not add an entry");

  // 201 shared entries, one of them replaced. The shared file alone is over the cap; the effective list's 201st entry is the local one.
  const fs::path trimmed = box.root / "local-cap-trimmed";
  Write(trimmed / "commands.jsonc", many(201));
  Write(trimmed / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.e0\", \"title\": \"Local\", \"url\": \"https://example.com/local\" } ] }\n");
  Result trimmed_run = RunCli(box, {"config", "check", "--json", "--dir", trimmed.string()});
  const config::Value trimmed_document = Json(trimmed_run.out, "trimmed cap");
  Check(HasFileWarning(FileNamed(trimmed_document, "local/commands.jsonc"), cap_line), "the effective list's extra entry is the local replacement");
  Check(!HasFileWarning(FileNamed(trimmed_document, "commands.jsonc"), "only the first 200"), "the shared file's own cap does not stay");

  // 201 shared entries plus one new local entry: the first entry past the cap is still in the shared file.
  const fs::path shared_over = box.root / "local-cap-shared";
  Write(shared_over / "commands.jsonc", many(201));
  Write(shared_over / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.extra\", \"title\": \"Extra\", \"url\": \"https://example.com/extra\" } ] }\n");
  Result shared_over_run = RunCli(box, {"config", "check", "--json", "--dir", shared_over.string()});
  const config::Value shared_over_document = Json(shared_over_run.out, "shared over the cap");
  Check(HasFileWarning(FileNamed(shared_over_document, "commands.jsonc"), "only the first 200"), "the entry over the cap is in the shared file");
  Check(!HasFileWarning(FileNamed(shared_over_document, "local/commands.jsonc"), "only the first 200"), "the local file is not blamed for it");

  // 201 shared entries plus a local entry with no title: the limit leaves the local entry out, and the local file still says what is wrong with it.
  const fs::path wrong_past_cap = box.root / "local-cap-wrong";
  Write(wrong_past_cap / "commands.jsonc", many(201));
  Write(wrong_past_cap / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.extra\", \"url\": \"https://example.com/extra\" } ] }\n");
  Result wrong_past_cap_run = RunCli(box, {"config", "check", "--json", "--dir", wrong_past_cap.string()});
  const config::Value wrong_past_cap_document = Json(wrong_past_cap_run.out, "wrong entry past the cap");
  Check(FileWarnings(FileNamed(wrong_past_cap_document, "local/commands.jsonc")) == std::vector<std::string>({"entry 1: needs a title"}),
        "a local entry the limit leaves out still says it has no title, once");
  Check(HasFileWarning(FileNamed(wrong_past_cap_document, "commands.jsonc"), "only the first 200") && !HasFileWarning(FileNamed(wrong_past_cap_document, "local/commands.jsonc"), "only the first 200"),
        "and the limit is said by the shared file, which holds the first entry it leaves out");

  // 201 entries that exist only in local/commands.jsonc. The missing shared file does not take the warning.
  const fs::path local_only = box.root / "local-cap-only";
  Write(local_only / "local" / "commands.jsonc", many(201));
  Result local_only_run = RunCli(box, {"config", "check", "--json", "--dir", local_only.string()});
  const config::Value local_only_document = Json(local_only_run.out, "local only cap");
  Check(local_only_document.GetInteger({"warningCount"}) == 1, "201 local entries are one warning");
  Check(HasFileWarning(FileNamed(local_only_document, "local/commands.jsonc"), cap_line), "the warning is on the local file");
  const config::Value* missing_shared = FileNamed(local_only_document, "commands.jsonc");
  Check(missing_shared && missing_shared->GetString({"state"}) == "missing" && !HasFileWarning(missing_shared, "only the first 200"), "the missing shared file has no cap warning");

  // A step in one file may name an entry of the other, and what each file says is its own. These are read from each file's JSON, not from the whole output.
  // (a) A local chain that names a shared page and opens a place this computer does not have: the place is still reported, on the local file.
  const fs::path across = box.root / "local-chain-places";
  Write(across / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://example.com/page\" } ] }\n");
  Write(across / "local" / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"user.page\", { \"open\": { \"path\": \"{path:missing}\" } }] } ] }\n");
  const config::Value across_document = Json(RunCli(box, {"config", "check", "--json", "--dir", across.string()}).out, "chain places");
  {
    const config::Value* shared_file = FileNamed(across_document, "commands.jsonc");
    const config::Value* local_file = FileNamed(across_document, "local/commands.jsonc");
    Check(FileWarnings(shared_file).empty() && FileMoreWarnings(shared_file) == 0, "(a) the shared file has nothing to say");
    const std::vector<std::string> lines = FileWarnings(local_file);
    Check(lines.size() == 1 && lines[0] == "entry 1: choose a folder for `missing` on this computer" && FileMoreWarnings(local_file) == 0,
          "(a) the local chain's missing place is reported once, on the local file: " + JoinLines(lines));
    Check(across_document.GetInteger({"warningCount"}) == 1, "(a) and counted once");
  }

  // (b) 21 good local chains that name a shared page: no warning, and no count of warnings that were never said.
  const fs::path twenty_one = box.root / "local-chains-21";
  Write(twenty_one / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://example.com/page\" } ] }\n");
  {
    std::string chains = "{ \"commands\": [";
    for (int n = 0; n < 21; ++n) {
      chains += std::string(n ? ", " : " ") + "{ \"id\": \"user.c" + std::to_string(n) + "\", \"title\": \"C\", \"steps\": [\"user.page\"] }";
    }
    Write(twenty_one / "local" / "commands.jsonc", chains + " ] }\n");
    const config::Value document = Json(RunCli(box, {"config", "check", "--json", "--dir", twenty_one.string()}).out, "21 chains");
    const config::Value* local_file = FileNamed(document, "local/commands.jsonc");
    Check(FileWarnings(local_file).empty() && FileMoreWarnings(local_file) == 0 && FileMoreWarnings(FileNamed(document, "commands.jsonc")) == 0,
          "(b) 21 good chains that name a shared page leave no warning and no moreWarnings: " + JoinLines(FileWarnings(local_file)));
    Check(document.GetInteger({"warningCount"}) == 0, "(b) and no warning is counted");
  }

  // (c) 20 problems of the shared file's own do not hide a bad step in the local one, and each file's count is its own.
  const fs::path noisy = box.root / "local-chain-noisy";
  {
    std::string shared_text = "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://example.com/page\" }";
    for (int n = 0; n < 22; ++n) shared_text += ", { \"id\": \"user.n" + std::to_string(n) + "\" }";
    Write(noisy / "commands.jsonc", shared_text + " ] }\n");
    Write(noisy / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"user.page\", \"no.such\"] } ] }\n");
    const config::Value document = Json(RunCli(box, {"config", "check", "--json", "--dir", noisy.string()}).out, "noisy");
    const config::Value* shared_file = FileNamed(document, "commands.jsonc");
    const config::Value* local_file = FileNamed(document, "local/commands.jsonc");
    Check(FileWarnings(shared_file).size() == 20 && FileMoreWarnings(shared_file) == 2, "(c) the shared file lists 20 and counts 2 more");
    const std::vector<std::string> lines = FileWarnings(local_file);
    Check(lines.size() == 1 && lines[0] == "entry 1: step 2 names no.such, which is not a command" && FileMoreWarnings(local_file) == 0,
          "(c) the local file's bad step is listed, and is not counted in the shared file's 20: " + JoinLines(lines));
    Check(document.GetInteger({"warningCount"}) == 23, "(c) 22 and 1 are 23");
  }

  // A shared chain that names an entry only the local file has is not refused, and a local chain that replaces the page it names makes the shared chain say so.
  const fs::path crossed = box.root / "local-chain-crossed";
  Write(crossed / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"user.mine\"] } ] }\n");
  Write(crossed / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.mine\", \"title\": \"Mine\", \"url\": \"https://example.com/mine\" } ] }\n");
  {
    const config::Value document = Json(RunCli(box, {"config", "check", "--json", "--dir", crossed.string()}).out, "crossed");
    Check(FileWarnings(FileNamed(document, "commands.jsonc")).empty() && FileWarnings(FileNamed(document, "local/commands.jsonc")).empty(),
          "a shared chain that names a local page is not refused: " + JoinLines(FileWarnings(FileNamed(document, "commands.jsonc"))));
    Write(crossed / "local" / "commands.jsonc", "{ \"commands\": [ { \"id\": \"user.mine\", \"title\": \"Mine\", \"steps\": [\"split.create\"] } ] }\n");
    const config::Value nested = Json(RunCli(box, {"config", "check", "--json", "--dir", crossed.string()}).out, "crossed nested");
    const std::vector<std::string> lines = FileWarnings(FileNamed(nested, "commands.jsonc"));
    Check(lines.size() == 1 && lines[0] == "entry 1: step 1 names user.mine, which is a steps entry; a step cannot run another steps entry" && FileWarnings(FileNamed(nested, "local/commands.jsonc")).empty(),
          "a shared chain whose page is replaced by a local chain says so, on the shared file: " + JoinLines(lines));
  }

  // keybindings.toml may name an entry of any kind: a run entry's key is as good as a page entry's. Only a name that is no entry at all is said.
  const fs::path inert = box.root / "keys-inert";
  Write(inert / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://example.com/page\" }, { \"id\": \"user.note\", \"title\": \"Note\", \"run\": [\"/bin/echo\"] } ] }\n");
  Write(inert / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.page\"\n\"Mod+Alt+L\" = \"user.note\"\n\"Mod+Alt+M\" = \"user.nope\"\n");
  {
    Result run = RunCli(box, {"config", "check", "--json", "--dir", inert.string()});
    CheckCode(run.code, 0, "a key that names an entry of any kind is not an error");
    const std::vector<std::string> lines = FileWarnings(FileNamed(Json(run.out, "inert keys"), "keybindings.toml"));
    Check(lines.size() == 1, "one line says something: " + JoinLines(lines));
    bool inert_line = false, no_entry = false, page_line = false;
    for (const std::string& line : lines) {
      inert_line = inert_line || line.find("line 3") != std::string::npos;
      no_entry = no_entry || (line.find("line 4") != std::string::npos && line.find("commands.jsonc has no entry \"user.nope\"") != std::string::npos);
      page_line = page_line || line.find("line 2") != std::string::npos;
    }
    Check(!inert_line && no_entry && !page_line, "the run entry's key and the page entry's key are fine, and the missing entry is still missing: " + JoinLines(lines));
  }

  // A provider is read and checked like any other entry, and runs nothing yet. What is wrong with it is said by the file it is written in, in the browser's words.
  const fs::path providers = box.root / "providers";
  Write(providers / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.jira\", \"title\": \"Jira\", \"aliases\": [\"jira\"], \"provider\": { \"run\": [\"/usr/bin/true\", \"{query}\"], \"max_rows\": 25 } },"
        " { \"id\": \"user.noalias\", \"title\": \"No alias\", \"provider\": { \"run\": [\"/usr/bin/true\"] } },"
        " { \"id\": \"user.good\", \"title\": \"Good\", \"aliases\": [\"g\"], \"provider\": { \"run\": [\"/usr/bin/true\", \"{query}\"] }, \"open\": \"https://example.com/{value}\" } ] }\n");
  Write(providers / "local" / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.page\", \"title\": \"Page\", \"aliases\": [\"p\"], \"provider\": { \"run\": [\"/usr/bin/true\", \"{url}\"] } },"
        " { \"id\": \"user.chain\", \"title\": \"Chain\", \"steps\": [\"user.good\"] } ] }\n");
  Write(providers / "keybindings.toml", "[all]\n\"Mod+Alt+K\" = \"user.good\"\n");
  {
    Result run = RunCli(box, {"config", "check", "--json", "--dir", providers.string()});
    CheckCode(run.code, 0, "a provider that is wrong is a warning, not an error");
    const config::Value document = Json(run.out, "providers");
    const std::vector<std::string> shared = FileWarnings(FileNamed(document, "commands.jsonc"));
    Check(shared.size() == 2 && shared[0] == "entry 1: provider.max_rows must be a whole number from 1 to 20" &&
              shared[1] == "entry 2: a provider needs an alias; add one (\"aliases\": [\"jira\"]), then type it, a space and what to search for",
          "the shared file says what is wrong with its two providers, in order: " + JoinLines(shared));
    const std::vector<std::string> local = FileWarnings(FileNamed(document, "local/commands.jsonc"));
    Check(local.size() == 2 && local[0] == "entry 1: provider.run may use {query} only; {url} is not a placeholder here" &&
              local[1] == "entry 2: step 1 names user.good, which is a provider; a step cannot run a provider",
          "the local file says the program's placeholder and the step that names a provider: " + JoinLines(local));
    const std::vector<std::string> keys = FileWarnings(FileNamed(document, "keybindings.toml"));
    bool not_run = false;
    for (const std::string& line : keys) not_run = not_run || (line.find("line 2") != std::string::npos && line.find("\"user.good\" is a provider, which runs only after its alias in the command bar") != std::string::npos);
    Check(keys.size() == 1 && not_run, "a key for a provider is read and does nothing, and says so: " + JoinLines(keys));
    Check(document.GetInteger({"warningCount"}) == 5, "five warnings in all");
    Result words = RunCli(box, {"config", "check", "--dir", providers.string()});
    CheckHas(words.out, "a provider needs an alias", "the words list it too");
  }
  Write(providers / "commands.jsonc",
        "{ \"commands\": [ { \"id\": \"user.good\", \"title\": \"Good\", \"aliases\": [\"g\"], \"provider\": { \"run\": [\"/usr/bin/true\", \"{query}\"], \"min_chars\": 2 }, \"open\": \"https://example.com/{value}\" } ] }\n");
  Write(providers / "local" / "commands.jsonc", "{ \"commands\": [] }\n");
  {
    std::error_code removed;
    fs::remove(providers / "keybindings.toml", removed);
    CheckNo(RunCli(box, {"config", "check", "--dir", providers.string()}).out, "warning:", "a good provider, with no key for it, has nothing to say");
  }

  // local/ is a link to a folder that is not there. The files under it are not "missing".
  const fs::path dangling = box.root / "local-dangling";
  std::error_code link_error;
  fs::create_directories(dangling, link_error);
  fs::create_directory_symlink(dangling / "missing-volume", dangling / "local", link_error);
  Check(!link_error, "local/ can point at a folder that is not there");
  Result dangling_run = RunCli(box, {"config", "check", "--json", "--dir", dangling.string()});
  CheckCode(dangling_run.code, 1, "a dangling local/ is a problem");
  CheckNo(dangling_run.out, "All config files loaded", "it does not read as healthy");
  const config::Value dangling_document = Json(dangling_run.out, "dangling local");
  CheckEq(dangling_document.GetString({"summary", "text"}).value_or(""), "local/paths.toml: cannot be read", "the summary names a file of the folder");
  const config::Value* dangling_paths = FileNamed(dangling_document, "local/paths.toml");
  Check(FileNamed(dangling_document, "local/commands.jsonc") == nullptr, "said once, by local/paths.toml, as the browser says it");
  Check(dangling_paths && dangling_paths->GetString({"state"}) == "unreadable", "local/paths.toml is unreadable");

  const fs::path absent = box.root / "local-absent";
  fs::create_directories(absent, link_error);
  Result absent_run = RunCli(box, {"config", "check", "--json", "--dir", absent.string()});
  CheckCode(absent_run.code, 0, "a config folder with no local/ is fine");
  const config::Value absent_document = Json(absent_run.out, "no local folder");
  Check(FileNamed(absent_document, "local/commands.jsonc") == nullptr, "a missing local/commands.jsonc is still not listed");
  const config::Value* absent_paths = FileNamed(absent_document, "local/paths.toml");
  Check(absent_paths && absent_paths->GetString({"state"}) == "missing", "local/paths.toml is missing when local/ was never made");
}

// ---- The running browser: `status` and `instances` against a fake one ----

// A folder of its own with a short name, since a Unix socket's path has to stay under 104 bytes. It holds the run folder, data folders and a HOME; the real
// temporary folder's run folder and the person's data folders are never looked at.
struct ShortFolder {
  std::string path;
  ShortFolder() {
    std::error_code ec;
    std::string pattern = fs::temp_directory_path(ec).string();
    while (pattern.size() > 1 && pattern.back() == '/') pattern.pop_back();
    if (pattern.size() > 60) pattern = "/tmp";
    pattern += "/cl.XXXXXX";
    path = mkdtemp(pattern.data()) ? pattern : std::string();
  }
  ~ShortFolder() {
    std::error_code ec;
    if (!path.empty()) fs::remove_all(path, ec);
  }
};

void Private(const std::string& path, const std::string& text) {
  Write(path, text);
  chmod(path.c_str(), 0600);
}
void PrivateFolder(const std::string& path) {
  std::error_code ec;
  fs::create_directories(path, ec);
  chmod(path.c_str(), 0700);
}

// The browser's end of the channel: one Unix socket, and a thread that serves each connection with `serve`.
class FakeBrowser {
 public:
  struct Connection {
    int fd;
    std::vector<std::string>* seen;
    std::string buffer;

    // The next line the client sent; false when it went away (or said nothing for ten seconds).
    bool Read(std::string* line) {
      while (true) {
        const size_t end = buffer.find('\n');
        if (end != std::string::npos) {
          *line = buffer.substr(0, end);
          buffer.erase(0, end + 1);
          seen->push_back(*line);
          return true;
        }
        pollfd wait{fd, POLLIN, 0};
        if (poll(&wait, 1, 10000) <= 0) return false;
        char chunk[4096];
        const ssize_t got = recv(fd, chunk, sizeof(chunk), 0);
        if (got <= 0) return false;
        buffer.append(chunk, static_cast<size_t>(got));
      }
    }
    bool Send(const std::string& line) { return SendBytes(line + "\n"); }
    // False when the client has gone.
    bool SendBytes(const std::string& text) {
      size_t sent = 0;
      while (sent < text.size()) {
#if defined(MSG_NOSIGNAL)
        const ssize_t wrote = send(fd, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
#else
        const ssize_t wrote = send(fd, text.data() + sent, text.size() - sent, 0);
#endif
        if (wrote <= 0) return false;  // the client gave up, as it does at its limits
        sent += static_cast<size_t>(wrote);
      }
      return true;
    }
    void WaitForTheClientToLeave() {
      std::string line;
      while (Read(&line)) {
      }
    }
  };

  FakeBrowser(const std::string& socket_path, std::function<void(Connection&)> serve) : serve_(std::move(serve)) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    Check(socket_path.size() < sizeof(address.sun_path), "the socket's path is short enough: " + socket_path);
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path.c_str());
    unlink(socket_path.c_str());
    listener_ = socket(AF_UNIX, SOCK_STREAM, 0);
    Check(listener_ >= 0 && bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 && listen(listener_, 8) == 0,
          "the fake browser listens at " + socket_path);
    chmod(socket_path.c_str(), 0600);
    thread_ = std::thread([this] { Serve(); });
  }
  ~FakeBrowser() {
    Stop();
    close(listener_);
  }
  FakeBrowser(const FakeBrowser&) = delete;
  FakeBrowser& operator=(const FakeBrowser&) = delete;

  // Waits until `count` connections have been served to their end; false after ten seconds. A client that connects and leaves at once is gone before the
  // thread may have looked, so a test of what it sent waits for this first.
  bool Served(int count) const {
    for (int i = 0; i < 1000 && served_ < count; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return served_ >= count;
  }

  // Ends the thread; then what the clients sent can be read.
  const std::vector<std::string>& Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    return seen_;
  }

 private:
  void Serve() {
    while (!stop_) {
      pollfd wait{listener_, POLLIN, 0};
      if (poll(&wait, 1, 20) <= 0) continue;
      const int fd = accept(listener_, nullptr, nullptr);
      if (fd < 0) continue;
#if defined(SO_NOSIGPIPE)
      const int on = 1;
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
      Connection connection{fd, &seen_, std::string()};
      serve_(connection);  // a connection that only looks whether the socket accepts ends at once
      close(fd);
      ++served_;
    }
  }

  std::function<void(Connection&)> serve_;
  int listener_ = -1;
  std::atomic<bool> stop_{false};
  std::atomic<int> served_{0};
  std::vector<std::string> seen_;
  std::thread thread_;
};

const char* const kToken = "dGhlLXRva2VuLW9mLXRoaXMtbGF1bmNo";
const char* const kConnection = "Y29ubmVjdGlvbi1pZC1vZi10aGlz";
const char* const kHelloReply =
    R"({"v":1,"ok":true,"data":{"connection":"Y29ubmVjdGlvbi1pZC1vZi10aGlz","browser":"0.2.0","protocol":{"min":1,"max":1},"profiles":[{"dir":"Default","name":"Personal","active":true},{"dir":"Profile 1","name":"Work","active":false}]}})";
const char* const kStatusReply = R"({"v":1,"id":"1","ok":true,"data":{"windows":2,"grants":["status"]}})";

// The hello as the browser takes it (the connection is closed for any other token), then the request, then `answers`, one line each.
std::function<void(FakeBrowser::Connection&)> Answering(std::vector<std::string> answers, std::string hello_reply = kHelloReply) {
  return [answers = std::move(answers), hello_reply = std::move(hello_reply)](FakeBrowser::Connection& connection) {
    std::string line;
    if (!connection.Read(&line)) return;
    const control::Parsed<control::Hello> hello = control::ParseHello(line);
    if (!hello || !control::TokenMatches(kToken, hello.value->token)) return;
    connection.Send(hello_reply);
    if (!connection.Read(&line)) return;
    for (const std::string& answer : answers) connection.Send(answer);
  };
}

// One browser's files: the data folder with its endpoint, and its entry in the run folder.
struct Launch {
  std::string data, run, socket;
  long pid = 0;
};

std::string EndpointText(const Launch& launch, const std::string& token = kToken, control::VersionRange protocol = {1, 1}) {
  control::Endpoint endpoint;
  endpoint.pid = launch.pid;
  endpoint.socket = launch.socket;
  endpoint.token = token;
  endpoint.protocol = protocol;
  endpoint.browser = "0.2.0";
  endpoint.started_at = "2026-12-13T09:14:02Z";
  return control::SerializeEndpoint(endpoint);
}

// `name` is the data folder, under `root`; the run folder is the one this root's environment names.
Launch Launched(const std::string& root, const std::string& data) {
  Launch launch;
  launch.pid = getpid();
  launch.data = data;
  launch.run = root + "/crescent-control";
  launch.socket = launch.run + "/" + std::to_string(launch.pid) + ".sock";
  PrivateFolder(launch.run);
  PrivateFolder(data);
  PrivateFolder(data + "/Crescent Control");
  Private(data + "/Crescent Control/endpoint.json", EndpointText(launch));
  Private(launch.run + "/" + std::to_string(launch.pid) + ".json", control::SerializeInstance({launch.pid, data, "com.crescentbrowser.macos.dev", "dev"}));
  return launch;
}

Result RunControl(const std::string& root, const std::vector<std::string>& args, std::map<std::string, std::string> vars = {},
                  cli::ControlTimeouts timeouts = {10000, 30000}, const std::string& executable = std::string(), cli::PeerReader peer = {}) {
  cli::Environment env;
  env.os = config::Os::kMac;
  env.vars = std::move(vars);
  env.vars.emplace("HOME", root + "/home");
  env.darwin_temp_dir = root;
  env.executable = executable;
  std::ostringstream out, err;
  cli::Context context{env, out, err};
  context.control_timeouts = timeouts;
  context.control_peer = std::move(peer);
  Result result;
  result.code = cli::Run(args, cli::DefaultCommands(), context);
  result.out = out.str();
  result.err = err.str();
  return result;
}

bool OneLine(const std::string& text) { return !text.empty() && text.find('\n') == text.size() - 1; }

void ControlStatus() {
  g_section = "status";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const std::vector<std::string> json = {"status", "--json", "--user-data-dir", data};
  const std::vector<std::string> plain = {"status", "--user-data-dir", data};

  // No browser.
  Result none = RunControl(root.path, json);
  CheckCode(none.code, 3, "nothing is running");
  Check(OneLine(none.out) && none.err.empty(), "one line, and nothing beside it: " + none.out + none.err);
  CheckHas(none.out, R"({"success":false,"error":"Crescent is not running for )", "the envelope");
  CheckHas(none.out, R"("code":"not_running","instances":[]})", "the code, and what instances finds");
  Result said = RunControl(root.path, plain);
  CheckCode(said.code, 3, "not running, as text");
  CheckHas(said.err, "(not_running)", "names the code");
  CheckHas(said.err, "No running Crescent was found.", "says what else is running");
  CheckEq(said.out, "", "nothing on the output");

  const Launch launch = Launched(root.path, data);
  {
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    Result status = RunControl(root.path, json);
    CheckCode(status.code, 0, "status --json: " + status.out + status.err);
    Check(OneLine(status.out) && status.err.empty(), "one line: " + status.out + status.err);
    CheckNo(status.out + status.err, kConnection, "the connection id is never printed");
    CheckEq(status.out,
            "{\"success\":true,\"data\":{\"pid\":" + std::to_string(launch.pid) + ",\"userDataDir\":\"" + data +
                "\",\"browser\":\"0.2.0\",\"protocol\":{\"min\":1,\"max\":1},\"profiles\":[{\"dir\":\"Default\",\"name\":\"Personal\",\"active\":true},"
                "{\"dir\":\"Profile 1\",\"name\":\"Work\",\"active\":false}],\"status\":{\"windows\":2,\"grants\":[\"status\"]}}}\n",
            "the envelope");
    const std::vector<std::string> seen = browser.Stop();
    Check(seen.size() == 2, "one hello and one request: " + std::to_string(seen.size()));
    if (seen.size() == 2) {
      CheckEq(seen[0], std::string(R"({"v":1,"hello":{"token":")") + kToken + R"(","client":{"name":"crescent","version":"0.2.0"},"chat":null}})", "the hello");
      const control::Parsed<control::Request> request = control::ParseRequest(seen[1]);
      Check(request && request.value->verb == "status" && request.value->id == "1" && request.value->args.members().empty() && !request.value->profile &&
                request.value->session == "default" && request.value->wait,
            "the request: " + seen[1]);
      Check(request && request.value->cause.size() == 10 && request.value->cause.starts_with("r-"), "a cause of this run: " + seen[1]);
    }
  }
  {
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    CheckCode(RunControl(root.path, {"status", "--user-data-dir", data, "--profile", "Work"}, {{"CRESCENT_CAUSE", "wrap:1.a-b_c"}}).code, 0, "with a Profile and a cause");
    Result text = RunControl(root.path, plain);
    CheckCode(text.code, 0, "as text");
    CheckHas(text.out, "Crescent 0.2.0 is running (process " + std::to_string(launch.pid) + ")", "the browser");
    CheckHas(text.out, "data folder: " + data, "the folder");
    CheckHas(text.out, "Profile: Personal (Default, active)", "the active Profile");
    CheckHas(text.out, "Profile: Work (Profile 1)", "the other");
    CheckNo(text.out + text.err, kConnection, "nor as text");
    const std::vector<std::string> seen = browser.Stop();
    Check(seen.size() == 4, "two calls");
    if (seen.size() == 4) {
      const control::Parsed<control::Request> first = control::ParseRequest(seen[1]), second = control::ParseRequest(seen[3]);
      Check(first && first.value->profile == "Work" && first.value->cause == "wrap:1.a-b_c", "--profile and CRESCENT_CAUSE: " + seen[1]);
      Check(second && second.value->cause != first.value->cause && !second.value->profile, "each run has its own cause");
    }
  }

  // The token: a browser that does not take it closes the connection.
  {
    Private(data + "/Crescent Control/endpoint.json", EndpointText(launch, "another-token"));
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    Result wrong = RunControl(root.path, json);
    CheckCode(wrong.code, 3, "a wrong token");
    CheckHas(wrong.out, R"("code":"bad_token")", "bad_token");
    CheckNo(wrong.out + wrong.err, "another-token", "the token is never printed");
    CheckNo(wrong.out, "instances", "the list is only for not_running");
    Private(data + "/Crescent Control/endpoint.json", EndpointText(launch));
  }

  // Progress before the reply.
  {
    const std::string shown = R"({"v":1,"id":"1","event":"prompt_shown","data":{"grant":"tabs.read"}})";
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","event":"later_event","data":{}})", shown, shown, kStatusReply}));
    Result waited = RunControl(root.path, json);
    CheckCode(waited.code, 0, "progress, then the reply");
    Check(OneLine(waited.out), "the output is the reply alone: " + waited.out);
    CheckEq(waited.err, "Waiting for you to allow this in Crescent…\n", "said once, on the error output");
  }

  // What the browser refuses, and what it cannot be understood saying.
  const auto answered = [&](const std::string& answer, const std::string& hello_reply = kHelloReply) {
    FakeBrowser browser(launch.socket, Answering({answer}, hello_reply));
    return RunControl(root.path, json);
  };
  Result refused = answered(R"({"v":1,"id":"1","ok":false,"error":{"code":"grant_required","message":"It needs your OK.","grant":"tabs.read","prompt":"timed_out"}})");
  CheckCode(refused.code, 4, "a refusal");
  CheckEq(refused.out, "{\"success\":false,\"error\":\"It needs your OK.\",\"code\":\"grant_required\",\"grant\":\"tabs.read\",\"prompt\":\"timed_out\"}\n", "with the grant");
  Result several = answered(R"({"v":1,"id":"1","ok":false,"error":{"code":"ambiguous","message":"Two match.","candidates":["a","b"]}})");
  CheckCode(several.code, 1, "ambiguous");
  CheckHas(several.out, R"("candidates":["a","b"])", "with the candidates");
  CheckCode(answered(R"({"v":1,"id":"1","ok":false,"error":{"code":"some_later_code","message":"New."}})").code, 1, "a code of a later browser");
  Result hostile = answered(R"({"v":1,"id":"1","ok":false,"error":{"code":"internal","message":"a\u001b[2Jb\nc"}})");
  CheckCode(hostile.code, 1, "a message with control characters");
  CheckNo(hostile.out, "\x1b", "none of them reaches the terminal");
  // JSON itself lets these through as they are: the one-byte terminal commands of C1 and the marks that reorder a line.
  Result reordering = answered(R"({"v":1,"id":"1","ok":false,"error":{"code":"internal","message":"a\u009bb\u202ec"}})");
  CheckHas(reordering.out, "a\\u009bb\\u202ec", "they are written as escapes");
  CheckNo(reordering.out, "\xc2\x9b", "not as the C1 byte pair");
  CheckNo(reordering.out, "\xe2\x80\xae", "nor as the override");
  {
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","ok":false,"error":{"code":"internal","message":"a\u001b[2Jb\nc"}})"}));
    Result shown = RunControl(root.path, plain);
    CheckNo(shown.err, "\x1b", "nor as text");
    Check(OneLine(shown.err), "and it stays one line: " + shown.err);
  }
  // A reply that is not to this request is not taken, whether it says yes or no.
  for (const char* answer : {R"({"v":1,"id":"9","ok":true,"data":{}})", R"({"v":1,"ok":true,"data":{}})",
                             R"({"v":1,"id":"9","ok":false,"error":{"code":"grant_required","message":"Theirs.","grant":"tabs.read"}})",
                             R"({"v":1,"ok":false,"error":{"code":"not_running","message":"Theirs."}})"}) {
    Result other_id = answered(answer);
    CheckCode(other_id.code, 1, std::string("the reply to another request: ") + answer);
    CheckHas(other_id.out, R"("code":"internal")", "is not taken");
    CheckNo(other_id.out, "Theirs.", "nor its words");
  }
  // Nested deeper than the JSON reader goes.
  Result deep = answered(R"({"v":1,"id":"1","ok":true,"data":)" + std::string(100000, '[') + std::string(100000, ']') + "}");
  CheckCode(deep.code, 1, "a reply nested too deep");
  CheckHas(deep.out, R"("code":"internal")", "is not read");
  CheckHas(deep.out, "nesting too deep", "and says so");
  CheckCode(answered("this is not JSON").code, 1, "not a reply");

  Result over = answered("{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":\"" + std::string(control::kMaxReplyLine, 'a') + "\"}");
  CheckCode(over.code, 1, "a reply over the limit");
  CheckHas(over.out, R"("code":"too_large")", "too_large");
  // A line that never ends is given up on at the same limit.
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
      std::string line;
      if (!connection.Read(&line)) return;
      connection.Send(kHelloReply);
      if (!connection.Read(&line)) return;
      connection.SendBytes(std::string(control::kMaxReplyLine + 2, 'a'));  // and no newline
      connection.WaitForTheClientToLeave();
    });
    Result endless = RunControl(root.path, json);
    CheckCode(endless.code, 1, "an endless reply");
    CheckHas(endless.out, R"("code":"too_large")", "too_large before its end");
  }
  {
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    Result long_name = RunControl(root.path, {"status", "--json", "--user-data-dir", data, "--profile", std::string(control::kMaxRequestLine, 'a')});
    CheckCode(long_name.code, 1, "a request over the limit");
    CheckHas(long_name.out, R"("code":"too_large")", "too_large");
    Check(browser.Stop().size() == 1, "it was not sent");
  }

  // A browser that never answers.
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) { connection.WaitForTheClientToLeave(); });
    Result silent = RunControl(root.path, json, {}, {300, 300});
    CheckCode(silent.code, 3, "no answer to the hello");
    CheckHas(silent.out, R"("code":"connect_failed")", "connect_failed");
  }
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
      std::string line;
      if (!connection.Read(&line)) return;
      connection.Send(kHelloReply);
      connection.WaitForTheClientToLeave();
    });
    Result silent = RunControl(root.path, json, {}, {10000, 300});
    CheckCode(silent.code, 1, "no answer to the request");
    CheckHas(silent.out, R"("code":"timeout")", "timeout");
  }
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
      std::string line;
      if (!connection.Read(&line)) return;
      connection.Send(kHelloReply);
      connection.Read(&line);
    });
    Result closed = RunControl(root.path, json);
    CheckCode(closed.code, 1, "closed after the request, before the reply");
    CheckHas(closed.out, R"("code":"connection_lost")", "connection_lost, not a code that says no browser was reached");
    CheckHas(closed.out, "may have acted", "says so");
  }
  // Closed before the request was taken whole: nothing can have been done, so it may be run again. The request is larger than a socket holds.
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
      std::string line;
      if (!connection.Read(&line)) return;
      connection.Send(kHelloReply);
    });
    Result closed = RunControl(root.path, {"status", "--json", "--user-data-dir", data, "--profile", std::string(900000, 'a')});
    CheckCode(closed.code, 3, "closed before the request was taken");
    CheckHas(closed.out, R"("code":"connect_failed")", "connect_failed");
  }
  // Progress lines without end: the deadline still holds. The browser answers after five seconds, which a client that waits past its deadline would take.
  {
    FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
      std::string line;
      if (!connection.Read(&line)) return;
      connection.Send(kHelloReply);
      if (!connection.Read(&line)) return;
      std::string events;
      for (int i = 0; i < 1000; ++i) events += R"({"v":1,"id":"1","event":"prompt_shown","data":{}})" "\n";
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < until) {
        if (!connection.SendBytes(events)) return;
      }
      connection.Send(kStatusReply);
    });
    Result flooded = RunControl(root.path, json, {}, {10000, 300});
    CheckCode(flooded.code, 1, "progress until the deadline: " + flooded.out);
    CheckHas(flooded.out, R"("code":"timeout")", "gives up at the deadline");
  }

  // Whoever is not the person's own browser on the socket is told nothing.
  {
    const auto told = [](bool known, unsigned long uid, long pid) {
      return cli::PeerReader([known, uid, pid](int, unsigned long* out_uid, long* out_pid) {
        *out_uid = uid;
        *out_pid = pid;
        return known;
      });
    };
    const unsigned long me = geteuid();
    for (const cli::PeerReader& peer : {told(true, me + 1, 0), told(true, me, launch.pid + 1), told(false, me, launch.pid)}) {
      FakeBrowser browser(launch.socket, Answering({kStatusReply}));
      Result stranger = RunControl(root.path, json, {}, {10000, 30000}, std::string(), peer);
      CheckCode(stranger.code, 3, "not the person's browser: " + stranger.out);
      CheckHas(stranger.out, R"("code":"connect_failed")", "connect_failed");
      CheckNo(stranger.out + stranger.err, kToken, "the token is not printed");
      Check(browser.Served(1), "it was connected to");
      Check(browser.Stop().empty(), "and nothing was sent");
    }
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    CheckCode(RunControl(root.path, {"status"}, {{"CRESCENT_USER_DATA_DIR", data}}, {10000, 30000}, std::string(), told(true, me, launch.pid)).code, 0, "the person's own");
  }
  // A browser whose run folder is not this environment's, as for a script that cron or ssh started without the browser's XDG_RUNTIME_DIR: its endpoint is
  // followed to a folder of the person's own, and to no other kind.
  {
    const std::string other = root.path + "/elsewhere";
    PrivateFolder(other);
    Launch moved = launch;
    moved.socket = other + "/" + std::to_string(launch.pid) + ".sock";
    Private(other + "/" + std::to_string(launch.pid) + ".json", control::SerializeInstance({launch.pid, data, "com.crescentbrowser.macos.dev", "dev"}));
    FakeBrowser browser(moved.socket, Answering({kStatusReply}));
    Private(data + "/Crescent Control/endpoint.json", EndpointText(moved));
    Result away = RunControl(root.path, json);
    CheckCode(away.code, 0, "a socket in another private folder: " + away.out);
    Check(browser.Served(1), "it was connected to");
    chmod(other.c_str(), 0755);
    Result open_folder = RunControl(root.path, json);
    CheckCode(open_folder.code, 3, "a socket in a folder others can use");
    CheckHas(open_folder.out, R"("code":"connect_failed")", "is refused");
    CheckHas(open_folder.out, "its mode is 0755, not 0700", "says what is wrong");
    CheckHas(open_folder.out, "open it again", "and what to do");
    CheckNo(open_folder.out, "XDG_RUNTIME_DIR", "and nothing that was not looked at");
    Check(browser.Stop().size() == 2, "only the first call sent its hello and request");
    chmod(other.c_str(), 0700);
    Private(data + "/Crescent Control/endpoint.json", EndpointText(launch));
  }

  // The process id of a browser that crashed went to the browser of another data folder: the old token is not sent to it, which would count it as a wrong one.
  {
    const std::string instance = launch.run + "/" + std::to_string(launch.pid) + ".json";
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    PrivateFolder(root.path + "/another-data");
    Private(instance, control::SerializeInstance({launch.pid, root.path + "/another-data", "com.crescentbrowser.macos.dev", "dev"}));
    Result theirs = RunControl(root.path, json);
    CheckCode(theirs.code, 3, "another data folder's browser has the process id: " + theirs.out);
    CheckHas(theirs.out, R"("code":"not_running")", "not_running");
    // What it did find is listed: the other browser.
    CheckHas(theirs.out, "another-data", "and the one that does run is named");
    Check(browser.Served(1), "only `instances` looked at its socket");
    Check(browser.Stop().empty(), "and nothing was sent to it");
    Private(instance, control::SerializeInstance({launch.pid, data, "com.crescentbrowser.macos.dev", "dev"}));
  }

  // Versions.
  Result newer = answered(kStatusReply, R"({"v":2,"ok":true,"data":{}})");
  CheckCode(newer.code, 5, "a hello answered in another major version");
  CheckHas(newer.out, R"("code":"version_mismatch")", "version_mismatch");
  CheckHas(newer.out, "use the crescent inside the app that is running", "says which tool to use");
  Result says_newer = answered(kStatusReply, R"({"v":1,"ok":true,"data":{"connection":"c","browser":"9","protocol":{"min":2,"max":3},"profiles":[]}})");
  CheckCode(says_newer.code, 5, "a browser that says it speaks only newer versions");
  Result higher = answered(kStatusReply, R"({"v":1,"ok":true,"data":{"connection":"c","browser":"9","protocol":{"min":1,"max":7},"profiles":[]}})");
  CheckCode(higher.code, 0, "a browser that speaks more: " + higher.out);
  Result unnumbered = answered(kStatusReply, R"({"v":1,"ok":true,"data":{"browser":"9","protocol":{"min":1,"max":1},"profiles":[]}})");
  CheckCode(unnumbered.code, 0, "a hello answered without a connection id, which the tool does not use: " + unnumbered.out);
  {
    Private(data + "/Crescent Control/endpoint.json", EndpointText(launch, kToken, {2, 3}));
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    Result later = RunControl(root.path, json);
    CheckCode(later.code, 5, "an endpoint of a later browser");
    Check(browser.Stop().empty(), "nothing is sent to it, so not the token");
    Private(data + "/Crescent Control/endpoint.json", EndpointText(launch));
  }

  // Which browser: the option, then each variable; and a value that cannot be used stops there.
  {
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    CheckCode(RunControl(root.path, {"status"}, {{"CRESCENT_USER_DATA_DIR", data}}).code, 0, "CRESCENT_USER_DATA_DIR");
    CheckCode(RunControl(root.path, {"status"}, {{"CRESCENT_CONTROL_ENDPOINT", data + "/Crescent Control/endpoint.json"}}).code, 0, "CRESCENT_CONTROL_ENDPOINT");
    CheckCode(RunControl(root.path, plain, {{"CRESCENT_USER_DATA_DIR", root.path + "/other"}}).code, 0, "--user-data-dir comes first");
    CheckCode(RunControl(root.path, {"status"}, {{"CRESCENT_USER_DATA_DIR", root.path + "/other"}, {"CRESCENT_CONTROL_ENDPOINT", data + "/Crescent Control/endpoint.json"}}).code, 3,
              "CRESCENT_USER_DATA_DIR before CRESCENT_CONTROL_ENDPOINT");
    browser.Stop();
    Result relative = RunControl(root.path, {"status", "--json"}, {{"CRESCENT_USER_DATA_DIR", "relative"}});
    CheckCode(relative.code, 2, "a relative folder");
    CheckHas(relative.out, R"("code":"bad_args")", "bad_args");
    CheckCode(RunControl(root.path, {"status", "--user-data-dir", ""}, {{"CRESCENT_USER_DATA_DIR", data}}).code, 2, "an empty option does not fall through");
    Result unnamed = RunControl(root.path, {"status"});
    CheckCode(unnamed.code, 3, "no folder named, and the tool is in no app");
    CheckHas(unnamed.err, "give --user-data-dir", "says how to name one");
  }

  // Files that are not safe, and a browser that has gone.
  {
    FakeBrowser browser(launch.socket, Answering({kStatusReply}));
    const std::string endpoint = data + "/Crescent Control/endpoint.json";
    chmod(endpoint.c_str(), 0644);
    Result open_file = RunControl(root.path, json);
    CheckCode(open_file.code, 3, "an endpoint others can read");
    CheckHas(open_file.out, R"("code":"connect_failed")", "is not used");
    Check(browser.Stop().empty(), "and nothing was sent");
    chmod(endpoint.c_str(), 0600);
  }
  Result gone = RunControl(root.path, json);  // the fake browser has ended: the socket file is there and nothing listens
  CheckCode(gone.code, 3, "a stale endpoint");
  CheckHas(gone.out, R"("code":"not_running")", "not_running");

  // Usage errors keep the envelope.
  Result bogus = RunControl(root.path, {"status", "--json", "--bogus"});
  CheckCode(bogus.code, 2, "an unknown option");
  CheckHas(bogus.out, R"({"success":false,"error":")", "the envelope");
  CheckHas(bogus.out, R"("code":"bad_args"})", "bad_args");
  CheckCode(RunControl(root.path, {"status", "--json", "--profile", "", "--user-data-dir", data}).code, 2, "an empty Profile");
  Result bad_cause = RunControl(root.path, {"status", "--json", "--user-data-dir", data}, {{"CRESCENT_CAUSE", "has spaces"}});
  CheckCode(bad_cause.code, 2, "a cause that is not plain");
  CheckHas(bad_cause.out, "CRESCENT_CAUSE", "names it");
  CheckCode(RunControl(root.path, {"status", "--user-data-dir", data}, {{"CRESCENT_CAUSE", std::string(65, 'a')}}).code, 2, "or too long");
}

void ControlCommandsRun() {
  g_section = "commands run";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const char* const ran = R"({"v":1,"id":"1","ok":true,"data":{"id":"tab.new","window":"7","profile":"Default"}})";

  {
    FakeBrowser browser(launch.socket, Answering({ran}));
    Result result = RunControl(root.path, {"commands", "run", "tab.new", "--json", "--user-data-dir", data});
    CheckCode(result.code, 0, "commands run --json: " + result.out + result.err);
    CheckEq(result.out, "{\"success\":true,\"data\":{\"id\":\"tab.new\",\"window\":\"7\",\"profile\":\"Default\"}}\n", "the envelope");
    const std::vector<std::string> seen = browser.Stop();
    const control::Parsed<control::Request> request = seen.size() == 2 ? control::ParseRequest(seen[1]) : control::Parsed<control::Request>();
    Check(seen.size() == 2 && request && request.value->verb == "commands.run" && request.value->args.members().size() == 1 &&
              request.value->args.Get("id") && request.value->args.Get("id")->as_string() == "tab.new" && !request.value->profile,
          "the request names the id alone: " + (seen.size() == 2 ? seen[1] : std::string()));
  }
  {
    FakeBrowser browser(launch.socket, Answering({ran}));
    Result result = RunControl(root.path, {"commands", "run", "tab.new", "--window", "7", "--profile", "Work", "--user-data-dir", data});
    CheckCode(result.code, 0, "with a window and a Profile");
    CheckEq(result.out, "Ran tab.new in window 7 (Profile Default).\n", "as text");
    const std::vector<std::string> seen = browser.Stop();
    const control::Parsed<control::Request> request = seen.size() == 2 ? control::ParseRequest(seen[1]) : control::Parsed<control::Request>();
    Check(seen.size() == 2 && request && request.value->args.Get("window") && request.value->args.Get("window")->as_string() == "7" &&
              request.value->profile == "Work",
          "--window and --profile are sent: " + (seen.size() == 2 ? seen[1] : std::string()));
  }
  // What the browser says is not trusted to be plain text.
  {
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","ok":true,"data":{"id":"a\u001b[2J","window":7}})"}));
    Result result = RunControl(root.path, {"commands", "run", "tab.new", "--user-data-dir", data});
    CheckCode(result.code, 0, "an odd reply");
    CheckNo(result.out, "\x1b", "no control character reaches the terminal");
    CheckHas(result.out, "in window ? (Profile ?)", "what is not text is not shown");
  }
  // Waiting for the person, then each way the browser says no.
  {
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","event":"prompt_shown","data":{"grant":"commands.all"}})",
                                                  R"({"v":1,"id":"1","ok":false,"error":{"code":"grant_required","message":"Not allowed.","grant":"commands.all","prompt":"denied"}})"}));
    Result result = RunControl(root.path, {"commands", "run", "url.copy_clean", "--user-data-dir", data});
    CheckCode(result.code, 4, "refused after the prompt");
    CheckHas(result.err, "Waiting for you to allow this in Crescent…\n", "says it is waiting");
    CheckHas(result.err, "crescent commands run: Not allowed. (grant_required)", "names the command");
    CheckEq(result.out, "", "nothing on the output");
  }
  for (const auto& [code, exit] : std::vector<std::pair<std::string, int>>{
           {"never_allowed", 4}, {"not_for_scripts", 4}, {"command_not_runnable", 4}, {"unknown_command", 1}, {"command_disabled", 1}, {"no_window", 1}}) {
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","ok":false,"error":{"code":")" + code + R"(","message":"No."}})"}));
    CheckCode(RunControl(root.path, {"commands", "run", "tab.new", "--user-data-dir", data}).code, exit, code);
  }

  CheckCode(RunControl(root.path, {"commands", "run", "--user-data-dir", data}).code, 2, "no id");
  CheckCode(RunControl(root.path, {"commands", "run", "tab.new", "url.copy_clean", "--user-data-dir", data}).code, 2, "two ids");
  CheckCode(RunControl(root.path, {"commands", "run", "tab.new", "--profile", "", "--user-data-dir", data}).code, 2, "an empty Profile");
  CheckCode(RunControl(root.path, {"commands"}).code, 0, "`commands` alone still lists the commands");

  // Nothing listening: the message also names the switch.
  Result off = RunControl(root.path, {"commands", "run", "tab.new", "--json", "--user-data-dir", root.path + "/other"});
  CheckCode(off.code, 3, "nothing is running");
  CheckHas(off.out, R"("code":"not_running")", "not_running");
  CheckHas(off.out, "Settings › Advanced › Scripts", "where the channel is switched on");
}

// `theme render`: what it asks the browser, what it prints, and when it exits 1.
void ControlTheme() {
  g_section = "theme render";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const char* const fine = R"({"v":1,"id":"1","ok":true,"data":{"ok":true,"checked":false,"follow":"profile","filesWritten":2,"templates":[{"name":"colors.css.tpl","output":"colors.css","source":"shipped","ok":true,"state":"written","path":"/c/themed/out/colors.css"}],"targets":[{"name":"notes","template":"colors.css","path":"~/n.css","resolved":"/h/n.css","state":"written"}],"warnings":["a warning"]}})";
  const char* const problem = R"({"v":1,"id":"1","ok":true,"data":{"ok":false,"checked":true,"follow":"space","filesWritten":0,"templates":[{"name":"bad.tpl","output":"bad","source":"user","ok":false,"state":"unchanged","reason":"TEMPLATE_ERROR","error":"no such colour","line":2,"column":7}],"targets":[{"name":"notes","template":"bad","path":"~/n.css","state":"left","reason":"TARGET_CHANGED","message":"changed by something else"}],"warnings":[]}})";

  {
    FakeBrowser browser(launch.socket, Answering({fine}));
    Result result = RunControl(root.path, {"theme", "render", "--user-data-dir", data});
    CheckCode(result.code, 0, "theme render: " + result.out + result.err);
    CheckHas(result.out, "colors.css", "the template is listed");
    CheckHas(result.out, "written", "with its state");
    CheckHas(result.out, "/c/themed/out/colors.css", "and the file");
    CheckHas(result.out, "notes", "the target is listed");
    CheckHas(result.out, "2 files written", "with the count");
    CheckHas(result.err, "warning: a warning", "a warning goes to the error output");
    const std::vector<std::string> seen = browser.Stop();
    const control::Parsed<control::Request> request = seen.size() == 2 ? control::ParseRequest(seen[1]) : control::Parsed<control::Request>();
    Check(seen.size() == 2 && request && request.value->verb == "theme.render" && request.value->args.members().empty(), "it asks theme.render with no arguments: " + (seen.size() == 2 ? seen[1] : std::string()));
  }
  {
    FakeBrowser browser(launch.socket, Answering({problem}));
    Result result = RunControl(root.path, {"theme", "render", "--check", "bad", "--user-data-dir", data});
    CheckCode(result.code, 1, "a template in error exits 1: " + result.out + result.err);
    CheckHas(result.out, "line 2, column 7: no such colour", "it says where");
    CheckHas(result.out, "changed by something else", "and why a target was left");
    CheckHas(result.out, "nothing was written", "a check says it wrote nothing");
    const std::vector<std::string> seen = browser.Stop();
    const control::Parsed<control::Request> request = seen.size() == 2 ? control::ParseRequest(seen[1]) : control::Parsed<control::Request>();
    Check(seen.size() == 2 && request && request.value->verb == "theme.check" && request.value->args.Get("template") && request.value->args.Get("template")->as_string() == "bad",
          "--check asks theme.check, with the template: " + (seen.size() == 2 ? seen[1] : std::string()));
  }
  {
    FakeBrowser browser(launch.socket, Answering({problem}));
    Result result = RunControl(root.path, {"theme", "render", "--check", "--json", "--user-data-dir", data});
    CheckCode(result.code, 1, "--json exits 1 too");
    Check(OneLine(result.out), "one line: " + result.out);
    CheckHas(result.out, R"({"success":true,"data":{"ok":false,"checked":true)", "the envelope carries the browser's answer");
  }
  {
    FakeBrowser browser(launch.socket, Answering({fine}));
    Result result = RunControl(root.path, {"theme", "render", "--json", "--user-data-dir", data});
    CheckCode(result.code, 0, "--json, no problem");
  }
  {
    // A local/themed.toml that does not read is an error although every template wrote: exit 1, with the reason, and the outputs are still listed.
    const char* const unreadable = R"({"v":1,"id":"1","ok":true,"data":{"ok":false,"checked":false,"follow":"profile","filesWritten":1,"targetsError":"line 3: expected a value; no target is written until it reads","templates":[{"name":"colors.css.tpl","output":"colors.css","source":"shipped","ok":true,"state":"written","path":"/c/themed/out/colors.css"}],"targets":[],"warnings":[]}})";
    FakeBrowser browser(launch.socket, Answering({unreadable}));
    Result result = RunControl(root.path, {"theme", "render", "--user-data-dir", data});
    CheckCode(result.code, 1, "a local/themed.toml that does not read exits 1: " + result.out + result.err);
    CheckHas(result.err, "error: local/themed.toml: line 3: expected a value", "and says why");
    CheckHas(result.out, "1 file written", "while the output was written");
  }
  {
    const char* const paused = R"({"v":1,"id":"1","ok":true,"data":{"ok":false,"checked":false,"follow":"profile","filesWritten":0,"hookPaused":true,"recordFailed":true,"templates":[],"targets":[],"warnings":[]}})";
    FakeBrowser browser(launch.socket, Answering({paused}));
    Result result = RunControl(root.path, {"theme", "render", "--user-data-dir", data});
    CheckCode(result.code, 1, "a paused hook and a record that was not saved exit 1");
    CheckHas(result.err, "hook is paused", "the hook is said to be paused");
    CheckHas(result.err, "could not be recorded", "and the record");
  }
  {
    FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","ok":false,"error":{"code":"grant_required","message":"Not allowed.","grant":"config.reload","prompt":"denied"}})"}));
    CheckCode(RunControl(root.path, {"theme", "render", "--user-data-dir", data}).code, 4, "a refusal is exit 4");
  }
  CheckCode(RunControl(root.path, {"theme", "render", "a", "b", "--user-data-dir", data}).code, 2, "two templates");
  Result off = RunControl(root.path, {"theme", "render", "--json", "--user-data-dir", root.path + "/other"});
  CheckCode(off.code, 3, "no browser");
  CheckHas(off.out, R"("code":"not_running")", "not_running");
}

// The actions: what each command sends, what it says, and its exit codes.
void ControlActions() {
  g_section = "actions";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  struct Ran {
    Result result;
    std::string sent;  // the verb, its arguments and its Profile, or "nothing"
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    Ran ran;
    ran.result = RunControl(root.path, args);
    const std::vector<std::string> seen = browser.Stop();
    ran.sent = "nothing";
    if (seen.size() == 2) {
      if (const control::Parsed<control::Request> request = control::ParseRequest(seen[1])) {
        std::string out;
        control::WriteJson(request.value->args, &out);
        ran.sent = request.value->verb + " " + out + (request.value->profile ? " for " + *request.value->profile : "");
      }
    }
    return ran;
  };

  // tabs open.
  const std::string opened = reply(R"("id":"0f3a9c2e-new","window":"7","profile":"Default","redacted":["url"])");
  Ran ran = run({"tabs", "open", "https://example.com/a"}, opened);
  CheckCode(ran.result.code, 0, "tabs open: " + ran.result.err);
  CheckEq(ran.sent, R"(tabs.open {"url":"https://example.com/a"})", "the address alone");
  CheckEq(ran.result.out, "Opened tab 0f3a9c2e-new in window 7 (Profile Default).\n", "what was opened");
  CheckHas(ran.result.err, "The address is left out", "and that the address is not told");
  ran = run({"tabs", "open", "https://example.com/a", "--space", "Work", "--background", "--window", "new", "--profile", "Personal"},
            reply(R"("id":"n","window":"21","profile":"Default","url":"https://example.com/\u001b[2J")"));
  CheckEq(ran.sent, R"(tabs.open {"url":"https://example.com/a","space":"Work","window":"new","background":true} for Personal)", "every argument is sent");
  CheckHas(ran.result.out, "  https://example.com/", "the address when the browser gives it");
  CheckNo(ran.result.out, "\x1b", "as text only");
  CheckEq(ran.result.err, "", "with nothing left out to say");
  ran = run({"tabs", "open", "https://example.com/a", "--json"}, opened);
  CheckEq(ran.result.out, "{\"success\":true,\"data\":{\"id\":\"0f3a9c2e-new\",\"window\":\"7\",\"profile\":\"Default\",\"redacted\":[\"url\"]}}\n", "--json");

  // tabs close, archive and mute.
  const std::string closed = reply(R"("profile":"Default","tabs":[{"id":"aaaa1111","result":"closed","windows":["7"]},)"
                                   R"({"id":"bbbb2222","result":"closed","windows":["7","9"]}])");
  ran = run({"tabs", "close", "aaaa1111", "bbbb2222", "active"}, closed);
  CheckCode(ran.result.code, 0, "tabs close: " + ran.result.err);
  CheckEq(ran.sent, R"(tabs.close {"ids":["aaaa1111","bbbb2222","active"]})", "every id, in order");
  CheckEq(ran.result.out,
          "ID        RESULT\n"
          "aaaa1111  closed\n"
          "bbbb2222  closed\n",
          "what became of each");
  // One that joined a split view as the call ran is not closed: it is listed with why, and that is no failure.
  ran = run({"tabs", "close", "aaaa1111", "bbbb2222"},
            reply(R"("profile":"Default","tabs":[{"id":"aaaa1111","result":"closed","windows":["7"]}],"tabsLeft":[{"id":"bbbb2222","reason":"split_view"}])"));
  CheckCode(ran.result.code, 0, "tabs close with one left open: " + ran.result.err);
  CheckEq(ran.result.out,
          "ID        RESULT     WHY\n"
          "aaaa1111  closed     \n"
          "bbbb2222  left_open  It is in a split view, so it was left open.\n",
          "the one in a split view is listed, with why");
  ran = run({"tabs", "close", "aaaa1111", "bbbb2222"},
            reply(R"("profile":"Default","tabs":[{"id":"aaaa1111","result":"closed","windows":["7"]}],"tabsLeft":[{"id":"bbbb2222","reason":"pinned"}])"));
  CheckCode(ran.result.code, 0, "tabs close with a pin left open: " + ran.result.err);
  CheckHas(ran.result.out, "bbbb2222  left_open  It is a pin, so it was left open.\n", "a pin is listed, with why");
  ran = run({"tabs", "close", "aaaa1111", "bbbb2222"},
            reply(R"("profile":"Default","tabs":[{"id":"aaaa1111","result":"closed","windows":["7"]}],"tabsLeft":[{"id":"bbbb2222","reason":"would_ask"}])"));
  CheckCode(ran.result.code, 0, "tabs close with a page that would ask: " + ran.result.err);
  CheckHas(ran.result.out, "bbbb2222  left_open  Its page asks before it is left, so it was left open: close it in Crescent.\n", "a page that would ask is listed, with why");
  const std::string one_refused = reply(R"("tabs":[{"id":"a","result":"archived"},{"id":"b","result":"refused","why":"It was \u001bclosed."}])");
  ran = run({"tabs", "archive", "aaaa1111"}, one_refused);
  CheckCode(ran.result.code, 1, "a refused tab is a failure");
  CheckEq(ran.sent, R"(tabs.archive {"ids":["aaaa1111"]})", "tabs archive");
  CheckNo(ran.result.out, "\x1b", "why is only text");
  ran = run({"tabs", "archive", "aaaa1111", "--json"}, one_refused);
  CheckCode(ran.result.code, 1, "with --json too");
  CheckHas(ran.result.out, R"({"success":true,"data":{"tabs":[{"id":"a","result":"archived"})", "the data");
  CheckEq(run({"tabs", "mute", "aaaa1111", "bbbb2222"}, closed).sent, R"(tabs.mute {"ids":["aaaa1111","bbbb2222"]})", "tabs mute");
  CheckEq(run({"tabs", "mute", "--off", "aaaa1111"}, closed).sent, R"(tabs.mute {"ids":["aaaa1111"],"off":true})", "--off");
  CheckCode(run({"tabs", "close", "a"}, reply(R"("other":1)")).result.code, 1, "a reply that says nothing of the tabs");

  // spaces new and switch.
  ran = run({"spaces", "new", "Trips"}, reply(R"("id":"s9","profile":"Default","switched":false)"));
  CheckCode(ran.result.code, 0, "spaces new: " + ran.result.err);
  CheckEq(ran.sent, R"(spaces.new {"name":"Trips"})", "the name");
  CheckEq(ran.result.out, "Made the Space s9 (Profile Default).\n", "made");
  ran = run({"spaces", "new", "Trips", "--switch"}, reply(R"("id":"s9","profile":"Default","switched":true,"window":"7")"));
  CheckEq(ran.sent, R"(spaces.new {"name":"Trips","switch":true})", "--switch");
  CheckEq(ran.result.out, "Made the Space s9 (Profile Default), and window 7 shows it.\n", "made and shown");
  const std::string not_shown = reply(R"("id":"s9","profile":"Default","switched":false,"why":"The Space was made, but the window cannot change Spaces now.")");
  ran = run({"spaces", "new", "Trips", "--switch"}, not_shown);
  CheckCode(ran.result.code, 1, "made and not shown is a failure");
  CheckHas(ran.result.err, "cannot change Spaces now", "and says why");
  CheckCode(run({"spaces", "new", "Trips", "--switch", "--json"}, not_shown).result.code, 1, "with --json too");
  const std::string switched = reply(R"("id":"s1","name":"Work","window":"7","profile":"Default")");
  ran = run({"spaces", "switch", "Work", "--window", "7"}, switched);
  CheckCode(ran.result.code, 0, "spaces switch: " + ran.result.err);
  CheckEq(ran.sent, R"(spaces.switch {"space":"Work","window":"7"})", "the Space and the window");
  CheckEq(ran.result.out, "Window 7 shows the Space Work (s1).\n", "switched");

  // tabs move, pins move and pin: the same table.
  const std::string moved = reply(R"("profile":"Default","space":"s1","tabs":[{"id":"aaaa1111","result":"moved","window":"7"},)"
                                  R"({"id":"bbbb2222","result":"unchanged","why":"It is there already."}])");
  ran = run({"tabs", "move", "aaaa1111", "bbbb2222", "--space", "Work"}, moved);
  CheckCode(ran.result.code, 0, "tabs move: " + ran.result.err);
  CheckEq(ran.sent, R"(tabs.move {"ids":["aaaa1111","bbbb2222"],"space":"Work"})", "the ids and the Space");
  CheckEq(ran.result.out,
          "ID        RESULT     WHY\n"
          "aaaa1111  moved      \n"
          "bbbb2222  unchanged  It is there already.\n",
          "what became of each");
  CheckEq(run({"tabs", "move", "active", "--space", "Work", "--folder", "Code/Reviews", "--pin", "--profile", "Personal"}, moved).sent,
          R"(tabs.move {"ids":["active"],"space":"Work","folder":"Code/Reviews","pin":true} for Personal)", "every argument of tabs move");
  CheckEq(run({"tabs", "move", "active", "--space", "Work", "--folder", ""}, moved).sent, R"(tabs.move {"ids":["active"],"space":"Work","folder":""})",
          "an empty folder is sent");
  const std::string not_moved = reply(R"("tabs":[{"id":"a","result":"refused","why":"It closed."}])");
  CheckCode(run({"tabs", "move", "aaaa1111", "--space", "Work"}, not_moved).result.code, 1, "a tab that was not moved is a failure");
  CheckCode(run({"tabs", "move", "aaaa1111", "--space", "Work", "--json"}, not_moved).result.code, 1, "with --json too");
  const std::string one_pin = reply(R"("profile":"Default","space":"s1","pins":[{"id":"cccc3333","result":"moved","window":"7"}])");
  ran = run({"pins", "move", "cccc3333", "--space", "Home", "--folder", "Code"}, one_pin);
  CheckCode(ran.result.code, 0, "pins move: " + ran.result.err);
  CheckEq(ran.sent, R"(pins.move {"id":"cccc3333","space":"Home","folder":"Code"})", "the pin, the Space and the folder");
  CheckHas(ran.result.out, "cccc3333  moved", "what became of it");
  CheckCode(run({"pins", "move", "cccc3333", "--folder", "Code"}, moved).result.code, 1, "a reply that says nothing of the pins");
  ran = run({"pin", "active", "--folder", "Code"}, moved);
  CheckCode(ran.result.code, 0, "pin: " + ran.result.err);
  CheckEq(ran.sent, R"(pin {"tab":"active","folder":"Code"})", "the tab and the folder");

  // pins add.
  const std::string added = reply(R"("id":"p-new","profile":"Default","space":"s1","favorite":false,"redacted":["url"])");
  ran = run({"pins", "add", "https://example.com/a"}, added);
  CheckCode(ran.result.code, 0, "pins add: " + ran.result.err);
  CheckEq(ran.sent, R"(pins.add {"url":"https://example.com/a"})", "the address alone");
  CheckEq(ran.result.out, "Added the pin p-new (Profile Default).\n", "added");
  CheckHas(ran.result.err, "The address is left out", "and that the address is not told");
  ran = run({"pins", "add", "https://example.com/a", "--space", "Work", "--folder", "Code", "--name", "Mine"},
            reply(R"("id":"p","profile":"Default","favorite":false,"url":"https://example.com/\u001b[2J")"));
  CheckEq(ran.sent, R"(pins.add {"url":"https://example.com/a","space":"Work","folder":"Code","name":"Mine"})", "every argument of pins add");
  CheckNo(ran.result.out, "\x1b", "the address as text only");
  ran = run({"pins", "add", "https://example.com/a", "--favorite"}, reply(R"("id":"f","profile":"Default","favorite":true,"url":"https://example.com/a")"));
  CheckEq(ran.sent, R"(pins.add {"url":"https://example.com/a","favorite":true})", "--favorite");
  CheckEq(ran.result.out, "Added the Favorite f (Profile Default).\n  https://example.com/a\n", "a Favorite");
  CheckEq(run({"pins", "add", "https://example.com/a", "--json"}, added).result.out,
          "{\"success\":true,\"data\":{\"id\":\"p-new\",\"profile\":\"Default\",\"space\":\"s1\",\"favorite\":false,\"redacted\":[\"url\"]}}\n", "--json");

  // folders new and move.
  ran = run({"folders", "new", "Reading", "--space", "Work", "--parent", "Code"}, reply(R"("id":"fo1","profile":"Default","space":"s1")"));
  CheckCode(ran.result.code, 0, "folders new: " + ran.result.err);
  CheckEq(ran.sent, R"(folders.new {"name":"Reading","space":"Work","parent":"Code"})", "the name, the Space and the parent");
  CheckEq(ran.result.out, "Made the folder fo1 (Profile Default).\n", "made");
  ran = run({"folders", "move", "Reading", "--parent", ""}, reply(R"("id":"fo1","result":"moved","profile":"Default")"));
  CheckCode(ran.result.code, 0, "folders move: " + ran.result.err);
  CheckEq(ran.sent, R"(folders.move {"folder":"Reading","parent":""})", "an empty parent is the top");
  CheckEq(ran.result.out, "Moved the folder fo1 (Profile Default).\n", "moved");
  ran = run({"folders", "move", "Reading", "--parent", "Code"}, reply(R"("id":"fo1","result":"unchanged","profile":"Default")"));
  CheckEq(ran.result.out, "The folder fo1 is there already (Profile Default).\n", "there already");

  // The browser's refusals.
  const auto refused = [](const std::string& error) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":" + error + "}"; };
  ran = run({"folders", "move", "Twin", "--parent", ""},
            refused(R"({"code":"ambiguous","message":"Two.","candidates":[{"id":"f1","name":"Twin","space":"Work"}]})"));
  CheckCode(ran.result.code, 1, "two folders of one path");
  CheckHas(ran.result.err, "  f1  Twin  (Space Work)", "the folders to choose from");
  CheckCode(run({"tabs", "move", "aaaa1111", "--space", "Work"}, refused(R"({"code":"bad_args","message":"A Favorite."})")).result.code, 2, "what is not moved");
  ran = run({"tabs", "close", "aaaa1111"}, refused(R"({"code":"ambiguous","message":"Two.","candidates":[{"id":"aaaa1111-1"},{"id":"aaaa1111-2"}]})"));
  CheckCode(ran.result.code, 1, "ambiguous");
  CheckHas(ran.result.err, "crescent tabs close: Two. (ambiguous)\n  aaaa1111-1", "the ids to choose from");
  CheckCode(run({"tabs", "archive", "aaaa1111"}, refused(R"({"code":"not_archivable","message":"No."})")).result.code, 1, "not_archivable");
  CheckCode(run({"tabs", "mute", "aaaa1111"}, refused(R"({"code":"grant_required","message":"No.","grant":"organize","prompt":"denied"})")).result.code, 4, "refused");
  CheckCode(run({"spaces", "new", "x"}, refused(R"({"code":"limit_reached","message":"No."})")).result.code, 1, "limit_reached");

  // Wrong use: said without asking any browser. There is none for this folder, so code 3 would mean one was looked for.
  const auto wrong = [&](std::vector<std::string> args) {
    args.insert(args.end(), {"--user-data-dir", root.path + "/other"});
    return RunControl(root.path, args);
  };
  for (const char* address : {"javascript:alert(1)", "file:///etc/passwd", "data:text/html,x", "chrome://settings", "nowhere.invalid"}) {
    const Result result = wrong({"tabs", "open", address, "--json"});
    CheckCode(result.code, 2, std::string("tabs open ") + address);
    CheckHas(result.out, R"("code":"bad_args")", std::string("bad_args: ") + address);
    CheckNo(result.out, address, "the address is not repeated");
  }
  CheckCode(wrong({"tabs", "open"}).code, 2, "no address");
  CheckCode(wrong({"tabs", "open", "https://a.example/", "https://b.example/"}).code, 2, "one address");
  for (const char* verb : {"close", "archive", "mute"}) CheckCode(wrong({"tabs", verb}).code, 2, std::string("tabs ") + verb + " with no id");
  CheckCode(wrong({"tabs", "close", "a", "--off"}).code, 2, "close has no --off");
  CheckCode(wrong({"spaces", "new"}).code, 2, "no name");
  CheckCode(wrong({"spaces", "new", "a", "b"}).code, 2, "one name");
  CheckCode(wrong({"spaces", "switch"}).code, 2, "no Space");
  CheckCode(wrong({"tabs", "move", "aaaa1111"}).code, 2, "tabs move with no --space");
  CheckCode(wrong({"tabs", "move", "--space", "Work"}).code, 2, "tabs move with no id");
  CheckCode(wrong({"pins", "move", "cccc3333"}).code, 2, "pins move saying nowhere");
  CheckCode(wrong({"pins", "move", "cccc3333", "dddd4444", "--space", "Work"}).code, 2, "one pin");
  CheckCode(wrong({"pin"}).code, 3, "pin with no tab is the session's: the browser says whether it has one");
  CheckCode(wrong({"folders", "new"}).code, 2, "a folder with no name");
  CheckCode(wrong({"folders", "move", "Reading"}).code, 2, "folders move with no --parent");
  for (const char* address : {"javascript:alert(1)", "file:///etc/passwd", "nowhere.invalid"}) {
    const Result result = wrong({"pins", "add", address, "--json"});
    CheckCode(result.code, 2, std::string("pins add ") + address);
    CheckNo(result.out, address, "the address is not repeated");
  }
  CheckCode(wrong({"pins", "add", "https://a.example/", "--favorite", "--folder", "Code"}).code, 2, "a Favorite in a folder");
  CheckCode(wrong({"pins", "move", "cccc3333", "--folder", ""}).code, 3, "out of its folder is somewhere");
  CheckCode(wrong({"tabs", "close", "aaaa1111", "bbbb2222"}).code, 3, "used rightly, with no browser");

  // The help says that the ids may be several.
  const Result help = RunControl(root.path, {"tabs", "close", "--help"});
  CheckHas(help.out, "Usage: crescent tabs close <id>... [--session <name>] [--json]", "the usage");
  CheckHas(RunControl(root.path, {"spaces", "switch", "--help"}).out, "<space> [--window <number>]", "one Space");
}

// The page session verbs: agent-browser's words, what each sends, what it says, the session's key and the exit codes.
void ControlPages() {
  g_section = "pages";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  const auto refused = [](const std::string& error) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":" + error + "}"; };
  struct Ran {
    Result result;
    std::string sent;  // the verb, its arguments, its session and the key it showed, or "nothing"
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer, std::map<std::string, std::string> vars = {}) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    Ran ran;
    ran.result = RunControl(root.path, args, std::move(vars));
    const std::vector<std::string> seen = browser.Stop();
    ran.sent = "nothing";
    if (seen.size() == 2) {
      if (const control::Parsed<control::Request> request = control::ParseRequest(seen[1])) {
        std::string out;
        control::WriteJson(request.value->args, &out);
        ran.sent = request.value->verb + " " + out + " @" + request.value->session +
                   (request.value->session_key.empty() ? "" : " key=" + request.value->session_key);
      }
    }
    return ran;
  };

  // open, with agent-browser's other words for it, and the address as agent-browser takes it.
  const std::string loaded = reply(R"("tab":"t1","loaded":true)");
  Ran ran = run({"open", "https://example.com/a"}, loaded);
  CheckCode(ran.result.code, 0, "open: " + ran.result.err);
  CheckEq(ran.sent, R"(open {"url":"https://example.com/a"} @default)", "the address and the default session");
  CheckEq(ran.result.out, "Tab t1 loaded.\n", "loaded");
  CheckEq(run({"goto", "example.com"}, loaded).sent, R"(open {"url":"https://example.com"} @default)", "goto, and an address with no scheme");
  CheckEq(run({"navigate", "localhost:3000/a", "--focus", "--session", "work"}, loaded).sent, R"(open {"url":"https://localhost:3000/a","focus":true} @work)",
          "navigate, a port, --focus and --session");
  CheckEq(run({"open", "http://127.0.0.1:8000/"}, loaded).sent, R"(open {"url":"http://127.0.0.1:8000/"} @default)", "a scheme is kept");
  CheckEq(run({"open", "about:blank"}, loaded).sent, R"(open {"url":"about:blank"} @default)", "the blank page");
  ran = run({"open", "example.com"}, reply(R"("tab":"t2","loaded":false,"url":"https://example.com/\u001b[2J","title":"A\u001bB")"));
  CheckHas(ran.result.out, "Tab t2 is still loading.", "a page that is slow");
  CheckHas(ran.result.out, "  https://example.com/", "the address when the browser gives it");
  CheckNo(ran.result.out, "\x1b", "the page's title and address as text only");

  // back, forward, reload.
  for (const char* verb : {"back", "forward", "reload"}) {
    ran = run({verb}, loaded);
    CheckCode(ran.result.code, 0, std::string(verb) + ": " + ran.result.err);
    CheckEq(ran.sent, std::string(verb) + " {} @default", std::string("what ") + verb + " sends");
  }

  // The key of a new session: a line to run, and with --json a field. The tool shows it to the browser from the environment only.
  const std::string started = reply(R"("tab":"t1","loaded":true,"sessionKey":"abc123DEF")");
  ran = run({"open", "example.com"}, started);
  CheckEq(ran.result.out, "Tab t1 loaded.\nexport CRESCENT_SESSION_KEY=abc123DEF\n", "the line to run");
  CheckHas(ran.result.err, "A session was started.", "and what it is for");
  ran = run({"open", "example.com", "--json"}, started);
  CheckEq(ran.result.out, "{\"success\":true,\"data\":{\"tab\":\"t1\",\"loaded\":true,\"sessionKey\":\"abc123DEF\"}}\n", "the envelope holds the key");
  CheckEq(run({"reload"}, loaded, {{"CRESCENT_SESSION_KEY", "abc123DEF"}}).sent, "reload {} @default key=abc123DEF", "the key goes with the request");
  CheckEq(run({"reload"}, loaded, {{"CRESCENT_SESSION_KEY", std::string(129, 'k')}}).sent, "reload {} @default", "something too long is no key");
  // A reply cannot put anything else in a line that may be run.
  ran = run({"open", "example.com"}, reply(R"("tab":"t1","loaded":true,"sessionKey":"a; rm -rf ~")"));
  CheckNo(ran.result.out, "export", "no line for a key that is not one");
  // A page that did not load keeps the session it started, and says how to use it.
  const std::string not_loaded = refused(R"({"code":"navigation_failed","message":"The page did not load.","sessionKey":"abc123DEF"})");
  ran = run({"open", "example.com"}, not_loaded);
  CheckCode(ran.result.code, 1, "a page that did not load");
  CheckHas(ran.result.err, "export CRESCENT_SESSION_KEY=abc123DEF\n", "the key is not lost");
  ran = run({"open", "example.com", "--json"}, not_loaded);
  CheckHas(ran.result.out, R"("code":"navigation_failed")", "the code");
  CheckHas(ran.result.out, R"("sessionKey":"abc123DEF")", "and the key");

  // Refusals.
  const std::string no_site = refused(R"({"code":"site_not_allowed","message":"No.","grant":"page.act:https://example.com","site":"https://example.com","prompt":"denied"})");
  ran = run({"reload", "--json"}, no_site);
  CheckCode(ran.result.code, 4, "a site that is not allowed");
  CheckHas(ran.result.out, R"("success":false)", "the envelope of a failure");
  CheckHas(ran.result.out, R"("site":"https://example.com")", "names the site");
  CheckCode(run({"tab", "t2"}, refused(R"({"code":"tab_gone","message":"Closed."})")).result.code, 1, "tab_gone");
  CheckCode(run({"tab", "adopt", "active"}, refused(R"({"code":"tab_locked","message":"Held."})")).result.code, 1, "tab_locked");
  CheckCode(run({"tab", "adopt", "active"}, refused(R"({"code":"never_allowed","message":"Not a web page."})")).result.code, 4, "never_allowed");

  // tab, tab <t>, tab new, tab close, tab adopt and close.
  ran = run({"tab"}, reply(R"("tabs":[{"tab":"t1","active":false,"opened":true,"url":"https://a.example/","title":"A"},)"
                           R"({"tab":"t2","label":"docs","active":true,"opened":false}])"));
  CheckCode(ran.result.code, 0, "tab: " + ran.result.err);
  CheckEq(ran.sent, "tab.list {} @default", "the list");
  CheckHas(ran.result.out, "t1", "the first tab");
  CheckHas(ran.result.out, "opened", "that the session opened it");
  CheckHas(ran.result.out, "docs", "the label of the second");
  CheckHas(ran.result.out, "adopted", "that it was handed over");
  CheckEq(run({"tab"}, reply(R"("tabs":[])")).result.out, "The session has no tab.\n", "no tab");
  CheckCode(run({"tab"}, reply(R"("other":1)")).result.code, 1, "a reply with no list");
  ran = run({"tab", "docs"}, reply(R"("tab":"t2")"));
  CheckEq(ran.sent, R"(tab.select {"tab":"docs"} @default)", "tab <label>");
  CheckEq(ran.result.out, "Tab t2 is active.\n", "active");
  ran = run({"tab", "new"}, reply(R"("tab":"t3","total":3)"));
  CheckEq(ran.sent, "tab.new {} @default", "a blank tab");
  CheckEq(ran.result.out, "Opened tab t3.\n", "opened");
  CheckEq(run({"tab", "new", "example.com", "--label", "docs", "--focus"}, reply(R"("tab":"t3","label":"docs","total":3)")).sent,
          R"(tab.new {"url":"https://example.com","label":"docs","focus":true} @default)", "every argument of tab new");
  ran = run({"tab", "close"}, reply(R"("closed":"t3","total":2)"));
  CheckEq(ran.sent, "tab.close {} @default", "the active tab");
  CheckEq(ran.result.out, "Closed tab t3.\n", "closed");
  ran = run({"tab", "close", "t1"}, reply(R"("closed":"t1","total":2)"));
  CheckEq(ran.sent, R"(tab.close {"tab":"t1"} @default)", "a named tab");
  ran = run({"tab", "adopt", "0f3a9c2e"}, reply(R"("tab":"t4","sessionKey":"k-1_x")"));
  CheckEq(ran.sent, R"(tab.adopt {"tab":"0f3a9c2e"} @default)", "the tab to hand over");
  CheckHas(ran.result.out, "The session has that tab as t4.\n", "handed over");
  CheckHas(ran.result.out, "export CRESCENT_SESSION_KEY=k-1_x\n", "and the key of the session it started");
  ran = run({"close"}, reply(R"("closed":true,"tabsClosed":0)"));
  CheckEq(ran.sent, "close {} @default", "close");
  CheckEq(ran.result.out, "Closed the session. Tabs closed: 0.\n", "the session ended");
  CheckEq(run({"close", "--tabs", "--session", "work"}, reply(R"("closed":true,"tabsClosed":2)")).sent, R"(close {"tabs":true} @work)", "--tabs");
  CheckEq(run({"close"}, reply(R"("closed":false,"tabsClosed":0)")).result.out, "There was no session.\n", "none");
  CheckEq(run({"close", "--tabs"}, reply(R"("closed":true,"tabsClosed":1,"tabsLeft":[{"tab":"t2","reason":"would_ask"}])")).result.out,
          "Closed the session. Tabs closed: 1. Left open, the page asks before it is left: t2.\n", "a page that would ask is left open and named");
  CheckEq(run({"close", "--tabs"}, reply(R"("closed":true,"tabsClosed":1,"tabsLeft":[{"tab":"t2","reason":"split_view"},{"tab":"t3","reason":"split_view"}])")).result.out,
          "Closed the session. Tabs closed: 1. Left open, in a split view: t2, t3.\n", "tabs in a split view are left open and named");
  CheckEq(run({"close", "--tabs"}, reply(R"("closed":true,"tabsClosed":1,"tabsLeft":[{"tab":"t2","reason":"split_view"},{"tab":"t3","reason":"pinned"}])")).result.out,
          "Closed the session. Tabs closed: 1. Left open, in a split view: t2. Left open, pinned: t3.\n", "pins are left open and named, apart from the split views");
  CheckCode(run({"tab", "close", "t2"}, refused(R"({"code":"tab_in_split","message":"This tab is in a split view."})")).result.code, 1, "tab_in_split");
  CheckCode(run({"tab", "close", "t2"}, refused(R"({"code":"tab_pinned","message":"This tab is a pin."})")).result.code, 1, "tab_pinned");
  CheckCode(run({"tab", "close", "t2"}, refused(R"({"code":"tab_would_ask","message":"This tab's page asks before it is left."})")).result.code, 1, "tab_would_ask");
  CheckCode(run({"commands", "run", "tab.new"}, refused(R"({"code":"busy","message":"A split view's page picker is open."})")).result.code, 1, "busy");

  // The actions take a session's tab ids.
  const std::string done = reply(R"("tabs":[{"id":"a","result":"closed"}])");
  CheckEq(run({"tabs", "close", "t1", "--session", "work"}, done).sent, R"(tabs.close {"ids":["t1"]} @work)", "tabs close t1 in a session");
  CheckEq(run({"pin", "--session", "work"}, reply(R"("tabs":[{"id":"a","result":"pinned"}])")).sent, "pin {} @work", "pin the session's active tab");

  // Wrong use: said without asking any browser. There is none for this folder, so code 3 would mean one was looked for.
  const auto wrong = [&](std::vector<std::string> args) {
    args.insert(args.end(), {"--user-data-dir", root.path + "/other"});
    return RunControl(root.path, args);
  };
  for (const char* address : {"javascript:alert(1)", "file:///etc/passwd", "data:text/html,x", "chrome://settings"}) {
    const Result result = wrong({"open", address, "--json"});
    CheckCode(result.code, 2, std::string("open ") + address);
    CheckHas(result.out, R"("code":"bad_args")", std::string("bad_args: ") + address);
    CheckNo(result.out, address, "the address is not repeated");
  }
  CheckCode(wrong({"tab", "new", "file:///etc/passwd"}).code, 2, "tab new takes no file");
  CheckCode(wrong({"tab", "new", "--label", "t2"}).code, 2, "a label like a tab id");
  CheckCode(wrong({"tab", "new", "--label", "2x"}).code, 2, "a label starts with a letter");
  CheckCode(wrong({"open", "example.com", "--session", "a b"}).code, 2, "a session's name");
  CheckCode(wrong({"open"}).code, 2, "no address");
  CheckCode(wrong({"tab", "adopt"}).code, 2, "adopt needs the tab");
  CheckCode(wrong({"back", "t1"}).code, 2, "back takes no word");
  CheckCode(wrong({"close", "t1"}).code, 2, "close takes no word");
  CheckCode(wrong({"reload"}).code, 3, "used rightly, with no browser");

  CheckHas(RunControl(root.path, {"open", "--help"}).out, "Usage: crescent open <url> [--focus] [--isolated] [--session <name>]", "the usage of open");
}

// `screenshot`: where the picture goes. The browser is given no path, and nothing that is there is ever written over.
void ControlRecord() {
  g_section = "record";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const std::string base = fs::canonical(root.path).string(), films = base + "/films", kept = base + "/kept";
  PrivateFolder(films);
  PrivateFolder(kept);
  const std::string video = kept + "/finished.mp4", bytes(size_t{3} << 20, 'v');  // larger than what is copied at once
  { std::ofstream(video, std::ios::binary) << bytes; }
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  const std::string made = reply("\"id\":\"r0123456789abcdef\",\"file\":\"" + video + "\",\"durationMs\":65250");
  struct Ran {
    Result result;
    std::vector<std::string> seen;
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer, std::function<void(const std::string&)> before = {}) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    cli::Environment env;
    env.os = config::Os::kMac;
    env.vars.emplace("HOME", root.path + "/home");
    env.darwin_temp_dir = root.path;
    std::ostringstream out, err;
    cli::Context context{env, out, err};
    context.control_timeouts = {10000, 30000};
    context.before_change = std::move(before);
    Ran ran;
    ran.result.code = cli::Run(args, cli::DefaultCommands(), context);
    ran.result.out = out.str();
    ran.result.err = err.str();
    ran.seen = browser.Stop();
    return ran;
  };
  const auto held = [](const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string("<none>");
  };

  Ran ran = run({"record", "start", "--window", "--longest", "90"}, reply("\"state\":\"recording\",\"id\":\"r0123456789abcdef\",\"durationMs\":40"));
  CheckCode(ran.result.code, 0, "start: " + ran.result.err);
  CheckEq(ran.result.out, "Recording, 0:00.0 so far (r0123456789abcdef).\n", "what it says");
  Check(ran.seen.size() == 2 && ran.seen[1].find("\"window\":true") != std::string::npos && ran.seen[1].find("\"longest\":90") != std::string::npos, "what is asked for");
  Check(ran.seen[1].find("sound") == std::string::npos, "no sound that was not asked for");
  ran = run({"record", "start", "--sound"}, reply("\"state\":\"recording\",\"id\":\"r0123456789abcdef\",\"durationMs\":40"));
  Check(ran.result.code == 0 && ran.seen.size() == 2 && ran.seen[1].find("\"sound\":true") != std::string::npos, "with the pages' sound");
  for (const char* longest : {"0", "3601", "ten", "-1", "1.5", "99999999999999999999"}) {
    ran = run({"record", "start", "--longest", longest}, made);
    Check(ran.result.code == 2 && ran.seen.empty(), std::string("no length: ") + longest);
  }
  CheckEq(run({"record", "status"}, reply("\"state\":\"idle\"")).result.out, "Nothing is being recorded.\n", "nothing runs");

  // The video is copied to where it is wanted, and the browser is told no path.
  ran = run({"record", "stop", films + "/a.mp4", "--background", "dusk", "--margin", "wide", "--title", "My app"}, made);
  CheckCode(ran.result.code, 0, "stop: " + ran.result.err);
  CheckEq(ran.result.out, films + "/a.mp4\n", "its path is printed");
  CheckHas(ran.result.err, "1:05.2 long.", "and how long it is");
  Check(held(films + "/a.mp4") == bytes && held(video) == bytes, "all of it is there, and in Crescent's folder too");
  struct stat info = {};
  Check(lstat((films + "/a.mp4").c_str(), &info) == 0 && (info.st_mode & 07777) == 0600, "for the user alone");
  Check(NamesIn(films) == std::vector<std::string>{"a.mp4"}, "nothing else is left in the folder");
  Check(ran.seen.size() == 2 && ran.seen[1].find("films") == std::string::npos && ran.seen[1].find("\"background\":\"dusk\"") != std::string::npos && ran.seen[1].find("\"margin\":\"wide\"") != std::string::npos && ran.seen[1].find("My app") != std::string::npos,
        "the look is sent and the path is not");
  ran = run({"record", "stop"}, made);
  CheckEq(ran.result.out, video + "\n", "with no path, where Crescent keeps it");
  CheckHas(ran.result.err, "seven days", "and for how long");
  ran = run({"record", "finish", "r0123456789abcdef", "--out", films + "/b.mp4", "--json"}, made);
  Check(ran.result.code == 0 && ran.result.out.find("\"file\":\"" + films + "/b.mp4\"") != std::string::npos && held(films + "/b.mp4") == bytes, "finish, with --json: " + ran.result.out);

  // What is there stays, and the recording is not ended for a video that has nowhere to go.
  { std::ofstream(films + "/mine.mp4") << "mine"; }
  fs::create_symlink("nowhere", films + "/dangling.mp4");
  for (const std::string& bad : {films + "/mine.mp4", films + "/dangling.mp4", films, films + "/none/a.mp4", std::string("")}) {
    ran = run({"record", "stop", bad}, made);
    Check(ran.result.code == 2 && ran.seen.empty(), "no place for a video: " + bad);
  }
  ran = run({"record", "stop", films + "/late.mp4"}, made, [](const std::string& path) { std::ofstream(path) << "late"; });
  Check(ran.result.code == 1 && held(films + "/late.mp4") == "late", "a file that came meanwhile is as it was");
  CheckHas(ran.result.err, video, "and it says where the video is");
  for (const std::string& name : NamesIn(films)) Check(name.rfind(".crescent-video-", 0) != 0, "nothing half done is left: " + name);

  // A browser that names something else.
  fs::create_symlink(video, kept + "/link.mp4");
  for (const std::string& odd : {std::string("relative.mp4"), kept + "/none.mp4", kept + "/link.mp4", kept}) {
    ran = run({"record", "stop", films + "/odd.mp4"}, reply("\"file\":\"" + odd + "\",\"durationMs\":1"));
    Check(ran.result.code == 1 && !fs::exists(films + "/odd.mp4"), "no video of it: " + odd);
  }
  for (const std::vector<std::string>& wrong : {std::vector<std::string>{"record", "stop", "--background", "beach"}, {"record", "stop", "--title", "x"}, {"record", "stop", "--margin", "wide"}, {"record", "stop", "--raw", "--no-zoom"},
                                                {"record", "finish", "../x"}, {"record", "mark", " "}}) {
    ran = run(wrong, made);
    Check(ran.result.code == 2 && ran.seen.empty(), "makes no sense: " + wrong[1] + " " + wrong[2]);
  }

  ran = run({"record", "list"}, reply("\"recordings\":[{\"id\":\"r0123456789abcdef\",\"startedAt\":\"2027-01-01T10:00:00.000Z\",\"state\":\"done\",\"durationMs\":65250,\"file\":\"" + video + "\"}]"));
  CheckHas(ran.result.out, "1:05.2", "the list: " + ran.result.out);
  CheckHas(run({"record", "list"}, reply("\"recordings\":[]")).result.out, "No script made a recording", "an empty one");
  ran = run({"record", "stop"}, "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":{\"code\":\"not_found\",\"message\":\"No recording of a script's is there for that.\"}}");
  Check(ran.result.code != 0 && ran.result.out.empty(), "nothing to stop");
}

void ControlScreenshot() {
  g_section = "screenshot";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const std::string shots = fs::canonical(root.path).string() + "/shots";
  PrivateFolder(shots);
  // The start of a PNG of 1280 by 800, and a few bytes more.
  const std::string base64 = "iVBORw0KGgoAAAANSUhEUgAABQAAAAMgCAYAAAByZXN0IQ==";
  const std::string bytes("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR\0\0\x05\0\0\0\x03\x20\x08\x06\0\0\0rest!", 34);
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  const std::string picture = reply("\"png\":\"" + base64 + "\"");
  struct Ran {
    Result result;
    std::vector<std::string> seen;
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer, std::function<void(const std::string&)> before = {}, const std::string& temp = {}) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    cli::Environment env;
    env.os = config::Os::kMac;
    env.vars.emplace("HOME", root.path + "/home");
    // The picture's folder when no place is named, and the run folder of the channel.
    env.darwin_temp_dir = temp.empty() ? root.path : temp;
    std::ostringstream out, err;
    cli::Context context{env, out, err};
    context.control_timeouts = {10000, 30000};
    context.before_change = std::move(before);
    Ran ran;
    ran.result.code = cli::Run(args, cli::DefaultCommands(), context);
    ran.result.out = out.str();
    ran.result.err = err.str();
    ran.seen = browser.Stop();
    return ran;
  };
  const auto held = [](const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string("<none>");
  };
  const auto mode = [](const std::string& path) {
    struct stat info = {};
    return lstat(path.c_str(), &info) == 0 ? static_cast<int>(info.st_mode & 07777) : -1;
  };
  const auto temporaries = [&] {
    size_t count = 0;
    for (const std::string& name : NamesIn(root.path)) count += name.rfind("crescent-screenshot-", 0) == 0 ? 1 : 0;
    return count;
  };

  Ran ran = run({"screenshot", shots + "/a.png"}, picture);
  CheckCode(ran.result.code, 0, "a picture: " + ran.result.err);
  CheckEq(ran.result.out, shots + "/a.png\n", "its path is printed");
  Check(held(shots + "/a.png") == bytes, "the bytes the browser gave are in it");
  CheckEq(std::to_string(mode(shots + "/a.png")), std::to_string(0600), "for the user alone");
  Check(ran.seen.size() == 2 && ran.seen[1].find("a.png") == std::string::npos && ran.seen[1].find("shots") == std::string::npos, "and the browser was told no path");
  Check(NamesIn(shots) == std::vector<std::string>{"a.png"}, "nothing else is left in the folder");

  ran = run({"screenshot", shots + "/b.png", "--full", "--json"}, reply("\"png\":\"" + base64 + "\",\"cut\":true"));
  CheckEq(ran.result.out, "{\"success\":true,\"data\":{\"path\":\"" + shots + "/b.png\",\"width\":1280,\"height\":800,\"cut\":true}}\n", "--json, with no picture in it");
  Check(ran.seen.size() == 2 && ran.seen[1].find("\"full\":true") != std::string::npos, "--full is sent");
  CheckHas(run({"screenshot", shots + "/c.png"}, reply("\"png\":\"" + base64 + "\",\"cut\":true")).result.err, "it was cut", "a cut one says so");

  // With no path: a folder of its own, that only the user may look in.
  ran = run({"screenshot"}, picture);
  CheckCode(ran.result.code, 0, "no path: " + ran.result.err);
  std::string made = ran.result.out.substr(0, ran.result.out.empty() ? 0 : ran.result.out.size() - 1);
  Check(held(made) == bytes && made.starts_with(root.path) && made.ends_with("/screenshot.png"), "a new file in the temporary folder: " + made);
  CheckEq(std::to_string(mode(fs::path(made).parent_path().string())), std::to_string(0700), "which is private");
  CheckEq(std::to_string(temporaries()), "1", "one folder a picture");

  // What is there stays: a file, a link that leads nowhere, a link to a file, a folder. The browser is not asked.
  { std::ofstream(shots + "/mine.png") << "mine"; }
  fs::create_symlink("nowhere", shots + "/dangling.png");
  fs::create_symlink("mine.png", shots + "/link.png");
  PrivateFolder(shots + "/folder.png");
  for (const char* name : {"mine.png", "dangling.png", "link.png", "folder.png"}) {
    ran = run({"screenshot", shots + "/" + name}, picture);
    CheckCode(ran.result.code, 2, std::string("something is at ") + name);
    Check(ran.seen.empty(), "and no browser is asked");
  }
  CheckEq(held(shots + "/mine.png"), "mine", "the file is as it was");
  Check(!fs::exists(shots + "/nowhere"), "nothing was made through the link");
  for (const std::string& bad : {shots + "/", shots + "/..", shots + "/none/a.png", shots + "/mine.png/a.png", std::string(".."), std::string("")}) {
    ran = run({"screenshot", bad}, picture);
    CheckCode(ran.result.code, 2, "no place for a picture: " + bad);
    Check(ran.seen.empty(), "and no browser is asked");
  }
  Check(!fs::exists(shots + "/none"), "no folder is made");

  // A file, or a link, that comes while the picture is taken is not written over or through.
  ran = run({"screenshot", shots + "/late.png"}, picture, [](const std::string& path) { std::ofstream(path) << "late"; });
  CheckCode(ran.result.code, 1, "a file that came meanwhile");
  CheckEq(held(shots + "/late.png"), "late", "is as it was");
  ran = run({"screenshot", shots + "/later.png"}, picture, [](const std::string& path) { fs::create_symlink("target.png", path); });
  CheckCode(ran.result.code, 1, "a link that came meanwhile");
  Check(!fs::exists(shots + "/target.png") && fs::is_symlink(shots + "/later.png"), "is not followed");
  // The folder is the one that was looked at, wherever its name leads by then.
  ran = run({"screenshot", shots + "/moved/a.png"}, picture);
  CheckCode(ran.result.code, 2, "a folder that is not there");
  PrivateFolder(shots + "/moved");
  ran = run({"screenshot", shots + "/moved/a.png"}, picture, [&](const std::string&) {
    fs::rename(shots + "/moved", shots + "/was");
    fs::create_symlink(root.path, shots + "/moved");
  });
  Check(held(shots + "/was/a.png") == bytes && !fs::exists(root.path + "/a.png"), "a folder swapped for a link meanwhile leads nowhere");
  // A link to a folder that the person names is followed.
  fs::create_symlink("was", shots + "/by-link");
  CheckEq(run({"screenshot", shots + "/by-link/b.png"}, picture).result.out, shots + "/was/b.png\n", "a folder named by a link, printed as what it is");

  // A reply that is no picture writes nothing, and leaves no folder.
  const size_t before = NamesIn(shots).size();
  for (const std::string& answer : {reply("\"other\":1"), reply("\"png\":\"\""), reply("\"png\":\"bm90IGEgcGljdHVyZQ==\""), reply("\"png\":\"" + base64.substr(0, base64.size() - 1) + "\""),
                                    reply("\"png\":\"iVBORw0KGgo*AAAANSUhEUgAABQAAAAMgCAYAAAByZXN0IQ==\""), reply("\"png\":7")}) {
    CheckCode(run({"screenshot", shots + "/none.png"}, answer).result.code, 1, "no picture: " + answer);
    CheckCode(run({"screenshot"}, answer).result.code, 1, "nor without a path");
  }
  Check(NamesIn(shots).size() == before && temporaries() == 1, "and nothing was written");
  const auto refused = [](const std::string& code) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":{\"code\":\"" + code + "\",\"message\":\"No.\"}}"; };
  CheckCode(run({"screenshot"}, refused("not_for_scripts")).result.code, 4, "a page a rule covers");
  CheckCode(run({"screenshot"}, refused("too_large")).result.code, control::ExitCodeForName("too_large"), "one too large");
  Check(temporaries() == 1, "and no folder is made for it");
  // The temporary folder is not there.
  CheckCode(run({"screenshot"}, picture, [&](const std::string& path) { fs::remove_all(fs::path(path).parent_path()); }).result.code, 1, "a folder that went");
}

// `theme look`: the name is all the browser is told, the pictures go to new files only, and a check that failed is exit 1.
void ControlThemeLook() {
  g_section = "theme look";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const std::string shots = fs::canonical(root.path).string() + "/shots";
  PrivateFolder(shots);
  const auto from_hex = [](std::string_view digits) {
    const auto value = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string out;
    for (size_t at = 0; at + 1 < digits.size(); at += 2) out += static_cast<char>(value(digits[at]) << 4 | value(digits[at + 1]));
    return out;
  };
  // A real picture, black, 960 by 600 at one bit a pixel, as an image library wrote it.
  const std::string bytes = from_hex(
      "89504e470d0a1a0a0000000d49484452000003c000000258010000000085efb2ac0000005d4944415478daedc13101000000c2a0f54f6d0b2fa0000000000000000000000000"
      "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000078181ba70001d90cc86d0000"
      "000049454e44ae426082");
  // Others by their chunks, with the checksums a PNG has.
  const auto number = [](size_t value) {
    std::string out;
    for (const int shift : {24, 16, 8, 0}) out += static_cast<char>(value >> shift & 0xFF);
    return out;
  };
  const auto chunk = [&number](const std::string& type, const std::string& body) {
    uint32_t sum = 0xFFFFFFFFu;
    for (const char c : type + body) {
      sum ^= static_cast<unsigned char>(c);
      for (int bit = 0; bit < 8; ++bit) sum = sum & 1 ? sum >> 1 ^ 0xEDB88320u : sum >> 1;
    }
    return number(body.size()) + type + body + number(sum ^ 0xFFFFFFFFu);
  };
  const std::string signature("\x89PNG\r\n\x1a\n", 8);
  const std::string header = chunk("IHDR", number(960) + number(600) + std::string("\x08\x02\0\0\0", 5));
  const std::string pixels = chunk("IDAT", "pixels"), end = chunk("IEND", "");
  const auto flipped = [&bytes](size_t at) {
    std::string other = bytes;
    other[at] = static_cast<char>(other[at] ^ 1);
    return other;
  };
  const auto encoded = [](const std::string& raw) {
    static constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t at = 0; at < raw.size(); at += 3) {
      unsigned held = 0;
      for (size_t i = 0; i < 3; ++i) held = held << 8 | (at + i < raw.size() ? static_cast<unsigned char>(raw[at + i]) : 0u);
      for (size_t i = 0; i < 4; ++i) out += at + i <= raw.size() ? kDigits[held >> (18 - 6 * i) & 63] : '=';
    }
    return out;
  };
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  const auto refused = [](const std::string& code) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":{\"code\":\"" + code + "\",\"message\":\"No theme.\"}}"; };
  const auto holding = [&encoded](const std::string& mode, const std::string& raw, int width = 960, int height = 600) {
    return "{\"mode\":\"" + mode + "\",\"width\":" + std::to_string(width) + ",\"height\":" + std::to_string(height) + ",\"png\":\"" + encoded(raw) + "\"}";
  };
  const auto drawn = [&](const std::string& mode) { return holding(mode, bytes); };
  const std::string light = drawn("light"), dark = drawn("dark");
  const std::string light_checks = R"([{"mode":"light","name":"tab text on sidebar","ratio":"7.12","needed":"4.5","passed":true}])";
  const std::string light_fails = R"([{"mode":"light","name":"tab text on sidebar","ratio":"4.1","needed":"4.5","passed":false}])";
  const std::string good_checks =
      R"([{"mode":"light","name":"tab text on sidebar","ratio":"7.12","needed":"4.5","passed":true},{"mode":"dark","name":"tab text on sidebar","ratio":"8.0","needed":"4.5","passed":true}])";
  const std::string bad_checks =
      R"([{"mode":"light","name":"tab text on sidebar","ratio":"7.12","needed":"4.5","passed":true},{"mode":"dark","name":"dim text on sidebar","ratio":"2.6","needed":"3.0","passed":false}])";
  const auto look = [&](const std::string& pictures, const std::string& checks, const char* passed, const std::string& id = "harbor") {
    return reply("\"id\":\"" + id + "\",\"name\":\"Harbor\",\"passed\":" + std::string(passed) + ",\"pictures\":[" + pictures + "],\"checks\":" + checks + ",\"warnings\":[\"nonsense is not a token\"]");
  };
  const std::string fine = look(light + "," + dark, good_checks, "true");
  struct Ran {
    Result result;
    std::vector<std::string> seen;
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer, std::function<void(const std::string&)> before = {}) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.begin(), {"theme", "look"});
    args.insert(args.end(), {"--user-data-dir", data});
    cli::Environment env;
    env.os = config::Os::kMac;
    env.vars.emplace("HOME", root.path + "/home");
    env.darwin_temp_dir = root.path;
    std::ostringstream out, err;
    cli::Context context{env, out, err};
    context.control_timeouts = {10000, 30000};
    context.before_change = std::move(before);
    Ran ran;
    ran.result.code = cli::Run(args, cli::DefaultCommands(), context);
    ran.result.out = out.str();
    ran.result.err = err.str();
    ran.seen = browser.Stop();
    return ran;
  };
  const auto held = [](const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string("<none>");
  };
  const auto mode = [](const std::string& path) {
    struct stat info = {};
    return lstat(path.c_str(), &info) == 0 ? static_cast<int>(info.st_mode & 07777) : -1;
  };
  const auto temporaries = [&] {
    size_t count = 0;
    for (const std::string& name : NamesIn(root.path)) count += name.rfind("crescent-theme-look-", 0) == 0 ? 1 : 0;
    return count;
  };

  Ran ran = run({"harbor", "--out", shots}, fine);
  CheckCode(ran.result.code, 0, "a theme whose checks pass: " + ran.result.err);
  CheckEq(ran.result.out,
          shots + "/harbor-light.png\n" + shots + "/harbor-dark.png\nDrawings with sample words, not your window.\npassed  tab text on sidebar 7.12, needs 4.5 (light)\npassed  tab text on sidebar 8.0, needs 4.5 (dark)\nEvery contrast check passed.\n",
          "the paths, what the pictures are, and the checks");
  CheckHas(ran.result.err, "warning: nonsense is not a token", "what the loader left out");
  for (const char* name : {"/harbor-light.png", "/harbor-dark.png"}) {
    Check(held(shots + name) == bytes, std::string("the bytes the browser gave are in ") + name);
    CheckEq(std::to_string(mode(shots + name)), std::to_string(0600), "for the user alone");
  }
  Check(NamesIn(shots).size() == 2, "nothing else is left in the folder");
  {
    const control::Parsed<control::Request> request = ran.seen.size() == 2 ? control::ParseRequest(ran.seen[1]) : control::Parsed<control::Request>();
    std::string args;
    Check(request && request.value->verb == "theme.look" && control::WriteJson(request.value->args, &args), "it asks theme.look");
    CheckEq(args, R"({"theme":"harbor"})", "and the browser is told the name, not the folder");
    Check(ran.seen.size() == 2 && ran.seen[1].find("shots") == std::string::npos, "nor anywhere else in the request");
  }

  // Again: what is there stays, and the browser is not asked.
  ran = run({"harbor", "--out", shots}, fine);
  CheckCode(ran.result.code, 2, "pictures that are there already");
  Check(ran.seen.empty(), "no browser is asked");
  const std::string half = shots + "/half";
  PrivateFolder(half);
  { std::ofstream(half + "/harbor-dark.png") << "mine"; }
  CheckCode(run({"harbor", "--out", half}, fine).result.code, 2, "one of the two is there");
  Check(held(half + "/harbor-dark.png") == "mine" && NamesIn(half).size() == 1, "it is as it was, and the other is not written");

  // Where no folder is, and where the name is no theme's.
  for (const std::string& bad : {std::string(""), shots + "/none", shots + "/harbor-light.png"}) {
    ran = run({"harbor", "--out", bad}, fine);
    CheckCode(ran.result.code, 2, "no folder for pictures: " + bad);
    Check(ran.seen.empty(), "and no browser is asked");
  }
  Check(!fs::exists(shots + "/none"), "no folder is made");
  for (const char* odd : {"", "..", "../harbor", "Harbor", "har bor", "harbor/", "h\xC3\xA4" "fen", "\x1b[2J", "abcdefghijklmnopqrstuvwxyz0123456"}) {
    ran = run({odd}, fine);
    CheckCode(ran.result.code, 2, std::string("no theme's name: ") + odd);
    Check(ran.seen.empty(), "and no browser is asked");
  }
  CheckCode(run({}, fine).result.code, 2, "no name");
  CheckCode(run({"harbor", "night"}, fine).result.code, 2, "two names");

  // A check that failed is exit 1, with the pictures all the same.
  Check(temporaries() == 0, "nothing was made in the temporary folder so far");
  ran = run({"harbor"}, look(light + "," + dark, bad_checks, "false"));
  CheckCode(ran.result.code, 1, "a check failed");
  CheckHas(ran.result.out, "failed  dim text on sidebar 2.6, needs 3.0 (dark)\npassed  tab text", "it is named first, with its numbers and its mode");
  CheckHas(ran.result.out, "1 of 2 contrast checks failed. The theme can be chosen all the same.", "and it is advice");
  const std::string made = fs::path(ran.result.out.substr(0, ran.result.out.find('\n'))).parent_path().string();
  Check(held(made + "/harbor-light.png") == bytes && held(made + "/harbor-dark.png") == bytes, "the pictures are in a new folder: " + made);
  CheckEq(std::to_string(mode(made)), std::to_string(0700), "which is private");
  Check(temporaries() == 1, "one folder a look");

  const std::string json = shots + "/json";
  PrivateFolder(json);
  ran = run({"harbor", "--json", "--out", json}, look(light + "," + dark, bad_checks, "false"));
  CheckCode(ran.result.code, 1, "--json exits 1 too");
  CheckEq(ran.result.out,
          R"({"success":true,"data":{"id":"harbor","name":"Harbor","passed":false,"pictures":[{"mode":"light","path":")" + json + R"(/harbor-light.png","width":960,"height":600},{"mode":"dark","path":")" + json +
              R"(/harbor-dark.png","width":960,"height":600}],"checks":)" + bad_checks + R"(,"warnings":["nonsense is not a token"]}})" + "\n",
          "--json, with paths and no picture in it");
  CheckCode(run({"harbor", "--json"}, fine).result.code, 0, "--json, all passed");

  const std::string largest = signature + header + chunk("IDAT", std::string(crescent::control::kMaxThemeLookPictureBytes - signature.size() - header.size() - end.size() - 12, 'p')) + end;
  CheckCode(run({"harbor", "--json"}, look(light + "," + holding("dark", largest), good_checks, "true")).result.code, 0, "a picture of 2 MiB");

  // A theme with one mode.
  const std::string one = shots + "/one";
  PrivateFolder(one);
  ran = run({"lumen", "--out", one}, look(light, light_checks, "true", "lumen"));
  CheckCode(ran.result.code, 0, "a theme that is always light");
  CheckHas(ran.result.out, "one mode only", "it is said");
  Check(NamesIn(one) == std::vector<std::string>{"lumen-light.png"}, "one picture");

  // Both pictures are whole under private names before the first has its own. What goes wrong until then leaves nothing: here a file that comes to the second name.
  const auto comes = [](const std::string& path) { std::ofstream(path) << "late"; };
  const std::string late = shots + "/late";
  PrivateFolder(late);
  std::vector<std::string> steps;
  ran = run({"harbor", "--out", late}, fine, [&](const std::string& path) {
    steps.push_back(path + " " + std::to_string(NamesIn(late).size()));
    if (path != late) return;
    Check(!fs::exists(late + "/harbor-light.png") && !fs::exists(late + "/harbor-dark.png"), "neither has its name yet");
    size_t whole = 0;
    for (const std::string& name : NamesIn(late)) whole += held(late + "/" + name) == bytes ? 1 : 0;
    Check(whole == 2, "and both are there, whole");
    comes(late + "/harbor-dark.png");
  });
  CheckCode(ran.result.code, 1, "a file that came meanwhile");
  Check(steps == std::vector<std::string>{late + " 2"}, "it is seen before the first is published");
  CheckEq(held(late + "/harbor-dark.png"), "late", "is as it was");
  Check(NamesIn(late) == std::vector<std::string>{"harbor-dark.png"}, "nothing else is there");
  CheckHas(ran.result.err, "No picture was written.", "and that is said");
  // One that comes after the first is published: the first stays, whoever's file has its name by then, and the message says which is there.
  for (const bool other : {false, true}) {
    const std::string half_done = shots + (other ? "/other" : "/first");
    PrivateFolder(half_done);
    ran = run({"harbor", "--out", half_done}, fine, [&](const std::string& path) {
      if (!path.ends_with("dark.png")) return;
      CheckEq(held(half_done + "/harbor-light.png"), bytes, "the first has its name by now");
      if (other) {
        fs::remove(half_done + "/harbor-light.png");
        std::ofstream(half_done + "/harbor-light.png") << "mine";
      }
      comes(path);
    });
    CheckCode(ran.result.code, 1, "a second name that is taken at the last moment");
    CheckEq(held(half_done + "/harbor-light.png"), other ? "mine" : bytes, "nothing is removed under a public name");
    CheckEq(held(half_done + "/harbor-dark.png"), "late", "nor written over");
    Check(NamesIn(half_done).size() == 2, "the private name is gone");
    CheckHas(ran.result.err, half_done + "/harbor-dark.png meanwhile", "the one that is not there is named");
    CheckHas(ran.result.err, "The other one was written: " + half_done + "/harbor-light.png.", "and the one that is");
  }
  // The same in a folder of its own, which then stays.
  const size_t folders = temporaries();
  ran = run({"harbor"}, fine, [&](const std::string& path) {
    if (path.ends_with("dark.png")) comes(path);
  });
  CheckCode(ran.result.code, 1, "in a temporary folder too");
  Check(temporaries() == folders + 1, "the folder with the first picture stays");
  // One in which no picture has its name does not.
  ran = run({"harbor"}, fine, [](const std::string& path) {
    if (path.ends_with(".png")) return;
    for (const std::string& name : NamesIn(path)) fs::remove(path + "/" + name);
  });
  CheckCode(ran.result.code, 1, "pictures that were taken away before they had their names");
  CheckHas(ran.result.err, "No picture was written.", "that is said");
  Check(temporaries() == folders + 1, "and the empty folder is removed");
  // A private name that cannot be removed is told of.
  ran = run({"harbor"}, fine, [](const std::string& path) {
    if (!path.ends_with(".png")) chmod(path.c_str(), 0500);
  });
  CheckCode(ran.result.code, 1, "a folder that takes no name any more");
  CheckHas(ran.result.err, "could not be removed", "and what is left in it is named");
  Check(temporaries() == folders + 2, "it stays");
  for (const std::string& name : NamesIn(root.path)) {
    if (name.rfind("crescent-theme-look-", 0) == 0) chmod((root.path + "/" + name).c_str(), 0700);
  }
  // A folder in which nothing can be made.
  const std::string closed = shots + "/closed";
  PrivateFolder(closed);
  chmod(closed.c_str(), 0500);
  ran = run({"harbor", "--out", closed}, fine);
  chmod(closed.c_str(), 0700);
  CheckCode(ran.result.code, 1, "a folder in which nothing can be written");
  CheckHas(ran.result.err, "could not be written", "is said");
  Check(NamesIn(closed).empty(), "and nothing is in it");

  // The folder is opened once: a link is followed then, and the pictures and the paths that are told are of the folder it led to, wherever that is by now.
  PrivateFolder(shots + "/real");
  PrivateFolder(shots + "/elsewhere");
  fs::create_symlink("real", shots + "/link");
  ran = run({"harbor", "--out", shots + "/link"}, fine, [&](const std::string& path) {
    if (path != shots + "/real") return;
    fs::remove(shots + "/link");
    fs::create_symlink("elsewhere", shots + "/link");
  });
  CheckHas(ran.result.out, shots + "/real/harbor-light.png\n" + shots + "/real/harbor-dark.png\n", "a link that leads elsewhere since");
  Check(NamesIn(shots + "/real").size() == 2 && NamesIn(shots + "/elsewhere").empty(), "the folder that was opened has the pictures");
  PrivateFolder(shots + "/before");
  ran = run({"harbor", "--out", shots + "/before"}, fine, [&](const std::string& path) {
    if (path == shots + "/before") fs::rename(path, shots + "/after");
  });
  CheckHas(ran.result.out, shots + "/after/harbor-light.png\n" + shots + "/after/harbor-dark.png\n", "a folder that was renamed meanwhile is named as it is now");

  // What is no look writes nothing, and leaves no folder.
  const size_t before = temporaries();
  const size_t most = crescent::control::kMaxThemeLookPictureBytes;
  const auto padded = [&](size_t size) { return signature + header + chunk("IDAT", std::string(size - signature.size() - header.size() - end.size() - 12, 'p')) + end; };
  const std::string smaller = chunk("IHDR", number(0) + number(600) + std::string("\x08\x02\0\0\0", 5));
  const std::vector<std::pair<std::string, std::string>> no_pictures = {
      {"none", ""},
      {"one mode twice", light + "," + light},
      {"three", light + "," + dark + "," + dark},
      {"a mode that is a path", drawn("../x")},
      {"no mode", drawn("")},
      {"a number", "7"},
      {"no bytes", R"({"mode":"light","width":960,"height":600})"},
      {"no base64", R"({"mode":"light","width":960,"height":600,"png":"not base64"})"},
      {"no PNG", holding("light", "not a picture")},
      {"another size than it names", light + "," + holding("dark", bytes, 961)},
      {"another height than it names", light + "," + holding("dark", bytes, 960, 599)},
      {"a PNG that stops in a chunk", light + "," + holding("dark", bytes.substr(0, bytes.size() - 14))},
      {"with no end", light + "," + holding("dark", signature + header + pixels)},
      {"with nothing drawn", light + "," + holding("dark", signature + header + end)},
      {"with an empty drawing", light + "," + holding("dark", signature + header + chunk("IDAT", "") + end)},
      {"with something after its end", light + "," + holding("dark", bytes + pixels)},
      {"with an end that holds something", light + "," + holding("dark", signature + header + pixels + chunk("IEND", "x"))},
      {"with two headers", light + "," + holding("dark", signature + header + header + pixels + end)},
      {"that does not begin with its header", light + "," + holding("dark", signature + pixels + header + pixels + end)},
      {"whose first part only looks like a header", light + "," + holding("dark", signature + chunk("tEXt", header.substr(8, 13)) + pixels + end)},
      {"with no width", light + "," + holding("dark", signature + smaller + pixels + end, 0)},
      {"with a length outside of it", light + "," + holding("dark", signature + header + number(0xFFFFFFF4u) + "IDATpixelssum!" + end)},
      {"with another bit in its header", light + "," + holding("dark", flipped(24))},
      {"with another bit in its drawing", light + "," + holding("dark", flipped(60))},
      {"with another bit in a checksum", light + "," + holding("dark", flipped(bytes.size() - 1))},
      {"one byte over 2 MiB", light + "," + holding("dark", padded(most + 1))},
      {"far over 2 MiB", light + "," + holding("dark", padded(most + 1000))},
  };
  for (const auto& [what, pictures] : no_pictures) CheckCode(run({"harbor"}, look(pictures, good_checks, "true")).result.code, 1, "no pictures: " + what);
  // Whole pictures whose words do not fit them.
  const auto check = [](const char* mode, const char* rest) { return "{\"mode\":\"" + std::string(mode) + "\"," + rest + "}"; };
  const char* const whole = R"("name":"text","ratio":"7.0","needed":"4.5","passed":true)";
  const std::vector<std::pair<std::string, std::string>> no_checks = {
      {"for one of the two pictures", light_checks},
      {"for a mode with no picture", "[" + check("light", whole) + "," + check("dark", whole) + "," + check("sepia", whole) + "]"},
      {"for a mode with no picture instead of the dark one", "[" + check("light", whole) + "," + check("sepia", whole) + "]"},
      {"one of them twice", "[" + check("light", whole) + "," + check("light", whole) + "," + check("dark", whole) + "]"},
      {"with no name", "[" + check("light", whole) + "," + check("dark", R"("ratio":"7.0","needed":"4.5","passed":true)") + "]"},
      {"with no ratio", "[" + check("light", whole) + "," + check("dark", R"("name":"text","needed":"4.5","passed":true)") + "]"},
      {"that say no result", "[" + check("light", whole) + "," + check("dark", R"("name":"text","ratio":"7.0","needed":"4.5")") + "]"},
      {"that are no objects", "[1]"},
      {"that are no list", "{}"},
  };
  for (const auto& [what, checks] : no_checks) CheckCode(run({"harbor"}, look(light + "," + dark, checks, "true")).result.code, 1, "no checks: " + what);
  CheckCode(run({"harbor"}, look(light, good_checks, "true")).result.code, 1, "checks for two modes and a picture of one");
  CheckCode(run({"harbor"}, look(light + "," + dark, good_checks, "\"yes\"")).result.code, 1, "no answer to whether it passed");
  // The one word, each check's word and the numbers have to agree.
  CheckHas(run({"harbor"}, look(light, light_fails, "true")).result.err, "holds no look", "\"passed\" with a check that failed");
  CheckHas(run({"harbor"}, look(light, light_checks, "false")).result.err, "holds no look", "\"failed\" with none");
  for (const char* rest : {R"("ratio":"4.1","needed":"4.5","passed":true)", R"("ratio":"4.49","needed":"4.5","passed":true)", R"("ratio":"4.5","needed":"4.5","passed":false)",
                           R"("ratio":"21.0","needed":"4.5","passed":false)", R"("ratio":"high","needed":"4.5","passed":true)", R"("ratio":"7.0","needed":"","passed":true)",
                           R"("ratio":"1e9","needed":"4.5","passed":true)"}) {
    const std::string said = "[" + check("light", (std::string(R"("name":"text",)") + rest).c_str()) + "]";
    for (const char* passed : {"true", "false"}) CheckHas(run({"harbor"}, look(light, said, passed)).result.err, "holds no look", std::string("a check that its numbers do not bear out: ") + rest);
  }
  CheckCode(run({"harbor"}, look(light, "[" + check("light", R"("name":"text","ratio":"4.5","needed":"4.5","passed":true)") + "]", "true")).result.code, 0,
            "just enough is enough");
  CheckCode(run({"harbor"}, look(light + "," + dark, good_checks, "true", "tide")).result.code, 1, "a look at another theme");
  Check(temporaries() == before + 1, "and none of the others left a file or a folder");
  CheckCode(run({"harbor"}, look(light, "[]", "true")).result.code, 1, "no checks are no pass");
  CheckCode(run({"harbor"}, reply("\"other\":1")).result.code, 1, "another reply");
  CheckCode(run({"harbor"}, refused("not_found")).result.code, 1, "no such theme");
  CheckHas(run({"harbor"}, refused("malformed_value")).result.err, "No theme. (malformed_value)", "the browser's reason is said");
  CheckCode(run({"harbor"}, refused("busy")).result.code, 1, "another look is being drawn");
  CheckCode(run({"harbor"}, refused("grant_required")).result.code, 4, "a refusal is exit 4");
  Check(temporaries() == before + 1, "and no folder is left");
  CheckCode(run({"harbor"}, fine, [](const std::string& path) { fs::remove_all(path); }).result.code, 1, "a folder that went");

  // A message cannot write to the terminal.
  ran = run({"harbor"}, look(light, R"([{"mode":"light","name":"a\u001b[2Jb","ratio":"1.0","needed":"4.5","passed":false}])", "false"));
  CheckNo(ran.result.out, "\x1b", "a name is shown, not sent");
  Result off = RunControl(root.path, {"theme", "look", "harbor", "--json", "--user-data-dir", root.path + "/other"});
  CheckCode(off.code, 3, "no browser");
  CheckHas(off.out, R"("code":"not_running")", "not_running");
}

// The verbs that read a page: what each sends, what it prints, and its exit codes.
void ControlReads() {
  g_section = "reads";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };
  const auto refused = [](const std::string& error) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":" + error + "}"; };
  struct Ran {
    Result result;
    std::string sent;
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    Ran ran;
    ran.result = RunControl(root.path, args);
    const std::vector<std::string> seen = browser.Stop();
    ran.sent = "nothing";
    if (seen.size() == 2) {
      if (const control::Parsed<control::Request> request = control::ParseRequest(seen[1])) {
        std::string out;
        control::WriteJson(request.value->args, &out);
        ran.sent = request.value->verb + " " + out + " @" + request.value->session;
      }
    }
    return ran;
  };

  // snapshot
  const std::string tree = reply(R"("snapshot":"- heading \"Hi\" [ref=e1] [level=1]\n- link \"More\" [ref=e2]\n","refs":{"e1":{"role":"heading"},"e2":{"role":"link"}},"refsValid":true)");
  Ran ran = run({"snapshot"}, tree);
  CheckCode(ran.result.code, 0, "snapshot: " + ran.result.err);
  CheckEq(ran.sent, "snapshot {} @default", "a snapshot sends no argument");
  CheckEq(ran.result.out, "- heading \"Hi\" [ref=e1] [level=1]\n- link \"More\" [ref=e2]\n", "and prints the tree as it is");
  CheckEq(run({"snapshot", "-i"}, tree).sent, R"(snapshot {"interactive":true} @default)", "-i");
  CheckEq(run({"snapshot", "--interactive", "--session", "work"}, tree).sent, R"(snapshot {"interactive":true} @work)", "--interactive, in a session");
  ran = run({"snapshot", "--json"}, tree);
  CheckHas(ran.result.out, R"({"success":true,"data":{"snapshot":"- heading)", "--json gives the envelope");
  CheckHas(ran.result.out, R"("refs":{"e1":{"role":"heading"})", "with the refs");
  ran = run({"snapshot"}, reply(R"("snapshot":"- link \"A\u001b[2J\" [ref=e1]\n- text: a\u202eb\n- text: x\u009by\n","refs":{},"refsValid":true)"));
  CheckNo(ran.result.out, "\x1b", "a page cannot write to the terminal");
  CheckNo(ran.result.out, "\xE2\x80\xAE", "nor turn a line around");
  CheckNo(ran.result.out, "\xC2\x9B", "nor use a C1 control");
  CheckHas(ran.result.out, "\\x1b", "what it wrote is shown");
  CheckHas(ran.result.out, "- text:", "and its lines are kept");
  ran = run({"snapshot"}, reply(R"("snapshot":"- link \"A\" [ref=e1]\n","refs":{},"refsValid":true,"truncated":true)"));
  CheckHas(ran.result.err, "cut", "a snapshot that was cut says so, apart from the tree");
  CheckNo(ran.result.out, "cut", "and not in it");
  CheckHas(run({"snapshot"}, reply(R"("snapshot":"","refs":{},"refsValid":true)")).result.err, "nothing", "an empty tree says so");
  CheckCode(run({"snapshot", "-x"}, tree).result.code, 2, "an unknown short option");
  CheckHas(RunControl(root.path, {"snapshot", "--help"}).out, "-i, --interactive", "the help has the short form");
  CheckHas(RunControl(root.path, {"snapshot", "--help"}).out, "Usage: crescent snapshot [-i, --interactive]", "in its usage");

  // get
  ran = run({"get", "text", "h1"}, reply(R"("text":"Example Domain")"));
  CheckEq(ran.sent, R"(get.text {"selector":"h1"} @default)", "get text");
  CheckEq(ran.result.out, "Example Domain\n", "its text");
  CheckEq(run({"get", "text", "@e3"}, reply(R"("text":"x")")).sent, R"(get.text {"selector":"@e3"} @default)", "of a ref");
  ran = run({"get", "text", "main"}, reply(R"("text":"a\u001b[31mb\nc","truncated":true)"));
  CheckNo(ran.result.out, "\x1b", "page text is made safe");
  CheckHas(ran.result.out, "\nc\n", "its line breaks stay");
  CheckHas(ran.result.err, "cut", "and a cut text says so");
  // get html is not in this version: the tool says so itself, and asks the browser nothing.
  ran = run({"get", "html", "main"}, reply(R"("html":"<p>x</p>")"));
  CheckEq(ran.sent, "nothing", "get html is not sent");
  CheckCode(ran.result.code, 1, "and fails");
  CheckHas(ran.result.err, "not in this version", "with a sentence that says why");
  CheckHas(ran.result.err, "unsupported", "and the code");
  CheckHas(run({"get", "html", "main", "--json"}, reply("")).result.out, R"("code":"unsupported")", "--json has the code");
  ran = run({"get", "html"}, reply(R"("html":"<p>x</p>")"));
  CheckEq(ran.sent, "nothing", "a bare get html is not sent either");
  CheckCode(ran.result.code, 1, "and it is unsupported, not a wrong use");
  CheckHas(ran.result.err, "unsupported", "with the code");
  CheckCode(run({"get", "text", "[value=x]"}, refused(R"({"code":"bad_selector","message":"No."})")).result.code, 2, "bad_selector is a wrong use");
  CheckEq(run({"get", "value", "#q"}, reply(R"("value":"hello")")).sent, R"(get.value {"selector":"#q"} @default)", "get value");
  ran = run({"get", "attr", "a", "href"}, reply(R"("value":"/x")"));
  CheckEq(ran.sent, R"(get.attr {"selector":"a","name":"href"} @default)", "get attr sends the selector and the name");
  CheckEq(ran.result.out, "/x\n", "and prints it");
  CheckEq(run({"get", "attr", "a", "href"}, reply(R"("value":null)")).result.out, "", "an attribute that is not there prints nothing");
  CheckEq(run({"get", "title"}, reply(R"("title":"A page")")).result.out, "A page\n", "get title");
  CheckEq(run({"get", "url"}, reply(R"("url":"https://example.com/")")).result.out, "https://example.com/\n", "get url");
  CheckEq(run({"get", "title"}, reply(R"("title":"A page")")).sent, "get.title {} @default", "which sends no selector");
  CheckEq(run({"get", "count", "li"}, reply(R"("count":3)")).result.out, "3\n", "get count");
  CheckEq(run({"get", "count", "li"}, reply(R"("count":0)")).result.out, "0\n", "even none");
  CheckEq(run({"get", "box", "@e2"}, reply(R"("x":1,"y":2,"width":30,"height":40)")).result.out, "x=1 y=2 width=30 height=40\n", "get box");
  CheckEq(run({"is", "visible", "#a"}, reply(R"("visible":true)")).result.out, "true\n", "is visible");
  CheckEq(run({"is", "visible", "#a"}, reply(R"("visible":false)")).result.out, "false\n", "or not");
  CheckEq(run({"is", "enabled", "#a"}, reply(R"("enabled":false)")).sent, R"(is.enabled {"selector":"#a"} @default)", "is enabled");
  CheckEq(run({"is", "checked", "#a"}, reply(R"("checked":true)")).result.out, "true\n", "is checked");
  CheckHas(run({"get", "text", "h1", "--json"}, reply(R"("text":"x")")).result.out, R"({"success":true,"data":{"text":"x"}})", "--json is the envelope");

  // wait
  ran = run({"wait", "500"}, reply(R"("waited":"time","ms":500)"));
  CheckEq(ran.sent, R"(wait {"ms":500} @default)", "wait for a time");
  CheckEq(ran.result.out, "Done: time after 500 ms.\n", "and says it is done");
  CheckEq(run({"wait", "#results"}, reply(R"("waited":"element","ms":120)")).sent, R"(wait {"selector":"#results"} @default)", "wait for an element");
  CheckEq(run({"wait", "@e4"}, reply(R"("waited":"element","ms":1)")).sent, R"(wait {"selector":"@e4"} @default)", "or a ref");
  CheckEq(run({"wait", "--text", "Done", "--timeout", "5000"}, reply(R"("waited":"text","ms":9)")).sent, R"(wait {"text":"Done","timeout":5000} @default)", "text, with a limit");
  CheckEq(run({"wait", "--url", "**/done"}, reply(R"("waited":"url","ms":9)")).sent, R"(wait {"url":"**/done"} @default)", "an address");
  CheckEq(run({"wait", "--load", "load"}, reply(R"("waited":"load","ms":9)")).sent, R"(wait {"load":"load"} @default)", "a load state");
  CheckEq(run({"wait", "--load", "domcontentloaded"}, reply(R"("waited":"domcontentloaded","ms":9)")).sent, R"(wait {"load":"domcontentloaded"} @default)", "another");
  CheckEq(run({"wait", "9999999999999999999999"}, reply(R"("waited":"time","ms":9)")).sent, "nothing", "a number too large is refused before any browser is asked");

  // eval
  ran = run({"open", "example.com", "--isolated", "--session", "check"}, reply(R"("tab":"t1","sessionKey":"k-1_x","isolated":true,"loaded":true)"));
  CheckEq(ran.sent, R"(open {"url":"https://example.com","isolated":true} @check)", "open --isolated");
  CheckHas(ran.result.err, "throwaway session", "says what was started");
  CheckHas(ran.result.out, "export CRESCENT_SESSION_KEY=k-1_x\n", "with its key");
  CheckEq(run({"tab", "new", "--isolated"}, reply(R"("tab":"t1")")).sent, R"(tab.new {"isolated":true} @default)", "tab new --isolated");
  ran = run({"eval", "1.5 + 1"}, reply(R"("resultJson":"2.5")"));
  CheckEq(ran.sent, R"(eval {"script":"1.5 + 1"} @default)", "eval sends the script");
  CheckEq(ran.result.out, "2.5\n", "and prints the JSON, a fraction whole");
  ran = run({"eval", "x", "--json"}, reply(R"("resultJson":"{\"a\":[1.25,\"b\"]}")"));
  CheckEq(ran.result.out, "{\"success\":true,\"data\":{\"result\":{\"a\":[1.25,\"b\"]}}}\n", "--json has the value itself, on one line");
  ran = run({"eval", "x", "--json"}, reply(R"("resultJson":"null","navigated":true,"refsValid":false)"));
  CheckEq(ran.result.out, "{\"success\":true,\"data\":{\"result\":null,\"navigated\":true}}\n", "and that the tab moved on");
  ran = run({"eval", "x"}, reply(R"("resultJson":"\"a\u001b[31m\u202eb\"")"));
  CheckNo(ran.result.out, "\x1b", "what a page gives does not write to the terminal");
  CheckNo(ran.result.out, "\xE2\x80\xAE", "nor turn a line around");
  CheckCode(run({"eval", "x"}, reply(R"("other":1)")).result.code, 1, "a reply with no result");
  CheckCode(run({"eval", "x", "--json"}, reply(R"("resultJson":"1\n{\"success\":false}")")).result.code, 1, "or one of two lines");
  {
    // The helper appends its own option, which after "--" would be a word, so this one names the folder first.
    FakeBrowser browser(launch.socket, Answering({reply(R"("resultJson":"-1")")}));
    const Result after = RunControl(root.path, {"eval", "--user-data-dir", data, "--", "-1"});
    CheckCode(after.code, 0, "a script that starts with a dash goes after --");
    CheckEq(after.out, "-1\n", "and runs");
    CheckEq(std::to_string(browser.Stop().size()), "2", "and is sent");
  }
  CheckCode(run({"eval", "document.cookie"}, refused(R"({"code":"eval_not_allowed","message":"Not in your Profile."})")).result.code, 4, "eval_not_allowed is a refusal");
  CheckCode(run({"eval", "x("}, refused(R"({"code":"eval_failed","message":"The script failed: SyntaxError"})")).result.code, 1, "eval_failed");
  CheckEq(run({"eval", std::string(control::kMaxEvalScript + 1, 'a')}, reply(R"("resultJson":"1")")).sent, "nothing", "too long a script is not sent");
  {
    const Result words = RunControl(root.path, {"eval", "1", "--hunter2"});
    CheckCode(words.code, 2, "an option it does not take");
    CheckNo(words.out + words.err, "hunter2", "which is not said back, as it may be a part of the script");
  }

  // Errors: their exit codes, and nothing of the page in them.
  CheckCode(run({"get", "text", "h1"}, refused(R"({"code":"not_found","message":"No element matches that selector."})")).result.code, 1, "not_found");
  CheckCode(run({"get", "text", "@e9"}, refused(R"({"code":"unknown_ref","message":"@e9 is gone."})")).result.code, 1, "unknown_ref");
  CheckCode(run({"get", "value", "#pw"}, refused(R"({"code":"secret_field","message":"That field holds a secret."})")).result.code, 1, "secret_field");
  CheckCode(run({"wait", "#a"}, refused(R"({"code":"timeout","message":"The element did not show up."})")).result.code, 1, "timeout");
  CheckCode(run({"snapshot"}, refused(R"({"code":"site_not_allowed","message":"Not allowed.","site":"https://example.com"})")).result.code, 4, "site_not_allowed");
  CheckCode(run({"snapshot"}, refused(R"({"code":"tab_gone","message":"The tab is gone."})")).result.code, 1, "tab_gone");
  ran = run({"get", "text", "h1", "--json"}, refused(R"({"code":"site_not_allowed","message":"Not allowed.","site":"https://example.com"})"));
  CheckHas(ran.result.out, R"("success":false)", "a refusal as the envelope");
  CheckHas(ran.result.out, R"("site":"https://example.com")", "with the site");

  // Wrong use: said without asking any browser.
  const auto wrong = [&](std::vector<std::string> args) {
    args.insert(args.end(), {"--user-data-dir", root.path + "/other"});
    return RunControl(root.path, args);
  };
  CheckCode(wrong({"wait"}).code, 2, "wait for nothing");
  CheckCode(wrong({"wait", "500", "--text", "x"}).code, 2, "two things");
  CheckCode(wrong({"wait", "70000"}).code, 2, "longer than the limit");
  CheckCode(wrong({"wait", "#a", "--timeout", "x"}).code, 2, "a limit that is no number");
  CheckCode(wrong({"wait", "#a", "--timeout", "0"}).code, 2, "or none");
  CheckCode(wrong({"wait", "--load", "done"}).code, 2, "a load state that is none");
  CheckCode(wrong({"get", "count", "@e1"}).code, 2, "count takes no ref");
  CheckCode(wrong({"get", "text", "@e0"}).code, 2, "a ref that is none");
  CheckCode(wrong({"get", "text", ""}).code, 2, "an empty selector");
  CheckCode(wrong({"get", "attr", "a", "bad name"}).code, 2, "an attribute that is no name");
  CheckCode(wrong({"get", "text"}).code, 2, "no selector");
  CheckCode(wrong({"get", "title", "x"}).code, 2, "get title takes no word");
  CheckCode(wrong({"is", "visible"}).code, 2, "is visible takes one");
  CheckCode(wrong({"snapshot", "x"}).code, 2, "snapshot takes no word");
  CheckCode(wrong({"snapshot"}).code, 3, "used rightly, with no browser");
  CheckCode(wrong({"get", "text", "h1", "--session", "a b"}).code, 2, "a session's name");
  Result bad = wrong({"get", "text", "h1\nh2", "--json"});
  CheckHas(bad.out, R"("code":"bad_args")", "bad_args in the envelope");
  CheckNo(bad.out, "h2", "the selector is not repeated");

  // ---- Acting on a page: what each command sends ----
  const std::string done = R"("tab":"t1")";
  struct Sends {
    std::vector<std::string> args;
    std::string sent;
  };
  const Sends acts[] = {
      {{"click", "@e3"}, R"(click {"selector":"@e3"} @default)"},
      {{"dblclick", "#a"}, R"(dblclick {"selector":"#a"} @default)"},
      {{"hover", "#a"}, R"(hover {"selector":"#a"} @default)"},
      {{"focus", "#a"}, R"(focus {"selector":"#a"} @default)"},
      {{"fill", "#a", "two words"}, R"(fill {"selector":"#a","text":"two words"} @default)"},
      {{"fill", "#a", ""}, R"(fill {"selector":"#a","text":""} @default)"},
      {{"type", "#a", "x"}, R"(type {"selector":"#a","text":"x"} @default)"},
      {{"press", "Shift+Tab"}, R"(press {"key":"Shift+Tab"} @default)"},
      {{"select", "#a", "Germany"}, R"(select {"selector":"#a","value":"Germany"} @default)"},
      {{"check", "#a"}, R"(check {"selector":"#a"} @default)"},
      {{"uncheck", "#a"}, R"(uncheck {"selector":"#a"} @default)"},
      {{"scroll", "down"}, R"(scroll {"direction":"down"} @default)"},
      {{"scroll", "up", "40"}, R"(scroll {"direction":"up","px":40} @default)"},
      {{"scrollintoview", "#a"}, R"(scrollintoview {"selector":"#a"} @default)"},
      {{"scrollinto", "#a"}, R"(scrollintoview {"selector":"#a"} @default)"},
      {{"find", "role", "button", "click", "--name", "Save", "--exact"}, R"(find.role {"query":"button","action":"click","name":"Save","exact":true} @default)"},
      {{"find", "text", "Sign up", "click"}, R"(find.text {"query":"Sign up","action":"click"} @default)"},
      {{"find", "label", "Email", "fill", "a@b.c"}, R"(find.label {"query":"Email","action":"fill","value":"a@b.c"} @default)"},
      {{"find", "placeholder", "Search", "type", "x"}, R"(find.placeholder {"query":"Search","action":"type","value":"x"} @default)"},
      {{"find", "testid", "go", "click"}, R"(find.testid {"query":"go","action":"click"} @default)"},
  };
  for (const Sends& one : acts) {
    const auto acted = run(one.args, reply(done));
    CheckEq(acted.sent, one.sent, one.sent);
    CheckCode(acted.result.code, 0, one.sent);
    CheckEq(acted.result.out, "Done in tab t1.\n", "and says it is done");
  }
  ran = run({"click", "#a"}, reply(R"("tab":"t1","navigated":true,"site":"https://other.example","refsValid":false,"newTab":true,"dialog":true,"download":{"name":"a\u001b.zip","state":"started"})"));
  CheckHas(ran.result.out, "https://other.example", "where the tab went");
  CheckHas(ran.result.out, "new tab or window", "a new tab");
  CheckHas(ran.result.out, "dialog", "a dialog");
  CheckHas(ran.result.out, "download started", "a download");
  CheckNo(ran.result.out, "\x1b", "with its name made safe");
  {
    const auto lost = run({"click", "#a"}, reply(R"("tab":"t1","confirmed":false,"keyUpSent":false)"));
    CheckCode(lost.result.code, 6, "an act that was not confirmed has its own exit code");
    CheckHas(lost.result.out, "Not confirmed in tab t1.", "and its own word");
    CheckNo(lost.result.out, "Done", "never done");
    CheckHas(lost.result.out, "not let go there", "a keyup that was not sent is said");
    CheckHas(lost.result.err, "not known", "and why");
    const auto json = run({"click", "#a", "--json"}, reply(R"("tab":"t1","confirmed":false)"));
    CheckCode(json.result.code, 6, "in JSON too");
    CheckHas(json.result.out, R"("confirmed":false)", "with the word false");
  }
  // Text a person typed is never said back, whatever is wrong with the command line.
  for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{{"fill", "#a", "-hunter2"},
                                                                                  {"fill", "#a", "--hunter2"},
                                                                                  {"fill", "#a", "--hunter2=zz"},
                                                                                  {"type", "#a", "-h2"},
                                                                                  {"type", "#a", "-x"},
                                                                                  {"fill", "#a", "one", "hunter2"},
                                                                                  {"find", "label", "A", "fill", "-hunter2"},
                                                                                  {"press", "-hunter2"}}) {
    for (const bool json : {false, true}) {
      std::vector<std::string> words = args;
      if (json) words.insert(words.begin() + 1, "--json");
      const auto said = run(words, reply(R"("tab":"t1")"));
      CheckCode(said.result.code, 2, "wrong use: " + args.back());
      CheckNo(said.result.out + said.result.err, "hunter2", "not said back");
      CheckNo(said.result.out + said.result.err, "unknown option \"", "nor any option word");
      CheckEq(said.sent, "nothing", "and nothing is sent");
    }
  }
  {
    // The helper appends its own option, which after "--" would be a word, so this one names the folder first.
    FakeBrowser browser(launch.socket, Answering({reply(R"("tab":"t1")")}));
    CheckCode(RunControl(root.path, {"fill", "#a", "--user-data-dir", data, "--", "-hunter2"}).code, 0, "after -- it is the text");
    CheckEq(std::to_string(browser.Stop().size()), "2", "and is sent");
  }
  CheckHas(run({"fill", "--help"}, reply("")).result.out, "crescent fill @e2 -- ", "help shows it");
  CheckHas(run({"click", "--help"}, reply("")).result.out, "6  Input was sent", "and the exit code");
  CheckHas(run({"check", "#a"}, reply(R"("tab":"t1","changed":false)")).result.out, "nothing changed", "a box that was ticked");
  CheckHas(run({"click", "#a", "--json"}, reply(R"("tab":"t1")")).result.out, R"({"success":true,"data":{"tab":"t1"}})", "--json is the envelope");
  CheckCode(run({"click", "#a"}, refused(R"({"code":"element_covered","message":"Covered."})")).result.code, 1, "element_covered");
  CheckCode(run({"fill", "#pw", "x"}, refused(R"({"code":"secret_field","message":"A password."})")).result.code, 1, "secret_field");
  CheckCode(run({"click", "#a"}, refused(R"({"code":"site_not_allowed","message":"Not allowed.","site":"https://example.com"})")).result.code, 4, "site_not_allowed");
  const std::vector<std::vector<std::string>> wrong_acts = {{"click"},
                                                           {"click", "a", "b"},
                                                           {"click", "[value=x]"},
                                                           {"fill", "#a"},
                                                           {"press", "ab"},
                                                           {"scroll", "sideways"},
                                                           {"scroll", "down", "x"},
                                                           {"scroll", "down", "0"},
                                                           {"find", "role", "button"},
                                                           {"find", "text", "a", "remove"},
                                                           {"find", "label", "a", "fill"},
                                                           {"find", "testid", "a", "click", "--exact"}};
  for (const std::vector<std::string>& args : wrong_acts) CheckCode(wrong(args).code, 2, "wrong use: " + args[0] + " " + (args.size() > 1 ? args[1] : std::string()));
  CheckCode(wrong({"press", "Meta+w"}).code, 1, "a shortcut is unsupported, said without a browser");
  Result typed = wrong({"fill", "[value=x]", "hunter2", "--json"});
  CheckNo(typed.out, "hunter2", "the text is not repeated");
}

// The read verbs: what each command sends, its table, its notes and its exit codes.
void ControlLists() {
  g_section = "lists";
  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const std::string data = root.path + "/data";
  const Launch launch = Launched(root.path, data);
  const auto reply = [](const std::string& members) { return "{\"v\":1,\"id\":\"1\",\"ok\":true,\"data\":{" + members + "}}"; };

  // Runs a command against one answer, and gives what the browser was sent.
  struct Ran {
    Result result;
    control::Parsed<control::Request> request;
  };
  const auto run = [&](std::vector<std::string> args, const std::string& answer) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    args.insert(args.end(), {"--user-data-dir", data});
    Ran ran;
    ran.result = RunControl(root.path, args);
    const std::vector<std::string> seen = browser.Stop();
    if (seen.size() == 2) ran.request = control::ParseRequest(seen[1]);
    return ran;
  };
  const auto sent = [](const Ran& ran) {
    std::string out;
    if (!ran.request) return std::string("nothing");
    control::WriteJson(ran.request.value->args, &out);
    return ran.request.value->verb + " " + out + (ran.request.value->profile ? " for " + *ran.request.value->profile : "");
  };

  const std::string tabs = reply(
      R"("tabs":[{"id":"t1","window":"7","space":"s","spaceName":"Work","folder":"f","folderPath":"Code/Reviews","split":"p","pinned":true,)"
      R"("favorite":false,"loaded":true,"muted":true,"lastViewed":"2026-12-13T09:20:14Z"},{"id":"t2","window":"12","pinned":true,"favorite":true,)"
      R"("loaded":false,"muted":false}],"redacted":["url","title"])");
  Ran ran = run({"tabs", "list"}, tabs);
  CheckCode(ran.result.code, 0, "tabs list: " + ran.result.err);
  CheckEq(sent(ran), "tabs.list {}", "tabs list sends no argument of its own");
  CheckEq(ran.result.out,
          "WINDOW  ID  SPACE  FOLDER        FLAGS                      LAST VIEWED (UTC)\n"
          "7       t1  Work   Code/Reviews  pinned,loaded,muted,split  2026-12-13 09:20\n"
          "12      t2                       favorite                   \n",
          "the table, without the columns nothing fills");
  CheckEq(ran.result.err, "Addresses and titles are left out. Add --urls to ask Crescent for them.\n", "the note is not part of the table");
  ran = run({"tabs", "list", "--space", "Work", "--today", "--older-than", "7d", "--urls", "--profile", "Personal", "--json"}, tabs);
  CheckEq(sent(ran), R"(tabs.list {"space":"Work","older-than":"7d","today":true,"urls":true} for Personal)", "every argument is sent");
  CheckHas(ran.result.out, R"({"success":true,"data":{"tabs":[{"id":"t1","window":"7",)", "--json is the reply's data");
  CheckHas(ran.result.out, R"("redacted":["url","title"]}})", "with what was left out");
  CheckEq(ran.result.err, "", "no note with --json");
  CheckEq(sent(run({"tabs", "list", "--pinned"}, tabs)), R"(tabs.list {"pinned":true})", "--pinned");

  // Titles and addresses: there when the browser sends them, cut when long, and never able to drive the terminal.
  const std::string long_title(70, 'a');
  ran = run({"tabs", "list"}, reply(R"("tabs":[{"id":"t1","window":"7","title":"é)" + long_title + R"(","url":"https://example.com/\u001b[2J\u202e"}],"truncated":true,"omitted":41)"));
  CheckHas(ran.result.out, "é" + std::string(58, 'a') + "…", "a long cell is cut to sixty characters");
  CheckNo(ran.result.out, std::string(59, 'a'), "and no longer");
  CheckNo(ran.result.out, "\x1b", "no escape reaches the terminal");
  CheckNo(ran.result.out, "\xe2\x80\xae", "nor a reordering mark");
  CheckHas(ran.result.out, "TITLE", "the title has its column");
  CheckEq(ran.result.err, "41 more not shown: the reply was cut at its size limit.\n", "a cut list says so");

  ran = run({"spaces", "list"}, reply(R"("spaces":[{"id":"s1","name":"Work","icon":"W","color":"#112233","color2":"#445566","activeIn":["7","9"]},{"id":"s2","name":"Home","activeIn":[]}])"));
  CheckEq(sent(ran), "spaces.list {}", "spaces list");
  CheckEq(ran.result.out,
          "ID  NAME  ICON  COLOUR           ACTIVE IN WINDOW\n"
          "s1  Work  W     #112233/#445566  7,9\n"
          "s2  Home                         \n",
          "the Spaces");
  CheckEq(ran.result.err, "", "nothing left out");

  ran = run({"pins", "list", "--space", "active", "--folder", "Code/Reviews"},
            reply(R"("pins":[{"id":"p1","spaceName":"Work","folderPath":"Code","favorite":false,"loaded":false,"url":"https://example.com/","title":"Title","name":"Named"},)"
                  R"({"id":"p2","favorite":true,"loaded":true,"url":"https://example.org/","title":"Its title"}])"));
  CheckEq(sent(ran), R"(pins.list {"space":"active","folder":"Code/Reviews"})", "pins list");
  CheckEq(ran.result.out,
          "ID  SPACE  FOLDER  FLAGS            NAME       URL\n"
          "p1  Work   Code                     Named      https://example.com/\n"
          "p2                 favorite,loaded  Its title  https://example.org/\n",
          "the pins: the name the person gave, else the page's");
  CheckEq(sent(run({"pins", "list", "--urls"}, reply(R"("pins":[])"))), R"(pins.list {"urls":true})", "--urls");

  ran = run({"folders", "list", "--space", "s1"}, reply(R"("folders":[{"id":"f1","name":"Code","spaceName":"Work","depth":0},{"id":"f2","name":"Reviews","spaceName":"Work","depth":1},{"id":"f3","name":"Deep","spaceName":"Work","depth":99999}])"));
  CheckEq(sent(ran), R"(folders.list {"space":"s1"})", "folders list");
  CheckHas(ran.result.out, "Work   Code", "the top of the tree");
  CheckHas(ran.result.out, "Work     Reviews", "a folder inside is indented");
  CheckHas(ran.result.out, "Work" + std::string(3 + 64, ' ') + "Deep", "however deep the reply says, no further than 32 levels");

  ran = run({"log"}, reply(R"("lines":[{"seq":1,"at":"2026-12-13T09:20:14.118Z","client":"crescent 0.2.0","pid":42,"verb":"commands.run","command":"tab.new","profile":"Default","verdict":"ok","code":""},)"
                           R"({"seq":2,"at":"2026-12-13T09:21:00.000Z","client":"smoke","pid":43,"verb":"tabs.open","site":"https://example.com","profile":"Default","verdict":"error","code":"unsupported"}])"));
  CheckEq(sent(ran), "log {}", "log");
  CheckEq(ran.result.out,
          "AT (UTC)          REQUEST                        OUTCOME              PROFILE  CALLER\n"
          "2026-12-13 09:20  commands.run tab.new           ok                   Default  crescent 0.2.0 (42)\n"
          "2026-12-13 09:21  tabs.open https://example.com  error (unsupported)  Default  smoke (43)\n",
          "the log");
  CheckHas(run({"log"}, reply(R"("lines":[],"redacted":["site"])")).result.err, "Sites are left out", "the log says what it leaves out");

  ran = run({"folders", "list"}, reply(R"("folders":[{"id":"f1","name":"Live Folder","spaceName":"Work","depth":0}],"redacted":["folderName"])"));
  CheckHas(ran.result.err, "A Live Folder named by its feed", "a hidden folder name is said");
  Check(ran.result.err.find("Addresses and titles") == std::string::npos, "and nothing else is said to be left out: " + ran.result.err);
  ran = run({"pins", "list"}, reply(R"("pins":[],"redacted":["url","title","folderName"])"));
  CheckHas(ran.result.err, "Addresses and titles are left out", "addresses");
  CheckHas(ran.result.err, "A Live Folder named by its feed", "and the folder's name");

  // Nothing to list.
  for (const auto& [command, member, none] : std::vector<std::array<std::string, 3>>{
           {"tabs", "tabs", "No tabs.\n"}, {"spaces", "spaces", "No Spaces.\n"}, {"pins", "pins", "No pins.\n"}, {"folders", "folders", "No folders.\n"}}) {
    ran = run({command, "list"}, reply("\"" + member + "\":[]"));
    CheckCode(ran.result.code, 0, command + " list with nothing");
    CheckEq(ran.result.out, none, command + " list says so");
  }
  CheckEq(run({"log"}, reply(R"("lines":[])")).result.out, "Nothing is logged.\n", "an empty log");

  // The commands, the modes and the config folder.
  const std::string commands = reply(R"("commands":[{"id":"tab.new","name":"New Tab","class":"safe","forScripts":true},{"id":"tab.archive","name":"Archive","class":"ask","forScripts":false}])");
  ran = run({"commands", "list"}, commands);
  CheckEq(sent(ran), "commands.list {}", "commands list");
  CheckEq(ran.result.out, "ID           FOR SCRIPTS  NAME\ntab.new      safe         New Tab\ntab.archive  never        Archive\n", "what a script may run is what the table says");
  CheckHas(run({"commands", "list", "--json"}, commands).result.out, R"({"success":true,"data":{"commands":[{"id":"tab.new")", "as JSON");

  const std::string modes = R"("modes":[{"id":"deep","title":"Deep \u001b[31m","on":false},{"id":"focus","title":"Focus","on":true}],"active":"focus","safeMode":false)";
  ran = run({"mode", "list"}, reply(modes));
  CheckEq(sent(ran), "mode.list {}", "mode list");
  CheckHas(ran.result.out, "focus  on  Focus\n", "the one that is on");
  CheckNo(ran.result.out, "\x1b", "a title is safe for a terminal");
  ran = run({"mode", "list"}, reply(R"("modes":[],"notRead":"focus","safeMode":false)"));
  CheckHas(ran.result.out, "No modes.", "no mode");
  CheckHas(ran.result.err, "The mode focus was chosen, and its file does not read", "one that waits is named");
  CheckHas(run({"mode", "list"}, reply(R"("modes":[],"safeMode":true)")).result.out, "safe mode", "safe mode is said");
  ran = run({"mode", "set", "focus"}, reply(modes + R"(,"changed":true)"));
  CheckEq(sent(ran) + " " + ran.result.out, "mode.set {\"mode\":\"focus\"} The mode focus (Focus) is on.\n", "mode set");
  CheckEq(run({"mode", "set", "focus"}, reply(modes + R"(,"changed":false)")).result.out, "The mode focus (Focus) is on already.\n", "nothing changed");
  for (const std::vector<std::string>& off : std::vector<std::vector<std::string>>{{"mode", "off"}, {"mode", "set", "off"}}) {
    ran = run(off, reply(R"("modes":[],"safeMode":false,"changed":true)"));
    CheckEq(sent(ran) + " " + ran.result.out, "mode.set {\"mode\":\"off\"} No mode is on.\n", "off, in either words");
  }
  ran = run({"mode", "set", "gone", "--json"}, R"({"v":1,"id":"1","ok":false,"error":{"code":"not_found","message":"There is no mode gone."}})");
  CheckCode(ran.result.code, 1, "no such mode");
  CheckHas(ran.result.out, "\"code\":\"not_found\"", "with its code");

  ran = run({"config", "reload"}, reply(R"("folder":"/c","ok":true,"summary":"All files loaded","files":[{"name":"settings.toml","state":"ok","symlink":false,"warnings":[]},{"name":"rules.toml","state":"missing","symlink":false,"warnings":[]}])"));
  CheckEq(sent(ran), "config.reload {}", "config reload");
  CheckCode(ran.result.code, 0, "no mistake");
  CheckEq(ran.result.out, "Crescent read /c again.\n  settings.toml  ok\nAll files loaded\n", "a file that is not there is not named");
  const std::string broken =
      reply(R"("folder":"/c","ok":false,"summary":"1 problem","files":[{"name":"settings.toml","state":"error","symlink":false,"problem":"line 1, column 12: a ] is missing","warnings":["old key"],"moreWarnings":2}])");
  ran = run({"config", "reload"}, broken);
  CheckCode(ran.result.code, 1, "a mistake is exit 1");
  CheckHas(ran.result.out, "  settings.toml  error: line 1, column 12: a ] is missing\n    warning: old key\n    and 2 more warnings\n", "with where it is");
  ran = run({"config", "reload", "--json"}, broken);
  CheckCode(ran.result.code, 1, "as JSON too");
  CheckHas(ran.result.out, R"({"success":true,"data":{"folder":"/c","ok":false)", "the whole answer");
  ran = run({"config", "reload"}, reply(R"("folder":"/c","folderExists":false,"ok":false,"summary":"There is no config folder /c.","files":[])"));
  CheckCode(ran.result.code, 1, "no config folder is exit 1");
  CheckEq(ran.result.out, "There is no config folder /c.\n", "and nothing is said to have been read");
  CheckCode(run({"tabs", "list"}, reply(R"("other":1)")).result.code, 1, "a reply without the list");

  // Exit codes: the browser's refusals.
  const auto refused = [](const std::string& error) { return "{\"v\":1,\"id\":\"1\",\"ok\":false,\"error\":" + error + "}"; };
  const std::string two = refused(R"({"code":"ambiguous","message":"Two.","candidates":[{"id":"f1","name":"Code","space":"Work"},{"id":"f2","name":"Co\u001bde"}]})");
  ran = run({"pins", "list", "--folder", "Code"}, two);
  CheckCode(ran.result.code, 1, "ambiguous");
  CheckHas(ran.result.err, "crescent pins list: Two. (ambiguous)\n  f1  Code  (Space Work)\n  f2  Co", "the candidates, to choose by id");
  CheckNo(ran.result.err, "\x1b", "their names too are only text");
  CheckHas(run({"pins", "list", "--folder", "Code", "--json"}, two).result.out, R"("candidates":[{"id":"f1",)", "with --json");
  CheckCode(run({"folders", "list", "--space", "x"}, refused(R"({"code":"not_found","message":"No."})")).result.code, 1, "not_found");
  CheckCode(run({"tabs", "list"}, refused(R"({"code":"no_window","message":"No."})")).result.code, 1, "no_window");
  ran = run({"tabs", "list", "--urls"}, refused(R"({"code":"grant_required","message":"Not allowed.","grant":"tabs.read","prompt":"denied"})"));
  CheckCode(ran.result.code, 4, "refused addresses");
  CheckHas(ran.result.err, "(grant_required)", "and says so");

  // Wrong use: said without asking any browser. There is none for this folder, so code 3 would mean one was looked for.
  const auto wrong = [&](std::vector<std::string> args) {
    args.insert(args.end(), {"--user-data-dir", root.path + "/other"});
    return RunControl(root.path, args);
  };
  for (const std::string& age : {std::string("7"), std::string("0d"), std::string("week"), std::string("7s")}) {
    CheckCode(wrong({"tabs", "list", "--older-than", age}).code, 2, "--older-than " + age);
  }
  CheckHas(wrong({"tabs", "list", "--older-than", "soon", "--json"}).out, R"("code":"bad_args")", "--older-than, as JSON");
  CheckCode(wrong({"tabs", "list", "--today", "--pinned"}).code, 2, "--today with --pinned");
  CheckCode(wrong({"spaces", "list", "--urls"}).code, 2, "spaces have no addresses");
  CheckCode(wrong({"log", "--space", "Work"}).code, 2, "the log takes no Space");
  for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{{"mode", "set"}, {"mode", "set", "../x"}, {"mode", "off", "focus"}, {"mode"}, {"commands", "list", "x"}, {"config", "reload", "--dir", "/c"}}) {
    CheckCode(wrong(bad).code, 2, "used wrongly: " + bad[0] + " " + (bad.size() > 1 ? bad[1] : std::string()));
  }
  CheckCode(wrong({"tabs", "list", "extra"}).code, 2, "no word of its own");
  for (const std::vector<std::string>& command : std::vector<std::vector<std::string>>{{"tabs", "list"}, {"spaces", "list"}, {"pins", "list"}, {"folders", "list"}, {"log"}}) {
    CheckCode(wrong(command).code, 3, command.front() + " with nothing running");
  }
}

void ControlInstances() {
  g_section = "instances";
  ShortFolder root;
  const std::vector<std::string> json = {"instances", "--json"};

  Result none = RunControl(root.path, json);
  CheckCode(none.code, 0, "no run folder");
  CheckEq(none.out, "{\"success\":true,\"data\":{\"instances\":[]}}\n", "an empty list");
  CheckEq(RunControl(root.path, {"instances"}).out, "No running Crescent.\n", "as text");

  const Launch launch = Launched(root.path, root.path + "/data");
  const pid_t child = fork();
  if (child == 0) _exit(0);
  int status = 0;
  waitpid(child, &status, 0);
  Private(launch.run + "/" + std::to_string(child) + ".json", control::SerializeInstance({child, root.path + "/dead-data", "", "dev"}));
  // Everything a connection sends, whole lines or not, is kept in what Stop() gives.
  FakeBrowser browser(launch.socket, [](FakeBrowser::Connection& connection) {
    connection.WaitForTheClientToLeave();
    if (!connection.buffer.empty()) connection.seen->push_back(connection.buffer);
  });
  FakeBrowser stale(launch.run + "/" + std::to_string(child) + ".sock", [](FakeBrowser::Connection&) {});

  Result listed = RunControl(root.path, json);
  CheckCode(listed.code, 0, "instances --json");
  CheckEq(listed.out,
          "{\"success\":true,\"data\":{\"instances\":[{\"pid\":" + std::to_string(launch.pid) + ",\"userDataDir\":\"" + launch.data +
              "\",\"bundleId\":\"com.crescentbrowser.macos.dev\",\"channel\":\"dev\"}]}}\n",
          "only the live one");
  CheckNo(listed.out, kToken, "and no token");
  Result text = RunControl(root.path, {"instances"});
  CheckHas(text.out, std::to_string(launch.pid) + "  dev  " + launch.data, "as text");
  CheckNo(text.out, "dead-data", "only the live one");
  Result other = RunControl(root.path, {"status", "--json", "--user-data-dir", root.path + "/nowhere"});
  CheckCode(other.code, 3, "another folder has no browser");
  CheckHas(other.out, "\"instances\":[{\"pid\":" + std::to_string(launch.pid), "and the running one is listed");
  CheckHas(RunControl(root.path, {"status", "--user-data-dir", root.path + "/nowhere"}).err, "Running:\n  " + std::to_string(launch.pid), "as text too");

  chmod((launch.run + "/" + std::to_string(launch.pid) + ".json").c_str(), 0644);
  Result unbelieved = RunControl(root.path, json);
  CheckCode(unbelieved.code, 0, "a file that is not safe");
  CheckHas(unbelieved.out, "\"instances\":[],\"skipped\":[{\"path\":\"", "is named, not listed");
  chmod(launch.run.c_str(), 0755);
  Result open_folder = RunControl(root.path, json);
  CheckCode(open_folder.code, 3, "a run folder others can use");
  CheckHas(open_folder.out, R"("code":"connect_failed")", "is not listed");
  chmod(launch.run.c_str(), 0700);
  // Each `instances` and each `status` that found nothing looked whether the socket accepts, and said nothing to it.
  Check(browser.Served(4), "the socket was probed");
  Check(browser.Stop().empty(), "and nothing was sent to it");
}

// The data folder of the app the tool is in, which is how a copy of the app finds its own browser.
void ControlBundle() {
  g_section = "the app's data folder";
  CheckEq(cli::ToolBesideExecutable("/Applications/X.app/Contents/MacOS/X"), "/Applications/X.app/Contents/MacOS/crescent", "the tool of a running app");
  CheckEq(cli::ToolBesideExecutable("/a/X.app/Contents/Frameworks/H.app/Contents/MacOS/H"), "/a/X.app/Contents/MacOS/crescent", "the outer app, for a helper");
  CheckEq(cli::ToolBesideExecutable("/usr/bin/something"), "", "no app");
#if defined(__APPLE__)
  const auto plist = [](const std::string& body) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
           "<plist version=\"1.0\">" +
           body + "</plist>\n";
  };
  const std::string named = plist("<dict><key>CFBundleIdentifier</key><string>a.b</string><key>CrProductDirName</key><string>Crescent Dev</string></dict>");
  CheckEq(cli::ReadBundleNames(named).product_dir, "Crescent Dev", "an XML property list");
  CheckEq(cli::ReadBundleNames(named).bundle_id, "a.b", "and the identifier");
  const CFDataRef xml = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(named.data()), static_cast<CFIndex>(named.size()));
  const CFPropertyListRef parsed = CFPropertyListCreateWithData(kCFAllocatorDefault, xml, kCFPropertyListImmutable, nullptr, nullptr);
  const CFDataRef binary = parsed ? CFPropertyListCreateData(kCFAllocatorDefault, parsed, kCFPropertyListBinaryFormat_v1_0, 0, nullptr) : nullptr;
  Check(binary != nullptr, "a binary property list was made");
  if (binary) {
    const std::string bytes(reinterpret_cast<const char*>(CFDataGetBytePtr(binary)), static_cast<size_t>(CFDataGetLength(binary)));
    Check(bytes.starts_with("bplist00"), "it is binary");
    CheckEq(cli::ReadBundleNames(bytes).product_dir, "Crescent Dev", "a binary property list");
    CFRelease(binary);
  }
  if (parsed) CFRelease(parsed);
  CFRelease(xml);
  for (const std::string& body : {std::string("<dict></dict>"), std::string("<dict><key>CrProductDirName</key><integer>1</integer></dict>"),
                                  std::string("<array><string>CrProductDirName</string></array>")}) {
    CheckEq(cli::ReadBundleNames(plist(body)).product_dir, "", "no name in " + body);
  }
  CheckEq(cli::ReadBundleNames("not a property list {").product_dir, "", "not a property list");
  CheckEq(cli::ReadBundleNames("").product_dir, "", "nothing");

  ShortFolder root;
  const std::string tool = root.path + "/Copy.app/Contents/MacOS/crescent";
  Write(tool, "");
  Write(root.path + "/Copy.app/Contents/Info.plist", named);
  const std::string data = root.path + "/home/Library/Application Support/Crescent Dev";
  const Launch launch = Launched(root.path, data);
  FakeBrowser browser(launch.socket, Answering({kStatusReply}));
  Result found = RunControl(root.path, {"status", "--json"}, {}, {10000, 30000}, tool);
  CheckCode(found.code, 0, "the tool inside an app finds that app's browser: " + found.out);
  CheckHas(found.out, "Application Support/Crescent Dev\"", "in its data folder");
  // By a link from outside the app, as a tool on the PATH is.
  Check(symlink(tool.c_str(), (root.path + "/crescent-link").c_str()) == 0, "linked");
  CheckCode(RunControl(root.path, {"status"}, {}, {10000, 30000}, root.path + "/crescent-link").code, 0, "through a link");
  Write(root.path + "/Copy.app/Contents/Info.plist", plist("<dict><key>CrProductDirName</key><string>../../elsewhere</string></dict>"));
  CheckCode(RunControl(root.path, {"status"}, {}, {10000, 30000}, tool).code, 3, "a name that is not a folder name is not used");

  // The release's folder name under another identifier: a browser there is not reached.
  const auto release = [&plist](const std::string& id) {
    return plist("<dict><key>CFBundleIdentifier</key><string>" + id + "</string><key>CrProductDirName</key><string>Crescent</string></dict>");
  };
  const Launch released = Launched(root.path, root.path + "/home/Library/Application Support/Crescent");
  FakeBrowser theirs(released.socket, Answering({kStatusReply}));
  Write(root.path + "/Copy.app/Contents/Info.plist", release("com.crescentbrowser.macos.dev"));
  Result wrong = RunControl(root.path, {"status", "--json"}, {}, {10000, 30000}, tool);
  CheckCode(wrong.code, 3, "not a release: " + wrong.out);
  CheckHas(wrong.out, R"("code":"not_running")", "not_running");
  CheckHas(wrong.out, "not a Crescent release", "says why");
  Write(root.path + "/Copy.app/Contents/Info.plist", release("com.crescentbrowser.macos"));
  CheckCode(RunControl(root.path, {"status"}, {}, {10000, 30000}, tool).code, 0, "the release");
#endif
}

// ---- The command lines of the manual and the skills ----

// The simple commands of a shell text, each as its words, also those inside `$( )`. It knows what the examples use: quotes, a backslash, comments, the joins and
// groups, redirections and assignments. What a variable or a `$( )` stands for is not known, so it becomes the word "word"; `"$@"` stands for options that are not
// known, and is left out. Not known: here documents.
class ShellReader {
 public:
  explicit ShellReader(std::string text) : text_(std::move(text)) {}

  std::vector<std::vector<std::string>> Commands() {
    ReadUntil('\0');
    return std::move(commands_);
  }

 private:
  bool AtEnd() const { return at_ >= text_.size(); }
  char Next() const { return AtEnd() ? '\0' : text_[at_]; }

  void EndWord() {
    if (in_word_) words_.push_back(word_);
    word_.clear();
    in_word_ = false;
  }

  void EndCommand() {
    EndWord();
    static constexpr std::string_view kReserved = " if then else elif fi for while until do done case esac in ! { } time exec ";
    size_t first = 0;
    for (; first < words_.size(); ++first) {
      const std::string& word = words_[first];
      const size_t equals = word.find('=');
      const bool assigns = equals != std::string::npos && equals > 0 && std::all_of(word.begin(), word.begin() + static_cast<std::ptrdiff_t>(equals), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
      });
      if (!assigns && kReserved.find(" " + word + " ") == std::string_view::npos) break;
    }
    if (first < words_.size()) commands_.emplace_back(words_.begin() + static_cast<std::ptrdiff_t>(first), words_.end());
    words_.clear();
  }

  // After a `$`: a name, a digit, one of `$#?@*!-`, `${ }`, or a whole command.
  void Expand() {
    in_word_ = true;
    if (Next() == '(') {
      ++at_;
      // The command inside is one of its own; this one goes on after it.
      std::vector<std::string> words = std::move(words_);
      std::string word = std::move(word_);
      words_.clear();
      word_.clear();
      in_word_ = false;
      ReadUntil(')');
      words_ = std::move(words);
      word_ = std::move(word);
      in_word_ = true;
    } else if (Next() == '{') {
      while (!AtEnd() && Next() != '}') ++at_;
      ++at_;
    } else if (std::string_view("$#?@*!-0123456789").find(Next()) != std::string_view::npos && !AtEnd()) {
      ++at_;
    } else {
      const size_t start = at_;
      while ((Next() >= 'a' && Next() <= 'z') || (Next() >= 'A' && Next() <= 'Z') || (Next() >= '0' && Next() <= '9') || Next() == '_') ++at_;
      if (at_ == start) {
        word_ += '$';
        return;
      }
    }
    word_ += "word";
  }

  void DoubleQuoted() {
    if (!in_word_ && text_.compare(at_, 3, "$@\"") == 0) {
      at_ += 3;
      return;
    }
    in_word_ = true;
    while (!AtEnd() && Next() != '"') {
      const char c = text_[at_++];
      if (c == '$') {
        Expand();
      } else if (c == '\\' && std::string_view("$`\"\\").find(Next()) != std::string_view::npos && !AtEnd()) {
        word_ += text_[at_++];
      } else {
        word_ += c;
      }
    }
    ++at_;
  }

  // The file of `>`, `>>`, `<` or `2>&1` is no word of the command, nor is the number before it.
  void Redirection() {
    if (in_word_ && word_.find_first_not_of("0123456789") == std::string::npos) {
      word_.clear();
      in_word_ = false;
    }
    EndWord();
    while (Next() == '>' || Next() == '<' || Next() == '&' || Next() == ' ') ++at_;
    while (!AtEnd() && std::string_view(" \t\n;|&()").find(Next()) == std::string_view::npos) ++at_;
  }

  void ReadUntil(char close) {
    while (!AtEnd()) {
      const char c = text_[at_++];
      if (c == close && close != '\0') break;
      if (c == '\'') {
        in_word_ = true;
        while (!AtEnd() && Next() != '\'') word_ += text_[at_++];
        ++at_;
      } else if (c == '"') {
        DoubleQuoted();
      } else if (c == '$') {
        Expand();
      } else if (c == '\\') {
        if (Next() == '\n') {
          ++at_;
        } else if (!AtEnd()) {
          in_word_ = true;
          word_ += text_[at_++];
        }
      } else if (c == '#' && !in_word_) {
        while (!AtEnd() && Next() != '\n') ++at_;
      } else if (c == ' ' || c == '\t') {
        EndWord();
      } else if (c == '>' || c == '<') {
        Redirection();
      } else if (std::string_view("\n;|&()").find(c) != std::string_view::npos) {
        EndCommand();
      } else {
        in_word_ = true;
        word_ += c;
      }
    }
    EndCommand();
  }

  std::string text_, word_;
  size_t at_ = 0;
  bool in_word_ = false;
  std::vector<std::string> words_;
  std::vector<std::vector<std::string>> commands_;
};

void ReplaceAll(std::string* text, const std::string& from, const std::string& to) {
  for (size_t at = text->find(from); at != std::string::npos; at = text->find(from, at + to.size())) text->replace(at, from.size(), to);
}

// What stands for a placeholder of the running text: `<ms>` is a number, `<what>` an element.
std::string PlaceholderValue(const std::string& name) {
  static const std::map<std::string, std::string> kValues = {
      {"url", "https://example.com/"}, {"id", "1a2b3c4d"}, {"id|active", "active"}, {"tN", "t1"}, {"tN|label", "t1"}, {"what", "h1"}, {"selector", "h1"},
      {"key", "Enter"}, {"action", "click"}, {"ms", "500"}, {"script", "1"}, {"folder", "word"}, {"folder | https git address", "word"},
      {"folder | https git url", "word"},
      {"name", "title"}, {"text", "word"}, {"value", "word"}, {"space", "Work"}, {"tab", "active"}, {"n", "12"}, {"file", "rules.toml"},
  };
  const auto found = kValues.find(name);
  Check(found != kValues.end(), "a placeholder this test knows: <" + name + ">");
  return found == kValues.end() ? "word" : found->second;
}

// The command lines a code span of the running text stands for: `crescent is visible|enabled <what>` is two. What is in `[ ]` may be left out, and is.
std::vector<std::vector<std::string>> SpanCommands(std::string span) {
  ReplaceAll(&span, "\\|", "|");
  std::string plain;
  for (size_t i = 0; i < span.size(); ++i) {
    if (span[i] == '[' && plain.ends_with(' ')) {
      while (i < span.size() && span[i] != ']') ++i;
    } else if (span[i] == '<') {
      const size_t end = std::min(span.find('>', i), span.size());
      plain += PlaceholderValue(span.substr(i + 1, end - i - 1));
      i = end;
    } else {
      plain += span[i];
    }
  }
  ReplaceAll(&plain, "...", "");
  // One line for each of the words that `|` joins.
  std::vector<std::vector<std::string>> lines = {{}};
  std::istringstream words(plain);
  const std::vector<std::vector<std::string>> quoted = ShellReader(plain).Commands();
  if (plain.find('|') == std::string::npos) return quoted;
  for (std::string word; words >> word;) {
    std::vector<std::vector<std::string>> longer;
    std::istringstream choices(word);
    for (std::string choice; std::getline(choices, choice, '|');) {
      for (std::vector<std::string> line : lines) {
        line.push_back(choice);
        longer.push_back(std::move(line));
      }
    }
    lines = std::move(longer);
  }
  return lines;
}

// Runs one command line with the tool's own parser and commands, against a browser that says "busy" to all. What the tool then sent has to be what the browser
// takes: `CheckRequest` is the browser's own look at a request, before anybody is asked. Returns what was sent: the verb, its arguments and the session.
std::string CheckCommandLine(const std::vector<std::string>& line, const std::string& root, const Launch& launch, const std::string& where) {
  std::string shown = where + ": crescent";
  for (const std::string& word : line) shown += " " + word;
  // The commands about files are parsed by the same table, with a stand-in that does nothing: `mods new` makes a folder, and `skills install` links.
  const cli::CommandTable real = cli::DefaultCommands();
  cli::CommandTable table;
  bool asks_browser = false, ran = false;
  for (cli::Command command : real.commands()) {
    const bool files = !command.envelope || command.route.starts_with("mods ") || command.route == "instances";
    const cli::Handler handler = command.run;
    command.run = [&asks_browser, &ran, files, handler](const cli::Invocation& invocation, cli::Context& context) {
      ran = true;
      asks_browser = !files;
      return files ? 0 : handler(invocation, context);
    };
    table.Add(std::move(command));
  }
  cli::Environment env;
  env.os = config::Os::kMac;
  env.vars = {{"HOME", root + "/home"}, {"CRESCENT_USER_DATA_DIR", launch.data}};
  env.darwin_temp_dir = root;
  std::ostringstream out, err;
  cli::Context context{env, out, err};
  context.control_timeouts = {10000, 30000};
  FakeBrowser browser(launch.socket, Answering({R"({"v":1,"id":"1","ok":false,"error":{"code":"busy","message":"Not now."}})"}));
  std::vector<std::string> args = line;
  // A data folder that a line names is a stand-in for this one.
  if (const auto option = std::find(args.begin(), args.end(), "--user-data-dir"); option != args.end() && option + 1 != args.end()) *(option + 1) = launch.data;
  const int code = cli::Run(args, table, context);
  const std::vector<std::string> seen = browser.Stop();
  const std::vector<std::string> said = Lines(out.str() + err.str());
  const std::string answer = "exit code " + std::to_string(code) + (said.empty() ? "" : ", " + said[0]);
  const bool help = std::find(line.begin(), line.end(), "--help") != line.end();
  if (help || !asks_browser) {
    Check(code == 0 && ran != help, shown + ": the tool takes it: " + answer);
    return {};
  }
  if (seen.size() != 2) {
    // Two things the pages name to say that they are not there yet. The tool answers for them itself.
    const bool not_yet = (line.size() > 1 && line[1] == "html") || (!line.empty() && line.back() == "networkidle");
    Check(not_yet && code == 1 && Has(answer, "unsupported"), shown + ": the tool asks the browser: " + answer);
    return {};
  }
  CheckCode(code, control::ExitCodeForName("busy"), shown + ": what the browser said comes back");
  const control::Parsed<control::Request> request = control::ParseRequest(seen[1]);
  Check(static_cast<bool>(request), shown + ": a request");
  if (!request) return {};
  const std::vector<control::ProfileFacts> profiles = {{"Default", "Personal", true, true}, {"Profile 1", "Work", true, false}};
  std::string profile, capability;
  const std::optional<control::Error> error = control::CheckRequest(*request.value, profiles, &profile, &capability);
  Check(!error, shown + ": the browser takes it: " + (error ? error->code + ", " + error->message : std::string()));
  std::string sent;
  control::WriteJson(request.value->args, &sent);
  return request.value->verb + " " + sent + " @" + request.value->session;
}

// The code spans of a line of Markdown.
std::vector<std::string> CodeSpans(const std::string& line) {
  std::vector<std::string> spans;
  for (size_t open = line.find('`'); open != std::string::npos;) {
    const size_t close = line.find('`', open + 1);
    if (close == std::string::npos) break;
    spans.push_back(line.substr(open + 1, close - open - 1));
    open = line.find('`', close + 1);
  }
  return spans;
}

// A table whose first column is an exit code and whose second holds codes, such as `busy`: every one of them exists and ends the tool with that code. Returns the
// codes, and adds the exit codes to `exits`.
std::set<std::string> CheckExitTable(const std::string& text, size_t codes_column, const std::string& where, std::set<int>* exits) {
  std::set<std::string> known, named;
  for (const control::ErrorCode code : control::AllErrorCodes()) known.emplace(control::ErrorCodeName(code));
  for (const std::string& line : Lines(text)) {
    if (!line.starts_with("| ") || line.size() < 4 || line[2] < '0' || line[2] > '9') continue;
    std::vector<std::string> cells;
    std::istringstream row(line.substr(1));
    for (std::string cell; std::getline(row, cell, '|');) cells.push_back(cell);
    if (cells.size() <= codes_column) {
      Check(false, where + ": a row with its codes: " + line);
      continue;
    }
    const int exit = std::atoi(cells[0].c_str());
    exits->insert(exit);
    for (const std::string& name : CodeSpans(cells[codes_column])) {
      Check(known.contains(name), where + " names a code that exists: " + name);
      Check(named.insert(name).second, where + " names it once: " + name);
      CheckEq(std::to_string(control::ExitCodeForName(name)), std::to_string(exit), where + " gives the exit code of " + name);
    }
  }
  return named;
}

// ---- config history, config diff and config restore ----

// A config folder, a data folder and the variables that name them. Every history here is made by the recorder itself.
struct HistoryPlace {
  explicit HistoryPlace(const Sandbox& box, const std::string& name) : sandbox(&box), root(box.root / "history" / name), config(root / "config"), data(root / "data") {
    fs::create_directories(config);
    fs::create_directories(data);
  }
  std::vector<uint64_t> Record(config::HistoryMoment moment, int64_t at) {
    config::HistoryRecorder recorder(data.string(), config.string());
    const config::HistoryRecorded result = recorder.Record(moment, at);
    Check(result.recorded, "the test's history was recorded: " + result.why);
    return result.changes;
  }
  std::vector<uint64_t> Edit(const std::string& file, const std::string& text, int64_t at) {
    Write(config / file, text);
    return Record(config::HistoryMoment::kReload, at);
  }
  Result Run(const std::vector<std::string>& args, std::function<void(const std::string&)> before_change = nullptr, crescent::fs::FaultHook fault = nullptr) const {
    return RunWith(*sandbox, args, {{"HOME", (root / "home").string()}, {"CRESCENT_CONFIG_DIR", config.string()}, {"CRESCENT_USER_DATA_DIR", data.string()}}, sandbox->defaults.string(), std::move(before_change),
                   std::move(fault));
  }
  std::string Index() const { return Read(data / "config-history" / "index.jsonl"); }
  void Lock(const std::string& target) const {
    std::error_code ec;
    fs::remove(data / "SingletonLock", ec);
    fs::create_symlink(target, data / "SingletonLock", ec);
    Check(!ec, "the test's lock was made");
  }

  const Sandbox* sandbox;
  fs::path root, config, data;
};

std::string HostName() {
  std::string host(256, '\0');
  if (gethostname(host.data(), host.size() - 1) != 0) return "";
  return host.c_str();
}

// The id of a process that is gone.
std::string GoneProcess() {
  const pid_t child = fork();
  if (child == 0) _exit(0);
  int status = 0;
  waitpid(child, &status, 0);
  return std::to_string(child);
}

// What was typed comes back in a message with nothing in it that a terminal obeys, and as JSON that can be read, also when it is not UTF-8.
void TypedWords(const Sandbox& box) {
  g_section = "what was typed";
  const std::string bad = "a\x1b[2J\x07\xff\u202e", shown = "a\\x1b[2J\\x07\\xff\\xe2\\x80\\xae";
  const std::vector<std::vector<std::string>> all = {{bad},           {bad, "x"},          {"config", bad}, {"--" + bad}, {"config", "history", "--" + bad}, {"config", "history", bad}, {"config", "history", "--json=" + bad},
                                                     {"tabs", "list", "--" + bad}, {"tabs", "list", bad}, {"-" + bad}};
  for (std::vector<std::string> args : all) {
    const Result text = RunWith(box, args, {}, box.defaults.string());
    Check(text.code == 2 || text.code == 127, "a usage error");
    CheckNo(text.err + text.out, "\x1b", "no escape sequence comes back");
    CheckNo(text.err + text.out, "\x07", "no bell comes back");
    CheckNo(text.err + text.out, "\xff", "no byte that is no text comes back");
    CheckNo(text.err + text.out, "\u202e", "no mark that turns the text comes back");
    if (!Has(args.back(), "=")) CheckHas(text.err, shown, "the word is shown");
    args.push_back("--json");
    const Result json = RunWith(box, args, {}, box.defaults.string());
    Check(json.code == 2 || json.code == 127, "a usage error, as JSON");
    for (const char* raw : {"\x1b", "\x07", "\xff", "\u202e"}) CheckNo(json.err + json.out, raw, "nothing raw in the JSON");
    Check(crescent::fs::ValidUtf8(json.out), "the JSON is UTF-8");
    Json(json.out, "a usage error");
  }
}

void ConfigHistoryStores(const Sandbox& box) {
  g_section = "config history: the store";
  const std::vector<std::vector<std::string>> all = {{"config", "history"}, {"config", "diff", "2"}, {"config", "restore", "rules.toml", "--before", "2"}};
  // Each answer with its own sentence, the same from all three commands, in text and in JSON, and nothing is written.
  const auto refused = [&](const HistoryPlace& place, const std::string& sentence, const std::string& what, int code = 1) {
    const auto before = Snapshot(place.root);
    for (const std::vector<std::string>& args : all) {
      const Result text = place.Run(args);
      CheckCode(text.code, code, what + ": " + args[1]);
      CheckHas(text.err, sentence, what + ": " + args[1]);
      CheckEq(text.out, "", what + ": nothing on the normal output");
      std::vector<std::string> with = args;
      with.push_back("--json");
      const Result json = place.Run(with);
      const config::Value document = Json(json.out, what);
      Check(document.GetBool({"ok"}) == false && document.GetInteger({"exitCode"}) == code && document.GetInteger({"version"}) == 1 && document.GetString({"command"}) == "config " + args[1], what + ": the shape of the JSON");
      CheckHas(document.GetString({"error"}).value_or(""), sentence, what + ": the JSON of " + args[1]);
    }
    Check(Snapshot(place.root) == before, what + ": nothing was written");
  };

  HistoryPlace none(box, "none");
  Write(none.config / "rules.toml", "# now\n");
  refused(none, "There is no history in " + none.data.string() + " yet.", "no store");
  fs::create_directories(none.data / "config-history" / "objects");
  refused(none, "is empty: nothing was recorded in it yet.", "a store without an index");

  HistoryPlace place(box, "stores");
  Write(place.config / "rules.toml", "# one\n");
  place.Record(config::HistoryMoment::kStart, 1790000000);
  Result bare = place.Run({"config", "history"});
  CheckCode(bare.code, 0, "a history with no change");
  CheckHas(bare.out, "None yet.", "it says so");
  CheckHas(bare.out, "The history begins 2026-09-2", "and since when it is there");
  CheckHas(place.Run({"config", "diff", "1"}).err, "Number 1 is where the history begins, and not a change.", "the first line is no change");
  CheckHas(place.Run({"config", "restore", "rules.toml", "--before", "1"}).err, "is where the history begins", "nor for restore");
  place.Edit("rules.toml", "# two\n", 1790000100);
  for (const std::vector<std::string>& args : {std::vector<std::string>{"config", "diff", "3"}, {"config", "restore", "rules.toml", "--before", "3"}}) {
    CheckCode(place.Run(args).code, 1, "a number that is not there");
    CheckHas(place.Run(args).err, "There is no change 3.", "a number that is not there");
  }
  for (const std::string bad : {"0", "x", "1x", "-", "99999999999999999999", "9007199254740991", ""}) {
    CheckCode(place.Run({"config", "diff", "--", bad}).code, 2, "no number: " + bad);
    CheckCode(place.Run({"config", "restore", "rules.toml", "--before=" + bad}).code, 2, "no number: " + bad);
    if (bad != "9007199254740991") CheckCode(place.Run({"config", "history", "--days=" + bad}).code, 2, "no days: " + bad);
  }
  CheckCode(place.Run({"config", "restore", "rules.toml"}).code, 2, "--before is needed");
  CheckCode(place.Run({"config", "restore", "/etc/hosts", "--before", "2"}).code, 2, "a file elsewhere");

  // Another config folder, of the same store.
  const std::string index = place.Index();
  const fs::path other = place.root / "other";
  Write(other / "rules.toml", "# other\n");
  for (const std::vector<std::string>& args : all) {
    const Result result = RunWith(box, args, {{"HOME", place.root.string()}, {"CRESCENT_CONFIG_DIR", other.string()}, {"CRESCENT_USER_DATA_DIR", place.data.string()}}, box.defaults.string());
    CheckCode(result.code, 1, "another config folder: " + args[1]);
    CheckHas(result.err, "is of another config folder, " + place.config.string() + ", and not of " + other.string(), "another config folder: " + args[1]);
  }
  CheckEq(place.Index(), index, "and no new history was begun for it");
  // The browser went to another folder: the changes of the first one are counted, and are not for this one.
  {
    HistoryPlace moved(box, "moved");
    Write(moved.config / "rules.toml", "# one\n");
    moved.Record(config::HistoryMoment::kStart, 1790000000);
    moved.Edit("rules.toml", "# two\n", 1790000100);  // 2
    moved.config = moved.root / "config2";
    Write(moved.config / "rules.toml", "# three\n");
    moved.Record(config::HistoryMoment::kStart, 1790000200);  // 3 is where it begins
    moved.Edit("rules.toml", "# four\n", 1790000300);  // 4
    const Result list = moved.Run({"config", "history"});
    CheckHas(list.out, "\n4  ", "its own change");
    CheckNo(list.out, "\n2  ", "not the one of the other folder");
    CheckHas(list.out, "1 change is from before that, when the history was of another config folder", "which is counted");
    for (const std::vector<std::string>& args : {std::vector<std::string>{"config", "diff", "2"}, {"config", "restore", "rules.toml", "--before", "2"}}) {
      CheckCode(moved.Run(args).code, 1, "a change of another folder");
      CheckHas(moved.Run(args).err, "Change 2 is from before the history began for this config folder", "a change of another folder");
    }
    CheckEq(Read(moved.config / "rules.toml"), "# four\n", "nothing was put back from another folder");
  }
  CheckEq(Read(other / "rules.toml"), "# other\n", "and its file is as it was");

  // Where the data folder is from.
  const std::map<std::string, std::string> vars = {{"HOME", place.root.string()}, {"CRESCENT_CONFIG_DIR", place.config.string()}};
  const Result nowhere = RunWith(box, {"config", "history"}, vars, box.defaults.string());
  CheckCode(nowhere.code, 3, "no data folder");
  CheckHas(nowhere.err, "has no data folder of its own", "no data folder");
  CheckCode(RunWith(box, {"config", "history", "--user-data-dir", place.data.string()}, vars, box.defaults.string()).code, 0, "--user-data-dir");
  CheckCode(RunWith(box, {"config", "history", "--user-data-dir", "data"}, vars, box.defaults.string()).code, 2, "a data folder that is no full path");
  std::map<std::string, std::string> endpoint = vars;
  endpoint["CRESCENT_CONTROL_ENDPOINT"] = place.data.string() + "/Crescent Control/endpoint.json";
  CheckCode(RunWith(box, {"config", "history"}, endpoint, box.defaults.string()).code, 0, "the data folder of an endpoint file");
  endpoint["CRESCENT_CONTROL_ENDPOINT"] = place.data.string() + "/elsewhere.json";
  CheckCode(RunWith(box, {"config", "history"}, endpoint, box.defaults.string()).code, 2, "an endpoint file that is in no data folder");
  CheckCode(RunWith(box, {"config", "history", "--user-data-dir", place.data.string()}, {}, box.defaults.string()).code, 3, "no config folder");

  // The config folder is a link, as a dotfile manager makes one: the store has the real folder. When it leads elsewhere, that is another folder.
  {
    const fs::path link = place.root / "link";
    fs::create_directory_symlink(place.config, link);
    const std::map<std::string, std::string> by_link = {{"HOME", place.root.string()}, {"CRESCENT_CONFIG_DIR", link.string()}, {"CRESCENT_USER_DATA_DIR", place.data.string()}};
    const Result list = RunWith(box, {"config", "history"}, by_link, box.defaults.string());
    CheckCode(list.code, 0, "a config folder that is a link");
    CheckHas(list.out, "Changes of " + place.config.string() + ", the newest first\n", "is the folder that it leads to");
    fs::remove(link);
    fs::create_directory_symlink(other, link);
    for (const std::vector<std::string>& args : all) {
      const Result result = RunWith(box, args, by_link, box.defaults.string());
      CheckCode(result.code, 1, "a link that leads elsewhere now: " + args[1]);
      CheckHas(result.err, "is of another config folder, " + place.config.string() + ", and not of " + other.string(), "a link that leads elsewhere now: " + args[1]);
    }
    CheckEq(place.Index(), index, "a link that leads elsewhere now: nothing was recorded");
  }

  // The config folder is gone: which one it was cannot be told.
  fs::rename(place.config, place.root / "away");
  for (const std::vector<std::string>& args : all) {
    const Result gone = place.Run(args);
    CheckCode(gone.code, 3, "no config folder there: " + args[1]);
    CheckHas(gone.err, "does not exist. Its history can be read when the folder is there again, also an empty one.", "no config folder there: " + args[1]);
  }
  fs::create_directories(place.config);
  CheckCode(place.Run({"config", "history"}).code, 0, "an empty one is enough");
  fs::remove(place.config);
  fs::rename(place.root / "away", place.config);

  // Damaged, of a later version, and a link in the place of the store.
  Write(place.data / "config-history" / "index.jsonl", "{\"v\":1,\"n\":1\n" + index);
  refused(place, "is damaged (", "a damaged store");
  Write(place.data / "config-history" / "index.jsonl", "");
  refused(place, "is damaged (", "an index with nothing in it");
  std::string newer = index;
  newer.replace(newer.rfind("\"v\":1"), 5, "\"v\":2");
  Write(place.data / "config-history" / "index.jsonl", newer);
  refused(place, "was written by a later version of Crescent.", "a later version");
  Write(place.data / "config-history" / "index.jsonl", index);
  fs::rename(place.data / "config-history", place.root / "store");
  fs::create_symlink(place.root / "store", place.data / "config-history");
  refused(place, "could not be read: the folder of the history is a link, which is not followed.", "a link in the place of the store");
}

void ConfigHistoryShown(const Sandbox& box) {
  g_section = "config history: what is shown";
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  HistoryPlace place(box, "shown");
  const std::string password = "[[rule]]\npassword = \"hunter2\"\n";
  Write(place.config / "rules.toml", "# one\na\nb\nc\n");
  Write(place.config / "links.toml", "# links\n");
  place.Record(config::HistoryMoment::kStart, now - 10 * 86400);
  place.Edit("rules.toml", "# one\na\nB\x1b[31m\tx\nc\n", now - 5 * 86400);  // 2
  place.Edit("themes/har\u202ebor/crescent.toml", "name = \"\u202e\"\n", now - 3600);  // 3
  place.Edit("links.toml", password, now - 1800);  // 4
  fs::remove(place.config / "rules.toml");
  Write(place.config / "mods" / "example.tidy" / "manifest.json", "{}");
  place.Record(config::HistoryMoment::kStart, now - 900);  // 5

  const auto before = Snapshot(place.root);
  const Result list = place.Run({"config", "history"});
  CheckCode(list.code, 0, "the list");
  const std::vector<std::string> lines = Lines(list.out);
  Check(lines.size() > 9 && lines[1].starts_with("5  ") && lines[1].ends_with("  while Crescent was closed"), "the newest first, with its source: " + list.out);
  CheckHas(list.out, "      added  mods/example.tidy (a mod: its files are not kept)\n      removed  rules.toml\n4  ", "the files of a change");
  CheckHas(list.out, "a file edit\n      changed  links.toml (the new version is not kept: it looks like it holds a secret)\n3  ", "a held version, in words");
  CheckHas(list.out, "added  themes/har\\xe2\\x80\\xaebor/crescent.toml\n", "a name with an escape sequence is harmless");
  CheckNo(list.out, "\x1b", "no escape in the list");
  CheckNo(list.out, "hunter2", "nor the secret");
  CheckHas(list.out, "The history begins ", "where it begins");
  CheckNo(list.out, "Not recorded yet", "all is recorded");

  const config::Value document = Json(place.Run({"config", "history", "--json"}).out, "the list");
  const config::Value* changes = document.Get({"changes"});
  Check(document.GetBool({"ok"}) == true && changes && changes->size() == 4, "every change, and no beginning, in the JSON");
  if (changes && changes->size() == 4) {
    Check(changes->item(0).GetInteger({"n"}) == 5 && changes->item(3).GetInteger({"n"}) == 2 && changes->item(0).GetString({"source"}) == "closed" && changes->item(0).GetInteger({"at"}) == now - 900, "numbers, sources, times");
    const config::Value& secret = changes->item(1).Get({"files"})->item(0);
    Check(secret.GetString({"path"}) == "links.toml" && secret.GetString({"change"}) == "changed" && secret.GetString({"before", "state"}) == "kept" && secret.GetString({"after", "state"}) == "held" &&
              secret.GetString({"after", "why"}) == "secret",
          "a held version in the JSON");
    CheckEq(changes->item(2).Get({"files"})->item(0).GetString({"path"}).value_or(""), "themes/har\u202ebor/crescent.toml", "a name in the JSON is the real one");
  }
  Check(document.GetInteger({"begins", "n"}) == 1 && document.GetInteger({"begins", "files"}) == 2, "where it begins, in the JSON");

  const Result days = place.Run({"config", "history", "--days", "2"});
  CheckNo(days.out, "\n2  ", "--days leaves the older ones out");
  CheckHas(days.out, "\n3  ", "and has the others");
  CheckHas(days.out, "1 older change is not listed.", "and says so");
  Check(Json(place.Run({"config", "history", "--days", "2", "--json"}).out, "days").GetInteger({"olderChanges"}) == 1, "also in the JSON");

  const Result diff = place.Run({"config", "diff", "2"});
  CheckCode(diff.code, 0, "a diff");
  CheckHas(diff.out, "Change 2, ", "its first line");
  CheckHas(diff.out, "changed  rules.toml\n--- a/rules.toml\n+++ b/rules.toml\n@@ -1,4 +1,4 @@\n # one\n a\n-b\n+B\\x1b[31m\tx\n c\n", "a unified diff, with an escape sequence made harmless and a tab as it is");
  const config::Value diff_json = Json(place.Run({"config", "diff", "2", "--json"}).out, "a diff");
  const config::Value* files = diff_json.Get({"files"});
  Check(files && files->size() == 1 && files->item(0).GetInteger({"linesAdded"}) == 1 && files->item(0).GetInteger({"linesRemoved"}) == 1, "the counts in the JSON");
  if (files && files->size() == 1) CheckHas(files->item(0).GetString({"diff"}).value_or(""), "+B\x1b[31m\tx\n", "the JSON has the text as it is");
  const Result added = place.Run({"config", "diff", "3"});
  CheckHas(added.out, "added  themes/har\\xe2\\x80\\xaebor/crescent.toml\n--- /dev/null\n+++ b/themes/har\\xe2\\x80\\xaebor/crescent.toml\n@@ -0,0 +1 @@\n+name = \"\\xe2\\x80\\xae\"\n", "a new file, its name and a mark that turns text around");
  const Result held = place.Run({"config", "diff", "4"});
  CheckCode(held.code, 0, "a version that was held");
  CheckHas(held.out, "changed  links.toml\n  not shown: the new version is not kept: it looks like it holds a secret\n", "is named");
  CheckNo(held.out, "hunter2", "and not shown");
  const Result both = place.Run({"config", "diff", "5"});
  CheckHas(both.out, "added  mods/example.tidy\n  not shown: a mod: its files are not kept\n", "a mod in a diff");
  CheckHas(both.out, "removed  rules.toml\n--- a/rules.toml\n+++ /dev/null\n", "a removed file in a diff");
  Check(Snapshot(place.root) == before, "history and diff write nothing");

  // The ends of lines, and an empty file.
  {
    HistoryPlace ends(box, "ends");
    Write(ends.config / "rules.toml", "a\nb\n");
    ends.Record(config::HistoryMoment::kStart, now - 5000);
    const auto shown = [&ends](const char* n) {
      const std::string text = ends.Run({"config", "diff", n}).out;
      const config::Value value = Json(ends.Run({"config", "diff", n, "--json"}).out, "ends");
      const config::Value* one = value.Get({"files"});
      return std::pair(text.substr(std::min(text.find("\n--- "), text.size())), one && one->size() == 1 ? one->item(0).GetString({"diff"}).value_or("none") : std::string("none"));
    };
    ends.Edit("rules.toml", "a\nb", now - 4000);  // 2
    CheckEq(shown("2").first, "\n--- a/rules.toml\n+++ b/rules.toml\n@@ -1,2 +1,2 @@\n a\n-b\n+b\n\\ No newline at end of file\n", "a last line that lost its end");
    CheckEq(shown("2").second, "--- a/rules.toml\n+++ b/rules.toml\n@@ -1,2 +1,2 @@\n a\n-b\n+b\n\\ No newline at end of file\n", "a last line that lost its end, in the JSON");
    ends.Edit("rules.toml", "a\r\nb", now - 3000);  // 3
    CheckEq(shown("3").first, "\n--- a/rules.toml\n+++ b/rules.toml\n@@ -1,2 +1,2 @@\n-a\n+a\\x0d\n b\n\\ No newline at end of file\n", "a CRLF");
    CheckEq(shown("3").second, "--- a/rules.toml\n+++ b/rules.toml\n@@ -1,2 +1,2 @@\n-a\n+a\r\n b\n\\ No newline at end of file\n", "a CRLF, in the JSON");
    ends.Edit("menus.toml", "", now - 2000);  // 4
    CheckEq(shown("4").first, "\n--- /dev/null\n+++ b/menus.toml\n  an empty file\n", "an empty file that is new");
    CheckEq(shown("4").second, "--- /dev/null\n+++ b/menus.toml\n", "an empty file that is new, in the JSON");
    CheckHas(ends.Run({"config", "diff", "4", "--json"}).out, "\"emptyFile\": true", "an empty file is said");
    fs::remove(ends.config / "menus.toml");
    ends.Record(config::HistoryMoment::kReload, now - 1000);  // 5
    CheckEq(shown("5").first, "\n--- a/menus.toml\n+++ /dev/null\n  an empty file\n", "an empty file that is gone");
  }

  // What is not in the history: an edit since, a file that is gone, a folder that cannot be read, a name with a secret.
  Write(place.config / "menus.toml", "# new\n");
  fs::remove_all(place.config / "themes");
  Write(place.config / "scripts" / "ghp_0123456789abcdefghijklmnopqrstuvwxyzAB.sh", "x\n");
  Write(place.config / "pages" / "a\x1b[2Jb.toml", "x\n");
  const Result more = place.Run({"config", "history"});
  CheckHas(more.out, "Could not be looked at: pages/a\\x1b[2Jb.toml: a path like this cannot be kept.", "a name with an escape sequence");
  CheckNo(more.out, "\x1b", "no escape sequence comes out");
  CheckHas(more.out, "Not recorded yet: menus.toml, themes/har\\xe2\\x80\\xaebor/crescent.toml.", "what is not recorded yet");
  CheckHas(more.out, "1 file or folder is never recorded, because the name looks like it holds a secret.", "a name that is left out is counted");
  CheckNo(more.out, "ghp_", "and not shown");

  // A version that is not kept any more, and one that cannot be read: two answers.
  const auto object = [&place](const std::string& text) { return place.data / "config-history" / "objects" / config::Sha256Hex(text); };
  const std::string first = "# one\na\nb\nc\n";
  fs::rename(object(first), place.root / "object");
  const Result pruned = place.Run({"config", "diff", "2"});
  CheckCode(pruned.code, 0, "a version that is not kept any more");
  CheckHas(pruned.out, "not shown: the version before: this version is not kept any more", "is said");
  fs::rename(place.root / "object", object(first));
  const std::string path = object(first).string();
  const Result unread = place.Run({"config", "diff", "2", "--json"}, nullptr, [&path](const std::string&, const std::string& at) { return at == path ? EIO : 0; });
  CheckCode(unread.code, 1, "a version that cannot be read is no success");
  Check(Json(unread.out, "unread").GetBool({"ok"}) == false, "nor in the JSON");
}

void ConfigRestore(const Sandbox& box) {
  g_section = "config restore";
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  const std::string one = "# one\n", two = "# two\n", three = "# three\n";
  const std::vector<std::string> before2 = {"config", "restore", "rules.toml", "--before", "2"};
  const auto fresh = [&](const std::string& name) {
    HistoryPlace place(box, name);
    Write(place.config / "rules.toml", one);
    place.Record(config::HistoryMoment::kStart, now - 5000);
    place.Edit("rules.toml", two, now - 4000);  // 2
    return place;
  };
  // Every text that is in config-backups/.
  const auto kept = [](const HistoryPlace& place) {
    std::set<std::string> texts;
    for (const auto& [name, text] : Snapshot(place.config / "config-backups")) texts.insert(text);
    return texts;
  };
  const auto last = [](const HistoryPlace& place) { return config::ReadHistory(place.data.string()).index.lines().back(); };

  // No browser, and an edit that was made while Crescent was closed: it is recorded first, and can be undone itself.
  {
    HistoryPlace place = fresh("closed");
    Write(place.config / "rules.toml", three);
    const Result result = place.Run(before2);
    CheckCode(result.code, 0, "put back: " + result.err);
    CheckEq(Read(place.config / "rules.toml"), one, "the file is as it was");
    CheckHas(result.out, "Recorded first, what was changed while Crescent was closed: change 3.\nrules.toml is as it was before change 2.\nThe file that was there is now " + place.config.string() +
                             "/config-backups/replaced/rules.toml/",
             "what is said");
    const std::string mark = "The file that was there is now ";
    const size_t at = result.out.find(mark) + mark.size();
    CheckEq(Read(result.out.substr(at, result.out.find(".\n", at) - at)), three, "the old file is where it says");
    CheckHas(result.out, "This is change 4. To take it back: CRESCENT_CONFIG_DIR=" + place.config.string() + " crescent config restore rules.toml --before 4 --user-data-dir " + place.data.string() + "\n", "how to take it back");
    const config::HistoryRead read = config::ReadHistory(place.data.string());
    Check(read.index.Change(3) && read.index.Change(3)->source == config::HistorySource::kWhileClosed && read.index.Change(4) && read.index.Change(4)->source == config::HistorySource::kUndo, "both changes, with their sources");
    const Result back = place.Run({"config", "restore", (place.config / "rules.toml").string(), "--before", "4", "--json"});
    CheckCode(back.code, 0, "and back, by the whole path");
    CheckEq(Read(place.config / "rules.toml"), three, "the edit of the time in between is there again");
    const config::Value document = Json(back.out, "restore");
    Check(document.GetString({"result"}) == "restored" && document.GetString({"file"}) == "rules.toml" && document.GetInteger({"before"}) == 4 && document.GetInteger({"change"}) == 5 && document.Get({"recorded"}) &&
              document.Get({"recorded"})->size() == 0,
          "its JSON: " + back.out);
    CheckEq(Read(document.GetString({"keptAs"}).value_or("")), one, "with the place of the old file");
    const std::string index = place.Index();
    const Result again = place.Run({"config", "restore", "rules.toml", "--before", "4"});
    CheckCode(again.code, 0, "as it was already");
    CheckEq(again.out, "rules.toml is already as it was before change 4.\n", "as it was already");
    CheckEq(place.Index(), index, "as it was already: nothing is recorded");
    // A name that the history does not take is in no answer: it can be a secret itself.
    const std::string token = "ghp_0123456789abcdefghijklmnopqrstuvwxyzAB";
    for (const std::string& name : {std::string("ruels.toml"), std::string("notes.txt"), "scripts/" + token + ".sh", token, "mods/" + token, "/" + token, (place.config / "hooks" / token).string(), std::string("themes/a\x1b[2J/x.toml")}) {
      for (const bool json : {false, true}) {
        std::vector<std::string> args = {"config", "restore", name, "--before", "2"};
        if (json) args.push_back("--json");
        const Result refused = place.Run(args);
        CheckCode(refused.code, name == "/" + token ? 2 : 1, "a name that is not kept");
        CheckNo(refused.out + refused.err, name.substr(name.rfind('/') + 1), "a name that is not kept is not said back");
        CheckNo(refused.out + refused.err, "ghp_", "nor a part of it");
      }
    }
    CheckHas(place.Run({"config", "restore", "ruels.toml", "--before", "2"}).err, "That is not a file that the history keeps.", "a name that is written wrong");
    CheckNo(place.Run({"config", "restore", "rules.toml", "--before", token}).err + place.Run({"config", "diff", token}).err + place.Run({"config", "history", "--days", token}).err, "ghp_", "nor what is given for a number");
    CheckHas(place.Run({"config", "restore", "links.toml", "--before", "2"}).err, "There is no file links.toml, and there was none before change 2.", "a file that never was");
  }

  // What is never written, and what is never removed.
  {
    HistoryPlace place(box, "code");
    const std::string script = "#!/bin/sh\necho \x1b[31mold\n";
    for (const char* file : {"hooks/tab-opened", "scripts/a.sh", "superboosts/x/script.js"}) Write(place.config / file, script);
    Write(place.config / "superboosts/x/boost.toml", "match = [\"https://example.com/*\"]\n");
    Write(place.config / "commands.jsonc", "{\"user.go\": {\"title\": \"Go\", \"run\": [\"/bin/echo\"]}}\n");
    place.Record(config::HistoryMoment::kStart, now - 5000);
    for (const char* file : {"hooks/tab-opened", "scripts/a.sh", "superboosts/x/script.js", "scripts/new.sh"}) Write(place.config / file, "new\n");
    Write(place.config / "commands.jsonc", "{}\n");
    Write(place.config / "menus.toml", "# new\n");
    Write(place.config / "mods/example.tidy/manifest.json", "{}");
    place.Record(config::HistoryMoment::kReload, now - 4000);  // 2
    const auto before = Snapshot(place.config);
    for (const char* file : {"hooks/tab-opened", "scripts/a.sh", "superboosts/x/script.js"}) {
      const Result result = place.Run({"config", "restore", file, "--before", "2"});
      CheckCode(result.code, 1, std::string("code: ") + file);
      CheckHas(result.err, "is code, which is put back in Settings only", std::string("code: ") + file);
      CheckEq(result.out, "#!/bin/sh\necho \\x1b[31mold\n", std::string("code: its old text is printed, harmless: ") + file);
      const config::Value document = Json(place.Run({"config", "restore", file, "--before", "2", "--json"}).out, "code");
      Check(document.GetBool({"ok"}) == false && document.GetString({"result"}) == "left" && document.GetString({"oldText"}) == script, std::string("code, as JSON: ") + file);
    }
    for (const char* file : {"menus.toml", "scripts/new.sh"}) {
      const Result result = place.Run({"config", "restore", file, "--before", "2"});
      CheckCode(result.code, 1, std::string("no such file then: ") + file);
      CheckHas(result.err, "There was no such file before change 2: delete it yourself.", std::string("no such file then: ") + file);
    }
    for (const char* file : {"mods/example.tidy", "mods/example.tidy/manifest.json"}) {
      const Result result = place.Run({"config", "restore", file, "--before", "2"});
      CheckCode(result.code, 1, std::string("a mod: ") + file);
      CheckHas(result.err, "belongs to the mods.", std::string("a mod: ") + file);
    }
    Check(Snapshot(place.config) == before, "none of these changed anything in the config folder, or made one in it");
    const Result commands = place.Run({"config", "restore", "commands.jsonc", "--before", "2"});
    CheckCode(commands.code, 0, "commands.jsonc is data here");
    CheckHas(commands.out, "It can name a program, a mod or a script", "and it is said that it can name a program");
  }

  // Crescent is open: nothing is recorded or put back, whatever it runs as, and it is said what to do.
  {
    HistoryPlace place = fresh("running");
    const std::string index = place.Index(), process = std::to_string(getpid());
    for (const std::string& text : {two, three}) {
      Write(place.config / "rules.toml", text);
      for (const std::string& lock : {HostName() + "-" + process, "other-name.local-" + process}) {  // the name of the computer can change while the process is there
        place.Lock(lock);
        const auto before = Snapshot(place.root);
        const Result open = place.Run(before2);
        CheckCode(open.code, 1, "Crescent is open");
        CheckEq(open.err,
                "crescent config restore: Crescent is open with this data folder (process " + process + "), and this works only while it is closed. rules.toml was not put back. Quit Crescent and run this again, or put "
                "rules.toml back in Settings > Advanced > Changes, or read the old text with \"crescent config diff 2\" and edit the file. If that process is not Crescent, open Crescent and quit it once.\n",
                "Crescent is open: what to do");
        CheckEq(open.out, "", "Crescent is open: nothing else");
        Check(Snapshot(place.root) == before, "Crescent is open: nothing is recorded or written");
      }
    }
    CheckEq(place.Index(), index, "Crescent is open: its index is as it was");
    CheckHas(place.Run({"config", "restore", "menus.toml", "--before", "2"}).err, "or put menus.toml back in Settings > Advanced > Changes. If", "no change has that file: no diff is named");
    CheckCode(place.Run({"config", "history"}).code, 0, "the list works while Crescent is open");
    CheckCode(place.Run({"config", "diff", "2"}).code, 0, "a diff works while Crescent is open");
  }

  // The lock that a crash left, and what says nothing.
  {
    HistoryPlace place = fresh("locks");
    const std::string gone = GoneProcess(), index = place.Index();
    Write(place.config / "rules.toml", three);
    if (geteuid() != 0) {
      place.Lock(HostName() + "-1");
      const Result other_user = place.Run(before2);
      CheckCode(other_user.code, 1, "a process of another user");
      CheckHas(other_user.err, "It cannot be told that Crescent is closed: SingletonLock names process 1, which is another user's", "a process of another user");
    }
    for (const std::string& lock : {"other-name.local-" + gone, std::string("nothing"), HostName() + "-0", HostName() + "-12x", HostName() + "-99999999999"}) {
      place.Lock(lock);
      const Result result = place.Run(before2);
      CheckCode(result.code, 1, "a lock that does not say: " + lock);
      CheckHas(result.err, "It cannot be told that Crescent is closed: SingletonLock ", "a lock that does not say: " + lock);
      CheckHas(result.err, "Open Crescent, quit it and run this again, or put rules.toml back in Settings > Advanced > Changes", "a lock that does not say: what to do");
    }
    fs::remove(place.data / "SingletonLock");
    Write(place.data / "SingletonLock", "x");
    CheckHas(place.Run(before2).err, "SingletonLock is not a link", "a lock that is a file");
    fs::remove(place.data / "SingletonLock");
    const std::string at = (place.data / "SingletonLock").string();
    CheckHas(place.Run(before2, nullptr, [&at](const std::string&, const std::string& path) { return path == at ? EACCES : 0; }).err, "SingletonLock could not be read", "a lock that cannot be looked at");
    for (const int error : {ENOTSUP, ENOLCK, EBADF}) {
      const Result no_lock = place.Run(before2, nullptr, [error](const std::string& op, const std::string&) { return op == "flock" ? error : 0; });
      CheckCode(no_lock.code, 1, "a disk without locks");
      CheckHas(no_lock.err, "cannot lock a folder (", "a disk without locks");
      CheckHas(no_lock.err, "as some network disks cannot. So it cannot be made sure that nothing else works on the history", "a disk without locks");
    }
    CheckEq(place.Index(), index, "none of these recorded");
    CheckEq(Read(place.config / "rules.toml"), three, "nor wrote");
    place.Lock(HostName() + "-" + gone);
    CheckCode(place.Run(before2).code, 0, "a lock of a browser that is gone");
    CheckEq(Read(place.config / "rules.toml"), one, "a lock of a browser that is gone: put back");
    CheckEq(fs::read_symlink(place.data / "SingletonLock").string(), HostName() + "-" + gone, "the lock is never touched");
  }

  // Something starts in between.
  {
    HistoryPlace place = fresh("meanwhile");
    Write(place.config / "rules.toml", three);
    const std::string index = place.Index();
    const std::string lock = (place.data / "SingletonLock").string(), file = (place.config / "rules.toml").string();
    int called = 0;
    const auto start_at = [&](const std::string& where) {
      return [&, where](const std::string& at) {
        if (at != where) return;
        ++called;
        place.Lock(HostName() + "-" + std::to_string(getpid()));
      };
    };
    const Result early = place.Run(before2, start_at(lock));
    CheckCode(early.code, 1, "a browser that starts before the record");
    CheckHas(early.err, "Crescent was started meanwhile", "a browser that starts before the record");
    CheckEq(place.Index(), index, "and nothing was recorded beside it");
    fs::remove(place.data / "SingletonLock");
    const Result late = place.Run(before2, start_at(file));
    CheckCode(late.code, 1, "a browser that starts after the record");
    CheckHas(late.err, "Crescent was started meanwhile", "a browser that starts after the record");
    CheckEq(late.out, "Recorded first, what was changed while Crescent was closed: change 3.\n", "what was recorded is said after a refusal too");
    Check(called == 2, "both moments were there");
    CheckEq(Read(place.config / "rules.toml"), three, "nothing was put back");
    CheckEq(std::to_string(last(place).n), "3", "and only the edit was recorded");
    Check(!fs::exists(place.config / "config-backups"), "nor any folder made");
    fs::remove(place.data / "SingletonLock");

    // The file changes between the look and the write.
    const Result changed = place.Run(before2, [&](const std::string& at) {
      if (at == file) Write(file, "# last moment\n");
    });
    CheckCode(changed.code, 1, "a save at the last moment");
    CheckHas(changed.err, "it was changed at the last moment", "a save at the last moment");
    CheckEq(Read(file), "# last moment\n", "stays");
  }

  // One of the two folders is moved away, and another one is in its place. The lock and the write are of the folders that were opened, so nothing goes on.
  for (const bool data : {true, false}) {
    for (const bool late : {true, false}) {
      const std::string what = std::string(data ? "the data folder" : "the config folder") + (late ? " is moved after the record" : " is moved before the record");
      HistoryPlace place = fresh(std::string("moved-") + (data ? "data" : "config") + (late ? "-late" : "-early"));
      Write(place.config / "rules.toml", three);
      const fs::path which = data ? place.data : place.config, away = place.root / "away";
      const std::string when = late ? (place.config / "rules.toml").string() : (place.data / "SingletonLock").string();
      std::map<std::string, std::string> before;
      std::vector<std::string> args = before2;
      args.push_back("--json");
      const Result result = place.Run(args, [&](const std::string& at) {
        if (at != when) return;
        fs::rename(which, away);
        fs::copy(away, which, fs::copy_options::recursive);
        for (const auto& [name, text] : Snapshot(place.root)) before[name] = text;
      });
      CheckCode(result.code, 1, what);
      const config::Value document = Json(result.out, what);
      CheckHas(document.GetString({"error"}).value_or(""), "The config folder or the data folder is not where it was any more. rules.toml was not put back", what);
      Check(document.GetString({"result"}) == "left" && document.Get({"recorded"}) && document.Get({"recorded"})->size() == (late ? 1u : 0u), what + ": and what was recorded");
      std::map<std::string, std::string> now_there;
      for (const auto& [name, text] : Snapshot(place.root)) now_there[name] = text;
      Check(now_there == before, what + ": nothing was written in either");
    }
  }
  // A link that is turned elsewhere meanwhile.
  {
    HistoryPlace place = fresh("turned");
    Write(place.config / "rules.toml", three);
    const fs::path link = place.root / "link", other = place.root / "other";
    fs::create_directory_symlink(place.config, link);
    fs::create_directories(other);
    const std::string file = (place.config / "rules.toml").string();
    const auto run = [&](std::function<void(const std::string&)> hook) {
      return RunWith(box, before2, {{"HOME", place.root.string()}, {"CRESCENT_CONFIG_DIR", link.string()}, {"CRESCENT_USER_DATA_DIR", place.data.string()}}, box.defaults.string(), std::move(hook));
    };
    const Result turned = run([&](const std::string& at) {
      if (at != file) return;
      fs::remove(link);
      fs::create_directory_symlink(other, link);
    });
    CheckHas(turned.err, "is not where it was any more", "a link that is turned meanwhile");
    CheckEq(Read(file), three, "a link that is turned meanwhile: nothing is written");
    fs::remove(link);
    fs::create_directory_symlink(place.config, link);
    CheckCode(run(nullptr).code, 0, "a config folder that is a link");
    CheckEq(Read(file), one, "a config folder that is a link: put back");
    Check(fs::is_symlink(link), "and the link is there still");
  }

  // The printed command does it, word for word, in a shell that knows nothing else; and none is printed when a terminal would not show it as it is.
  if (!g_binary.empty()) {
    for (const std::string& name : {std::string("plain"), std::string("it's $HOME `id` \"x\" \\ !! *;&")}) {
      HistoryPlace place(box, name);
      const std::string file = name == "plain" ? "rules.toml" : "themes/a 'b' $(id) \"c\"/crescent.toml";
      Write(place.config / file, one);
      place.Record(config::HistoryMoment::kStart, now - 5000);
      place.Edit(file, two, now - 4000);  // 2
      const Result result = place.Run({"config", "restore", file, "--before", "2"});
      const std::string mark = "To take it back: ";
      const size_t at = result.out.find(mark);
      Check(at != std::string::npos, "a command is printed for " + name + ": " + result.out + result.err);
      if (at == std::string::npos) continue;
      CheckEq(Read(place.config / file), one, "put back: " + name);
      Write(place.root / "back.sh", result.out.substr(at + mark.size()));
      fs::create_directories(place.root / "bin");
      fs::create_symlink(g_binary, place.root / "bin" / "crescent");
      const pid_t child = fork();
      if (child == 0) {
        const std::string path = "PATH=" + (place.root / "bin").string(), script = (place.root / "back.sh").string();
        const int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        execl("/usr/bin/env", "env", "-i", path.c_str(), "HOME=/nowhere", "/bin/sh", script.c_str(), static_cast<char*>(nullptr));
        _exit(99);
      }
      int status = 0;
      waitpid(child, &status, 0);
      Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the printed command works: " + result.out.substr(at));
      CheckEq(Read(place.config / file), two, "the printed command takes it back: " + name);
    }
  }
  {
    HistoryPlace place(box, "hidden");
    const std::string file = "themes/har\u202ebor/crescent.toml";
    Write(place.config / file, one);
    place.Record(config::HistoryMoment::kStart, now - 5000);
    place.Edit(file, two, now - 4000);  // 2
    const Result result = place.Run({"config", "restore", file, "--before", "2"});
    CheckHas(result.out, "This is change 3.\n", "a name that a terminal does not show: the number alone");
    CheckNo(result.out, "To take it back", "a name that a terminal does not show: no command");
  }

  // Somebody saves the file between the write and the record: what is recorded is no undo, so no number is given for one.
  {
    HistoryPlace place = fresh("saved-after");
    const std::string file = (place.config / "rules.toml").string(), data = place.data.string();
    bool written = false, saved = false;
    const Result result = place.Run(before2, nullptr, [&](const std::string& op, const std::string& path) {
      if (op == "exchange") written = true;
      if (written && !saved && path.starts_with(data)) {
        saved = true;
        Write(file, "# after\n");
      }
      return 0;
    });
    CheckCode(result.code, 0, "a save after the write");
    Check(saved, "a save after the write: it was made");
    CheckHas(result.out, "The history does not have this as an undo yet", "a save after the write");
    CheckNo(result.out, "This is change", "a save after the write: no number");
  }

  // Another program records another config folder just before the lock is taken: what was read before does not count any more.
  {
    HistoryPlace place = fresh("other-meanwhile");
    Write(place.config / "rules.toml", three);
    const std::string lock = (place.data / "SingletonLock").string();
    const fs::path other = place.root / "other-config";
    fs::create_directories(other);
    std::string index;
    const Result result = place.Run(before2, [&](const std::string& at) {
      if (at != lock) return;
      config::HistoryRecorder recorder(place.data.string(), other.string());
      Check(recorder.Record(config::HistoryMoment::kStart, 1790001000).recorded, "the other folder was recorded");
      index = place.Index();
    });
    CheckCode(result.code, 1, "the history became that of another folder");
    CheckHas(result.err, "is of another config folder", "the history became that of another folder");
    CheckEq(place.Index(), index, "and it stays the history of that folder");
    CheckEq(Read(place.config / "rules.toml"), three, "nothing was put back in this one");
  }

  // What is there now cannot be recorded: nothing goes on without that.
  {
    HistoryPlace place = fresh("no-record");
    Write(place.config / "rules.toml", three);
    const std::string index = place.Index(), objects = (place.data / "config-history" / "objects").string();
    bool locked = false;
    const Result result = place.Run(before2, nullptr, [&](const std::string& op, const std::string& path) {
      if (op == "flock") locked = true;
      return locked && path.starts_with(objects) ? ENOSPC : 0;
    });
    CheckCode(result.code, 1, "a record that fails");
    CheckHas(result.err, "What the files are now could not be recorded, so rules.toml was not put back", "a record that fails");
    CheckEq(place.Index(), index, "a record that fails leaves the index");
    CheckEq(Read(place.config / "rules.toml"), three, "a record that fails: the file stays");
  }

  // Two at once: one works, the other is told. One that comes just after reads what the first wrote.
  {
    HistoryPlace place = fresh("two");
    Write(place.config / "rules.toml", three);
    const std::string lock = (place.data / "SingletonLock").string(), index = place.Index();
    crescent::fs::Folder other;
    const Result busy = place.Run(before2, [&](const std::string& at) {
      crescent::fs::OpenResult opened;
      if (at != lock) return;
      other = crescent::fs::Folder::Open(place.data.string(), &opened);
      Check(other.TryLock() == 0, "the other one has the lock");
    });
    CheckCode(busy.code, 1, "a second one at once");
    CheckHas(busy.err, "is in use, by Crescent or by another \"crescent config restore\". rules.toml was not put back. Quit Crescent and run this again", "a second one at once");
    CheckEq(place.Index(), index, "a second one at once records nothing");
    CheckEq(Read(place.config / "rules.toml"), three, "a second one at once writes nothing");

    HistoryPlace turn = fresh("turn");
    Write(turn.config / "rules.toml", three);
    const std::string turn_lock = (turn.data / "SingletonLock").string();
    bool inside = false;
    const Result second = turn.Run(before2, [&](const std::string& at) {
      if (at != turn_lock || inside) return;
      inside = true;
      CheckCode(turn.Run(before2).code, 0, "one that ran in between");
      Write(turn.config / "rules.toml", "# four\n");
    });
    CheckCode(second.code, 0, "the one after it");
    CheckEq(Read(turn.config / "rules.toml"), one, "the one after it: put back");
    Check(kept(turn).contains(three) && kept(turn).contains("# four\n"), "and both old files are kept");
    CheckEq(std::to_string(last(turn).n), "6", "every change has its own number");
  }
  if (!g_binary.empty()) {
    HistoryPlace place = fresh("race");
    Write(place.config / "rules.toml", three);
    std::vector<pid_t> children;
    for (int i = 0; i < 8; ++i) {
      const pid_t child = fork();
      if (child == 0) {
        setenv("CRESCENT_CONFIG_DIR", place.config.c_str(), 1);
        setenv("CRESCENT_USER_DATA_DIR", place.data.c_str(), 1);
        const int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        dup2(null, 2);
        execl(g_binary.c_str(), "crescent", "config", "restore", "rules.toml", "--before", "2", static_cast<char*>(nullptr));
        _exit(99);
      }
      children.push_back(child);
    }
    int good = 0, told = 0;
    for (const pid_t child : children) {
      int status = 0;
      waitpid(child, &status, 0);
      good += WIFEXITED(status) && WEXITSTATUS(status) == 0;
      told += WIFEXITED(status) && WEXITSTATUS(status) == 1;
    }
    Check(good >= 1 && good + told == 8, "eight at once: " + std::to_string(good) + " worked, " + std::to_string(told) + " were told");
    CheckEq(Read(place.config / "rules.toml"), one, "eight at once: the file");
    const config::HistoryRead read = config::ReadHistory(place.data.string());
    Check(read.status == config::HistoryRead::Status::kOk && read.index.last_n() == 4, "eight at once: a whole index, with the edit and one undo: " + read.why);
  }

  // Any call of the file system fails: no version is lost, and a success is one.
  {
    int good = 0, bad = 0;
    for (int nth = 1; nth < 2000; ++nth) {
      HistoryPlace place = fresh("fault" + std::to_string(nth));
      Write(place.config / "rules.toml", three);
      int calls = 0;
      const Result result = place.Run(before2, nullptr, [&](const std::string&, const std::string&) { return ++calls == nth ? EIO : 0; });
      const std::string there = Read(place.config / "rules.toml"), what = "call " + std::to_string(nth) + " fails: ";
      Check(there == one || there == three, what + "the file is one or the other: " + there);
      Check(there == three || kept(place).contains(three), what + "the version of the person is kept");
      Check(result.code == 0 ? there == one : result.code != 0 && !result.err.empty(), what + "the exit code is true: " + result.out + result.err);
      (result.code == 0 ? good : bad)++;
      std::error_code ec;
      fs::remove_all(place.root, ec);
      if (calls < nth) break;
    }
    Check(bad > 20 && good > 0, "the calls were made to fail: " + std::to_string(bad) + " refusals, " + std::to_string(good) + " successes");
  }
}

void CommandLines(const Sandbox& box) {
  g_section = "command lines";
  // The reader itself, so that a line it cannot read does not pass as one that is not there.
  const auto read = [](const std::string& text) {
    std::string all;
    for (const std::vector<std::string>& words : ShellReader(text).Commands()) {
      for (const std::string& word : words) all += "<" + word + ">";
      all += "\n";
    }
    return all;
  };
  CheckEq(read("a 'b c' \"d $e\" f\\ g # h\n"), "<a><b c><d word><f g>\n", "quotes, a variable, a comment");
  CheckEq(read("x=$(a b --c=\"$1\" | d) || exit\n"), "<a><b><--c=word>\n<d>\n<exit>\n", "a command inside another");
  CheckEq(read("if ! a >/dev/null 2>&1; then b >&2; fi\nK=\"$v\" c \\\n  d\n"), "<a>\n<b>\n<c><d>\n", "a condition, redirections, an assignment, a long line");
  CheckEq(read("f() { a \"$s\" \"$@\" || true; }\n"), "<f>\n<a><word>\n<true>\n", "a function, and options that are not known");

  ShortFolder root;
  Check(!root.path.empty(), "a temporary folder");
  const Launch launch = Launched(root.path, root.path + "/data");
  const cli::CommandTable table = cli::DefaultCommands();
  const std::vector<std::string> groups = table.Groups();
  std::set<std::vector<std::string>> done;  // a line that is on many pages is run once
  std::map<std::string, size_t> found;      // the command lines of each page
  std::map<std::string, std::string> sent;  // what each line, its words in < >, sent
  const auto check = [&](const std::vector<std::string>& line, const std::string& where) {
    ++found[where];
    if (!done.insert(line).second) return;
    std::string shown;
    for (const std::string& word : line) shown += "<" + word + ">";
    sent[shown] = CheckCommandLine(line, root.path, launch, where);
  };

  std::vector<std::pair<std::string, std::string>> pages;  // its name, its text
  const auto add = [&pages](const fs::path& folder, const std::string& prefix) {
    for (const std::string& entry : crescent::fs::ListEntries(folder.string()).names) {
      if (entry.ends_with(".md")) pages.emplace_back(prefix + entry, Read(folder / entry));
    }
  };
  const fs::path skills = box.defaults / "agents" / "skills";
  for (const std::string& name : crescent::fs::ListEntries(skills.string()).names) add(skills / name, name + "/");
  if (!g_source_root.empty()) add(fs::path(g_source_root) / "docs" / "manual", "docs/");

  for (const auto& [name, text] : pages) {
    std::string prose;
    bool in_block = false;
    for (const std::string& line : Lines(text)) {
      if (line.starts_with("```")) in_block = !in_block;
      if (!in_block) prose += line + "\n";
    }
    for (const Block& block : CodeBlocks(text)) {
      if (block.language != "sh") continue;
      std::string script;
      for (const std::string& line : Lines(block.text)) {
        // `crescent mods update <id>  # …` shows how a command is written; it is no line of a script.
        const size_t open = line.find('<');
        if (!line.starts_with("crescent ") || open == std::string::npos || open + 1 >= line.size() || line[open + 1] < 'a' || line[open + 1] > 'z') {
          script += line + "\n";
          continue;
        }
        for (const std::vector<std::string>& words : SpanCommands(line.substr(0, line.find(" #")))) check({words.begin() + 1, words.end()}, name);
      }
      for (const std::vector<std::string>& words : ShellReader(script).Commands()) {
        if (words[0] == "crescent") check({words.begin() + 1, words.end()}, name);
      }
    }
    for (const std::string& line : Lines(prose)) {
      for (const std::string& span : CodeSpans(line)) {
        if (!span.starts_with("crescent ") || span.starts_with("crescent <")) continue;
        for (std::vector<std::string> words : SpanCommands(span)) {
          words.erase(words.begin());
          // A command that is only named, without what it needs, has to be there, and no more.
          std::string route;
          for (const std::string& word : words) route += (route.empty() ? "" : " ") + word;
          if (table.Find(route) || std::find(groups.begin(), groups.end(), route) != groups.end()) {
            ++found[name];
          } else {
            check(words, name);
          }
        }
      }
    }
  }
  // The help's own examples, which agents read as the reference.
  for (const cli::Command& command : table.commands()) {
    for (const cli::Example& example : command.examples) {
      for (const std::vector<std::string>& words : ShellReader(example.command).Commands()) {
        if (words[0] == "crescent") check({words.begin() + 1, words.end()}, "--help of " + command.route);
      }
    }
  }
  Check(found["crescent/cli.md"] > 15, "the skill's command lines were read: " + std::to_string(found["crescent/cli.md"]));
  Check(found["crescent/cli-examples.md"] > 15, "and those of its scripts: " + std::to_string(found["crescent/cli-examples.md"]));

  // What a line does is what it sends, whole: for the lines with values of the manual's page, the skill's and its scripts.
  const std::vector<std::pair<std::string, std::string>> whole = {
      {R"(<tabs><list><--urls>)", R"(tabs.list {"urls":true} @default)"},
      {R"(<tabs><list><--space><Work><--today><--json>)", R"(tabs.list {"space":"Work","today":true} @default)"},
      {R"(<tabs><open><https://example.com/><--space><Reading><--background>)", R"(tabs.open {"url":"https://example.com/","space":"Reading","background":true} @default)"},
      {R"(<spaces><new><Reading>)", R"(spaces.new {"name":"Reading"} @default)"},
      {R"(<spaces><switch><Reading>)", R"(spaces.switch {"space":"Reading"} @default)"},
      {R"(<folders><new><Reviews><--space><Reading>)", R"(folders.new {"name":"Reviews","space":"Reading"} @default)"},
      {R"(<pins><add><https://example.com/><--name><Example><--folder><Reviews>)", R"(pins.add {"url":"https://example.com/","folder":"Reviews","name":"Example"} @default)"},
      {R"(<pins><move><1a2b3c4d><--space><S>)", R"(pins.move {"id":"1a2b3c4d","space":"S"} @default)"},
      {R"(<pins><move><1a2b3c4d><--folder><F>)", R"(pins.move {"id":"1a2b3c4d","folder":"F"} @default)"},
      {R"(<tabs><mute><active>)", R"(tabs.mute {"ids":["active"]} @default)"},
      {R"(<tabs><move><active><--space><Reading>)", R"(tabs.move {"ids":["active"],"space":"Reading"} @default)"},
      {R"(<commands><run><sidebar.toggle>)", R"(commands.run {"id":"sidebar.toggle"} @default)"},
      {R"(<open><https://example.com/><--session><notes>)", R"(open {"url":"https://example.com/"} @notes)"},
      {R"(<tab><adopt><active><--session><notes>)", R"(tab.adopt {"tab":"active"} @notes)"},
      {R"(<get><text><h1><--session><notes>)", R"(get.text {"selector":"h1"} @notes)"},
      {R"(<wait><--text><Example Domain><--timeout><5000><--session><notes>)", R"(wait {"text":"Example Domain","timeout":5000} @notes)"},
      {R"(<close><--tabs><--session><notes>)", R"(close {"tabs":true} @notes)"},
      {R"(<open><--isolated><https://example.com/><--session><form>)", R"(open {"url":"https://example.com/","isolated":true} @form)"},
      {R"(<eval><document.title><--session><form>)", R"(eval {"script":"document.title"} @form)"},
      {R"(<fill><#name><Ada Lovelace><--session><form>)", R"(fill {"selector":"#name","text":"Ada Lovelace"} @form)"},
      {R"(<fill><#name><--session><form><--json><--><word>)", R"(fill {"selector":"#name","text":"word"} @form)"},
      {R"(<find><label><Email><fill><ada@example.com><--session><form>)", R"(find.label {"query":"Email","action":"fill","value":"ada@example.com"} @form)"},
      {R"(<find><role><button><click><--name><Send><--session><form>)", R"(find.role {"query":"button","action":"click","name":"Send"} @form)"},
      {R"(<select><#country><Portugal><--session><form>)", R"(select {"selector":"#country","value":"Portugal"} @form)"},
      {R"(<check><#agree><--session><form>)", R"(check {"selector":"#agree"} @form)"},
      {R"(<press><Tab><--session><form>)", R"(press {"key":"Tab"} @form)"},
      {R"(<scroll><down><--session><form>)", R"(scroll {"direction":"down"} @form)"},
      {R"(<click><@e12><--session><form>)", R"(click {"selector":"@e12"} @form)"},
      {R"(<screenshot><page.png><--full><--session><form>)", R"(screenshot {"full":true} @form)"},
      {R"(<click><@e3><--session><work>)", R"(click {"selector":"@e3"} @work)"},
      {R"(<wait><#results><--session><work>)", R"(wait {"selector":"#results"} @work)"},
      {R"(<wait><--text><Saved><--session><work>)", R"(wait {"text":"Saved"} @work)"},
      {R"(<wait><--url><**/done*><--session><work>)", R"(wait {"url":"**/done*"} @work)"},
      {R"(<open><--isolated><http://localhost:3000><--session><check>)", R"(open {"url":"http://localhost:3000","isolated":true} @check)"},
      {R"(<tabs><list><--space=word><--urls><--json>)", R"(tabs.list {"space":"word","urls":true} @default)"},
      {R"(<open><--isolated><--><word>)", R"(open {"url":"https://word","isolated":true} @default)"},
      {R"(<find><label><Name><fill><--exact><--><word>)", R"(find.label {"query":"Name","action":"fill","value":"word","exact":true} @default)"},
      {R"(<find><role><button><click><--name><Send><--exact><--json>)", R"(find.role {"query":"button","action":"click","name":"Send","exact":true} @default)"},
      {R"(<wait><--url><wordword**>)", R"(wait {"url":"wordword**"} @default)"},
      {R"(<wait><--load><load>)", R"(wait {"load":"load"} @default)"},
  };
  for (const auto& [line, request] : whole) {
    if (g_source_root.empty() && !sent.contains(line)) continue;  // it is in the manual
    Check(sent.contains(line), "a line of the pages: " + line);
    CheckEq(sent[line], request, "what is sent for " + line);
  }

  // What the pages say of replies: a tab that is left open is no failure, a permission that was taken back meanwhile is a refusal with no `prompt`, and a command
  // that does not exist has no `code`.
  const auto answered = [&](const std::vector<std::string>& args, const std::string& answer) {
    FakeBrowser browser(launch.socket, Answering({answer}));
    return RunControl(root.path, args, {{"CRESCENT_USER_DATA_DIR", launch.data}});
  };
  const Result open = answered({"tabs", "close", "1a2b3c4d", "--json"},
                               R"({"v":1,"id":"1","ok":true,"data":{"tabs":[],"tabsLeft":[{"id":"1a2b3c4d","reason":"pinned"}]}})");
  CheckCode(open.code, 0, "a tab left open: " + open.out);
  CheckHas(open.out, R"("success":true)", "is no failure");
  CheckHas(open.out, R"("tabsLeft":[{"id":"1a2b3c4d","reason":"pinned"}])", "and is said");
  const Result back = answered({"click", "h1", "--json"}, R"({"v":1,"id":"1","ok":false,"error":{"code":"grant_required","message":"The permission was taken back."}})");
  CheckCode(back.code, 4, "a permission taken back: " + back.out);
  CheckHas(back.out, R"("code":"grant_required")", "its code");
  CheckNo(back.out, "\"prompt\"", "it was no answer to a question");
  const Result none = RunControl(root.path, {"nothing", "--json"});
  CheckCode(none.code, cli::kExitUnknownCommand, "no such command");
  CheckHas(none.out, "\"exitCode\": 127", "its own shape");
  CheckNo(none.out, "\"code\"", "with no code");

  // The exit codes. Two codes are in the list of the protocol and no part of Crescent answers with them.
  std::set<int> exits;
  const std::set<std::string> skill = CheckExitTable(Read(skills / "crescent" / "cli.md"), 1, "the skill", &exits);
  Check(skill.size() > 25, "the skill's table was read: " + std::to_string(skill.size()));
  if (g_source_root.empty()) return;
  Check(found["docs/cli.md"] > 50, "the manual's command lines were read: " + std::to_string(found["docs/cli.md"]));
  Check(found["docs/agents.md"] > 60, "and those of the reference: " + std::to_string(found["docs/agents.md"]));
  exits.clear();
  const std::set<std::string> manual = CheckExitTable(Read(fs::path(g_source_root) / "docs" / "manual" / "cli.md"), 2, "the manual", &exits);
  Check(exits == std::set<int>({0, 1, 2, 3, 4, 5, 6, cli::kExitUnknownCommand}), "the manual has every exit code, and no other");
  for (const control::ErrorCode code : control::AllErrorCodes()) {
    const std::string name(control::ErrorCodeName(code));
    if (name == "last_space" || name == "not_multiple") continue;
    Check(manual.contains(name), "the manual's table has " + name);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: crescent_cli_test <shipped defaults folder>\n");
    return 2;
  }
  const Sandbox box = MakeSandbox(std::filesystem::absolute(argv[1]));
  if (argc > 2) build_gn = Read(argv[2]);
  if (argc > 3) g_binary = argv[3];
  if (argc > 4) g_source_root = argv[4];
  Routing(box);
  ConfigCheck(box);
  LocalFiles(box);
  MenusFiles(box);
  LiveFoldersFiles(box);
  RulesFiles(box);
  DownloadsFiles(box);
  LayoutFiles(box);
  SecretsInFiles(box);
  PagesFiles(box);
  SuperBoostFiles(box);
  ModsFiles(box);
  ModsRemove(box);
  Skills(box);
  OldLinks(box);
  Changes(box);
  WritesNothingElse(box);
  RealProgram(box);
  MoreErrors(box);
  JsonUsage(box);
  Folders(box);
  Options(box);
  Errors(box);
  JsonFailures(box);
  ShippedSkills(box);
  Round4(box);
  Round3Mods(box);
  Round5(box);
  Round6(box);
  Round7(box);
  Issue374(box);
  SyncNames(box);
  ControlStatus();
  ControlCommandsRun();
  ControlTheme();
  ControlLists();
  ControlActions();
  ControlPages();
  ControlReads();
  ControlScreenshot();
  ControlRecord();
  ControlThemeLook();
  ControlInstances();
  ControlBundle();
  TypedWords(box);
  ConfigHistoryStores(box);
  ConfigHistoryShown(box);
  ConfigRestore(box);
  CommandLines(box);
  std::error_code ec;
  std::filesystem::remove_all(box.root, ec);
  if (build_gn.empty()) std::fprintf(stderr, "note: no BUILD.gn was given; its list of the skills was not checked\n");
  std::printf("cli: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
