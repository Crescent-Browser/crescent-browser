// Copyright 2026 Crescent Authors. MIT License.
// The `crescent` command-line tool, its command table and its router (issue #280, step 1 of v0.2.0).
//
// Every command is one row of a CommandTable: its route ("config check"), what it does, its arguments, examples and exit codes, and the function that runs it. Help,
// `crescent commands --json` and the checks for a missing argument are all made from that row, so a command that is in the table is documented, and later steps add
// verbs (`tabs`, `spaces`, `page`) by adding rows. Nothing in here reads the real environment or writes to the real streams: `Run` takes both, so the tests run it
// against a temporary HOME.
//
// Exit codes, for every command: 0 it did what was asked; 1 a problem with what it looked at, or it could not finish; 2 a mistake in how it was called (a missing
// argument, an unknown flag), after which its help is printed; 3 no config folder (`config check`) or no browser reached; 4 the browser refused; 5 the tool and the
// browser speak different protocol versions; 127 no such command.
//
// C++20, standard library only, no exceptions.
#pragma once

#include <functional>
#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/config/loader.h"
#include "native/core/fs/fs.h"

namespace crescent::cli {

inline constexpr int kExitOk = 0;
inline constexpr int kExitProblem = 1;
inline constexpr int kExitUsage = 2;
inline constexpr int kExitNoFolder = 3;
inline constexpr int kExitUnknownCommand = 127;

// One argument of a command. A flag takes no value (`--json`), an option takes one (`--dir <folder>`), a positional is written without a name.
struct Arg {
  enum class Kind { kFlag, kOption, kPositional };
  std::string name;     // "json", "dir"; for a positional, the word the help shows ("name")
  Kind kind = Kind::kFlag;
  std::string value;    // an option's value as the help shows it ("folder")
  std::string summary;  // one sentence
  bool required = false;
  bool hidden = false;  // accepted, but left out of the help and of `commands --json` (for tests)
  // An option that may be given again: the values are kept, joined with commas. Any other option given twice is a usage error. On a command's last positional:
  // it takes every word left (`<id>...`).
  bool repeatable = false;
  // A flag that has a one-letter form too (`-i` for `--interactive`); written like agent-browser's. Only a flag has one.
  char short_name = '\0';
};

struct Example {
  std::string command;  // "crescent config check --json"
  std::string summary;
};

struct ExitMeaning {
  int code = 0;
  std::string meaning;
};

// What the router found on the command line.
struct Invocation {
  std::map<std::string, std::string> options;
  std::set<std::string> flags;
  std::vector<std::string> positionals;
  bool Flag(const std::string& name) const { return flags.contains(name); }
  std::optional<std::string> Option(const std::string& name) const {
    const auto found = options.find(name);
    return found == options.end() ? std::nullopt : std::optional<std::string>(found->second);
  }
};

// What the tool knows of the computer it runs on. `vars` holds the environment variables the tool reads (HOME, XDG_CONFIG_HOME, CRESCENT_CONFIG_DIR, APPDATA,
// XDG_RUNTIME_DIR and the CRESCENT_* ones of main.cc); a variable that is set to the empty text is present in it with an empty value.
struct Environment {
  config::Os os = config::Os::kMac;
  std::map<std::string, std::string> vars;
  // Crescent's shipped defaults folder as found from where this program lives (the app's Contents/Resources/defaults); empty when it is not inside an app. Tests
  // put another folder here; there is no command-line option for it.
  std::string defaults_folder;
  // The path of the running program as the system gives it (unresolved). When `defaults_folder` is empty, Run resolves this through the file system layer to find
  // the app (FindDefaults), so that a failure to do so is an error of the command, not a silent "no app".
  std::string executable;
  // The user's own temporary folder as macOS gives it (confstr, _CS_DARWIN_USER_TEMP_DIR): the run folder of the control channel is inside it, and `screenshot`
  // puts a picture there that was given no place. Tests put a folder of their own here.
  std::string darwin_temp_dir;
  std::optional<std::string> Var(const std::string& name) const {
    const auto found = vars.find(name);
    return found == vars.end() ? std::nullopt : std::optional<std::string>(found->second);
  }
};

class CommandTable;

// How long a call to the browser waits. A reply may wait up to a minute for the person to answer a prompt; tests make both short.
struct ControlTimeouts {
  int hello_ms = 10000;
  int reply_ms = 75000;
};

// Who is at the other end of a connected socket: false when that cannot be told. `pid` is 0 where the system gives none. For tests only: empty, as in the
// program, asks the system (control::PeerOf).
using PeerReader = std::function<bool(int fd, unsigned long* uid, long* pid)>;

struct Context {
  Environment env;
  std::ostream& out;
  std::ostream& err;
  // The table the command was found in; Run sets it (`commands` lists it).
  const CommandTable* table = nullptr;
  // For tests only: called with the path of an entry between the moment a command has looked at it and the moment it changes it, so a test can swap the entry in
  // that gap and see that the command does not act on what it looked at.
  std::function<void(const std::string&)> before_change{};
  // For tests only: makes the Nth file system call, or every call on a named path, fail with the errno it returns (see fs.h). Run installs it for the length of the run.
  fs::FaultHook fs_fault{};
  // Set by Run: `--json` was among the arguments, so a mistake in the command line is answered as JSON ({"ok": false, "exitCode", "error"}) on the normal output.
  bool json_errors = false;
  ControlTimeouts control_timeouts{};
  PeerReader control_peer{};
};

using Handler = std::function<int(const Invocation&, Context&)>;

struct Command {
  std::string route;  // "commands" or "config check": one or two words
  std::string summary;  // one sentence, no full stop
  std::vector<Arg> args;
  std::vector<Example> examples;
  std::vector<ExitMeaning> exit_codes;
  Handler run;
  // With --json this command prints agent-browser's shape ({"success", "data" or "error" and "code"}), usage mistakes included.
  bool envelope = false;
  // Other first words for a one-word route, as agent-browser has them ("goto" for "open"): not listed as commands of their own.
  std::vector<std::string> aliases = {};
  // It takes text a person typed for a page: a mistake in the command line never says a word of it back.
  bool quiet_words = false;
};

class CommandTable {
 public:
  void Add(Command command) { commands_.push_back(std::move(command)); }
  const std::vector<Command>& commands() const { return commands_; }
  const Command* Find(const std::string& route) const;
  // The first words of the routes that have two ("config", "skills"): the groups.
  std::vector<std::string> Groups() const;

 private:
  std::vector<Command> commands_;
};

// The commands of the tool as it ships.
CommandTable DefaultCommands();

// Runs one command line (the arguments after the program's name). Returns the exit code.
int Run(const std::vector<std::string>& args, const CommandTable& table, Context& context);

// ---- Pieces other files of the tool, and the tests, use ----

// The help of one command (usage, arguments, examples, exit codes), of a group of commands, and of the whole tool.
std::string CommandHelp(const Command& command);
std::string GroupHelp(const CommandTable& table, const std::string& group);
std::string TopHelp(const CommandTable& table);
// Every command as JSON (`crescent commands --json`).
std::string CommandsJson(const CommandTable& table);

// The nearest of `candidates` to `typed` by edit distance, when it is near enough to be a likely typing mistake; else empty.
std::string DidYouMean(const std::string& typed, const std::vector<std::string>& candidates);

// The folder of the shipped defaults for a program at `executable` (a path, links already resolved): <app>/Contents/MacOS/crescent finds
// <app>/Contents/Resources/defaults. Empty when `executable` is not in an app, or that folder is not there.
std::string DefaultsFolderFor(const std::string& executable, std::string* error = nullptr);

// Where Crescent's shipped defaults are for a command: `folder` is the one found from where the program lives (empty when the program is not in an app), and `error`
// is not empty when where the program lives could not be found out (its own path cannot be resolved): then nothing may be classified or changed, and the command
// fails with exit 1.
struct DefaultsLocation {
  std::string folder;
  std::string error;
};
DefaultsLocation FindDefaults(const Environment& env);

}  // namespace crescent::cli
