// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/cli/cli.h"

#include <algorithm>
#include <ostream>
#include <sstream>
#include <system_error>

#include "native/core/cli/commands.h"
#include "native/core/fs/fs.h"
#include "native/core/config/loader.h"

namespace crescent::cli {

using namespace crescent::fs;  // the file layer moved to native/core/fs (namespace crescent::fs); the tool uses it unqualified

namespace {

constexpr char kProgram[] = "crescent";

// ---- Words ----

std::vector<std::string> Words(const std::string& route) {
  std::vector<std::string> words;
  std::istringstream stream(route);
  for (std::string word; stream >> word;) words.push_back(word);
  return words;
}

std::string Pad(const std::string& text, size_t width) { return text + std::string(width > text.size() ? width - text.size() : 0, ' '); }

// "--dir <folder>", "--json", "<name>"
std::string ArgSpelling(const Arg& arg) {
  switch (arg.kind) {
    case Arg::Kind::kFlag: return (arg.short_name != '\0' ? std::string("-") + arg.short_name + ", " : std::string()) + "--" + arg.name;
    case Arg::Kind::kOption: return "--" + arg.name + " <" + arg.value + ">";
    case Arg::Kind::kPositional: return "<" + arg.name + ">" + (arg.repeatable ? "..." : "");
  }
  return arg.name;
}

std::string Usage(const Command& command) {
  std::string line = std::string(kProgram) + " " + command.route;
  for (const Arg& arg : command.args) {
    if (arg.hidden) continue;
    line += arg.required ? " " + ArgSpelling(arg) : " [" + ArgSpelling(arg) + "]";
  }
  return line;
}

// ---- Did you mean ----

size_t EditDistance(const std::string& a, const std::string& b) {
  std::vector<size_t> row(b.size() + 1);
  for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    size_t diagonal = row[0];
    row[0] = i;
    for (size_t j = 1; j <= b.size(); ++j) {
      const size_t above = row[j];
      row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
      diagonal = above;
    }
  }
  return row[b.size()];
}

// ---- JSON ----

std::string Quote(const std::string& text) { return config::JsonString(text); }

std::string ArgKindName(Arg::Kind kind) {
  switch (kind) {
    case Arg::Kind::kFlag: return "flag";
    case Arg::Kind::kOption: return "option";
    case Arg::Kind::kPositional: return "positional";
  }
  return "flag";
}

// ---- Routing ----

// A message can have words of the command line in it, which need not be UTF-8 and can hold what a terminal obeys: escaped in text (ShownName) and in JSON.
std::string QuoteTyped(const std::string& message) { return fs::EscapeJsonFormatChars(Quote(fs::DisplayName(message))); }

// A mistake in the command line, answered as JSON when --json was given (decided before anything is validated).
int JsonError(const std::string& route, int code, const std::string& message, Context& context) {
  context.out << "{\n  \"version\": 1,\n  \"command\": " << (route.empty() ? std::string("null") : Quote(route)) << ",\n  \"ok\": false,\n  \"exitCode\": " << code
              << ",\n  \"error\": " << QuoteTyped(message) << "\n}\n";
  return code;
}

// Help that was asked for goes to the normal output and the run is a success; help printed because of a mistake goes to the error output.
int ShowHelp(const std::string& text, bool asked, Context& context) {
  if (!asked && context.json_errors) return JsonError(std::string(), kExitUsage, "a command is needed; \"crescent commands --json\" lists them", context);
  (asked ? context.out : context.err) << text;
  return asked ? kExitOk : kExitUsage;
}

int UsageError(const Command& command, const std::string& message, Context& context) {
  if (context.json_errors && command.envelope) {
    context.out << "{\"success\":false,\"error\":" << QuoteTyped(message) << ",\"code\":\"bad_args\"}\n";
    return kExitUsage;
  }
  if (context.json_errors) return JsonError(command.route, kExitUsage, message, context);
  context.err << kProgram << " " << command.route << ": " << fs::ShownName(message) << "\n\n" << CommandHelp(command);
  return kExitUsage;
}

int UnknownCommand(const CommandTable& table, const std::vector<std::string>& words, Context& context) {
  std::vector<std::string> candidates;
  for (const Command& command : table.commands()) candidates.push_back(command.route);
  std::string typed;
  for (const std::string& word : words) typed += (typed.empty() ? "" : " ") + word;
  std::string guess = DidYouMean(typed, candidates);
  if (guess.empty() && words.size() == 1) {
    // One word that is near a group's name: name the group's commands.
    std::vector<std::string> groups = table.Groups();
    for (const Command& command : table.commands()) {
      if (Words(command.route).size() == 1) groups.push_back(command.route);
    }
    guess = DidYouMean(words[0], groups);
  }
  std::string message = "unknown command \"" + typed + "\".";
  if (!guess.empty()) message += " Did you mean \"" + guess + "\"?";
  if (context.json_errors) return JsonError(std::string(), kExitUnknownCommand, message, context);
  context.err << kProgram << ": " << fs::ShownName(message) << "\nRun \"" << kProgram << " --help\" to see the commands.\n";
  return kExitUnknownCommand;
}

}  // namespace

const Command* CommandTable::Find(const std::string& route) const {
  for (const Command& command : commands_) {
    if (command.route == route) return &command;
    for (const std::string& alias : command.aliases) {
      if (alias == route) return &command;
    }
  }
  return nullptr;
}

std::vector<std::string> CommandTable::Groups() const {
  std::vector<std::string> groups;
  for (const Command& command : commands_) {
    const std::vector<std::string> words = Words(command.route);
    if (words.size() > 1 && std::find(groups.begin(), groups.end(), words[0]) == groups.end()) groups.push_back(words[0]);
  }
  return groups;
}

std::string DidYouMean(const std::string& typed, const std::vector<std::string>& candidates) {
  if (typed.empty()) return std::string();
  const std::string* best = nullptr;
  size_t best_distance = 0;
  for (const std::string& candidate : candidates) {
    const size_t distance = EditDistance(typed, candidate);
    if (!best || distance < best_distance) {
      best = &candidate;
      best_distance = distance;
    }
  }
  // Near enough to be a slip of the fingers: one change for a short word, up to a third of the word for a long one, and never a whole different word.
  const size_t allowed = std::max<size_t>(1, std::min(typed.size(), best ? best->size() : 0) / 3);
  return best && best_distance <= allowed && best_distance < typed.size() ? *best : std::string();
}

std::string CommandHelp(const Command& command) {
  std::string text = std::string(kProgram) + " " + command.route + ": " + command.summary + "\n\nUsage: " + Usage(command) + "\n";
  std::vector<std::pair<std::string, std::string>> rows;
  for (const Arg& arg : command.args) {
    if (!arg.hidden) rows.emplace_back(ArgSpelling(arg), arg.summary + (arg.required ? " (required)" : ""));
  }
  rows.emplace_back("-h, --help", "Show this help and do nothing else.");
  size_t width = 0;
  for (const auto& row : rows) width = std::max(width, row.first.size());
  text += "\nArguments and options:\n";
  for (const auto& row : rows) text += "  " + Pad(row.first, width) + "  " + row.second + "\n";
  if (!command.examples.empty()) {
    text += "\nExamples:\n";
    for (const Example& example : command.examples) text += "  " + example.command + "\n      " + example.summary + "\n";
  }
  if (!command.exit_codes.empty()) {
    text += "\nExit codes:\n";
    for (const ExitMeaning& exit_code : command.exit_codes) text += "  " + std::to_string(exit_code.code) + "  " + exit_code.meaning + "\n";
  }
  return text;
}

std::string GroupHelp(const CommandTable& table, const std::string& group) {
  std::string text = std::string(kProgram) + " " + group + " <command>\n\nCommands:\n";
  size_t width = 0;
  for (const Command& command : table.commands()) {
    if (Words(command.route).size() > 1 && Words(command.route)[0] == group) width = std::max(width, command.route.size());
  }
  for (const Command& command : table.commands()) {
    if (Words(command.route).size() > 1 && Words(command.route)[0] == group) text += "  " + Pad(command.route, width) + "  " + command.summary + "\n";
  }
  text += "\nRun \"" + std::string(kProgram) + " " + group + " <command> --help\" to see one command without running it.\n";
  return text;
}

std::string TopHelp(const CommandTable& table) {
  std::string text = std::string(kProgram) + ": the command-line tool of Crescent Browser\n\nUsage: " + kProgram + " <command> [arguments]\n\nCommands:\n";
  size_t width = 0;
  for (const Command& command : table.commands()) width = std::max(width, command.route.size());
  for (const Command& command : table.commands()) text += "  " + Pad(command.route, width) + "  " + command.summary + "\n";
  text += "\nRun \"" + std::string(kProgram) + " <command> --help\" to see one command without running it, and \"" + kProgram +
          " commands --json\" for all of them as JSON.\n";
  text += "\nExit codes: 0 done, 1 a problem was found or the command could not finish, 2 the command was used wrongly, 3 no config folder or no browser reached, "
          "4 refused by the browser, 5 protocol version mismatch, 6 an act on a page was not confirmed, 127 no such command.\n";
  return text;
}

std::string CommandsJson(const CommandTable& table) {
  std::string out = "{\n  \"version\": 1,\n  \"commands\": [";
  bool first_command = true;
  for (const Command& command : table.commands()) {
    out += first_command ? "\n    {" : ",\n    {";
    first_command = false;
    out += "\n      \"route\": " + Quote(command.route) + ",\n      \"summary\": " + Quote(command.summary) + ",\n      \"usage\": " + Quote(Usage(command)) +
           ",\n      \"args\": [";
    bool first = true;
    for (const Arg& arg : command.args) {
      if (arg.hidden) continue;
      out += first ? "\n        {" : ",\n        {";
      first = false;
      out += "\"name\": " + Quote(arg.name) + ", \"kind\": " + Quote(ArgKindName(arg.kind));
      if (arg.kind == Arg::Kind::kOption) out += ", \"value\": " + Quote(arg.value);
      out += std::string(", \"required\": ") + (arg.required ? "true" : "false") + ", \"summary\": " + Quote(arg.summary) + "}";
    }
    out += first ? "]" : "\n      ]";
    out += ",\n      \"examples\": [";
    first = true;
    for (const Example& example : command.examples) {
      out += first ? "\n        {" : ",\n        {";
      first = false;
      out += "\"command\": " + Quote(example.command) + ", \"summary\": " + Quote(example.summary) + "}";
    }
    out += first ? "]" : "\n      ]";
    out += ",\n      \"exitCodes\": [";
    first = true;
    for (const ExitMeaning& exit_code : command.exit_codes) {
      out += first ? "\n        {" : ",\n        {";
      first = false;
      out += "\"code\": " + std::to_string(exit_code.code) + ", \"meaning\": " + Quote(exit_code.meaning) + "}";
    }
    out += first ? "]" : "\n      ]";
    out += "\n    }";
  }
  out += first_command ? "]\n}\n" : "\n  ]\n}\n";
  return out;
}

std::string DefaultsFolderFor(const std::string& executable, std::string* error) {
  if (executable.empty()) return std::string();
  // <app>/Contents/MacOS/<program>: the last three words of the path, by name only.
  std::vector<std::string> words;
  size_t start = 0;
  while (start <= executable.size()) {
    size_t slash = executable.find('/', start);
    if (slash == std::string::npos) slash = executable.size();
    if (slash > start) words.push_back(executable.substr(start, slash - start));
    start = slash + 1;
  }
  if (words.size() < 3 || words[words.size() - 2] != "MacOS" || words[words.size() - 3] != "Contents") return std::string();
  const size_t cut = executable.rfind("/Contents/MacOS/");
  if (cut == std::string::npos) return std::string();
  const std::string defaults = executable.substr(0, cut) + "/Contents/Resources/defaults";
  // Not there: no defaults. A folder that cannot be looked at is an error, never "not found".
  int why = 0;
  const PathKind kind = FollowedKindOf(defaults, &why);
  if (kind == PathKind::kInaccessible && error) *error = "Crescent's shipped files in " + defaults + " cannot be looked at (" + ErrnoText(why) + ").";
  return kind == PathKind::kFolder ? defaults : std::string();
}

DefaultsLocation FindDefaults(const Environment& env) {
  DefaultsLocation found;
  if (!env.defaults_folder.empty()) {
    found.folder = env.defaults_folder;
    return found;
  }
  if (env.executable.empty()) return found;
  int why = 0;
  const std::string real = Canonical(env.executable, &why);
  if (real.empty()) {
    found.error = "This program's own place (" + env.executable + ") cannot be resolved (" + ErrnoText(why) + "), so Crescent's shipped files cannot be found.";
    return found;
  }
  found.folder = DefaultsFolderFor(real, &found.error);
  return found;
}

int Run(const std::vector<std::string>& args, const CommandTable& table, Context& context) {
  context.table = &table;
  const ScopedFaults faults(&context.fs_fault);
  // "--" ends the arguments the tool reads; what follows is the command's own. --help and -h before it stop everything.
  size_t end_of_options = args.size();
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--") {
      end_of_options = i;
      break;
    }
  }
  bool help = false;
  context.json_errors = false;
  for (size_t i = 0; i < end_of_options; ++i) {
    help = help || args[i] == "--help" || args[i] == "-h";
    context.json_errors = context.json_errors || args[i] == "--json";
  }

  // The route is the leading words: up to two that do not start with a dash.
  std::vector<std::string> words;
  for (size_t i = 0; i < end_of_options && words.size() < 2 && !args[i].empty() && args[i][0] != '-'; ++i) words.push_back(args[i]);

  const Command* command = nullptr;
  size_t consumed = 0;
  if (words.size() == 2) {
    command = table.Find(words[0] + " " + words[1]);
    consumed = command ? 2 : 0;
  }
  if (!command && !words.empty()) {
    command = table.Find(words[0]);
    consumed = command ? 1 : 0;
  }

  if (!command) {
    if (words.empty()) {
      if (!help && !args.empty() && args[0] != "--") {
        if (context.json_errors) return JsonError(std::string(), kExitUsage, "unknown option \"" + args[0] + "\"", context);
        context.err << kProgram << ": unknown option \"" << fs::ShownName(args[0]) << "\"\n\n";
      }
      return ShowHelp(TopHelp(table), help, context);
    }
    const std::vector<std::string> groups = table.Groups();
    if (std::find(groups.begin(), groups.end(), words[0]) != groups.end() && words.size() == 1) {
      return ShowHelp(GroupHelp(table, words[0]), help, context);
    }
    return UnknownCommand(table, words, context);
  }

  if (help) {
    context.out << CommandHelp(*command);
    return kExitOk;
  }

  const auto unknown = [&command](const std::string& word) {
    return command->quiet_words ? std::string("an option this command does not take (it is not said back). A text that starts with a dash is written after --.")
                                : "unknown option \"" + word + "\"";
  };
  Invocation invocation;
  bool only_positionals = false;
  for (size_t i = consumed; i < args.size(); ++i) {
    const std::string& token = args[i];
    if (only_positionals) {
      invocation.positionals.push_back(token);
      continue;
    }
    if (token == "--") {
      only_positionals = true;
      continue;
    }
    if (token.size() > 1 && token[0] == '-') {
      // A one-letter flag.
      if (token.size() == 2 && token[1] != '-') {
        const Arg* flag = nullptr;
        for (const Arg& candidate : command->args) {
          if (candidate.kind == Arg::Kind::kFlag && candidate.short_name == token[1]) flag = &candidate;
        }
        if (!flag) return UsageError(*command, unknown(token), context);
        invocation.flags.insert(flag->name);
        continue;
      }
      if (token.size() < 3 || token[1] != '-') return UsageError(*command, unknown(token), context);
      const size_t equals = token.find('=');
      const std::string name = token.substr(2, equals == std::string::npos ? std::string::npos : equals - 2);
      const Arg* arg = nullptr;
      for (const Arg& candidate : command->args) {
        if (candidate.kind != Arg::Kind::kPositional && candidate.name == name) arg = &candidate;
      }
      if (!arg) return UsageError(*command, unknown("--" + name), context);
      if (arg->kind == Arg::Kind::kFlag) {
        if (equals != std::string::npos) return UsageError(*command, "--" + name + " takes no value", context);
        invocation.flags.insert(name);
        continue;
      }
      std::string value;
      if (equals != std::string::npos) {
        value = token.substr(equals + 1);
      } else if (i + 1 < args.size() && args[i + 1] != "--" && (args[i + 1].empty() || args[i + 1][0] != '-')) {
        // A word that starts with a dash is the next option, never this one's value (--opt=-value writes one that does).
        value = args[++i];
      } else {
        return UsageError(*command, "--" + name + " needs a value: " + ArgSpelling(*arg) + " (a value that starts with a dash is written --" + name + "=<value>)", context);
      }
      // A value is never dropped for a later one: a repeatable option keeps them all, any other is refused.
      const auto earlier = invocation.options.find(name);
      if (earlier == invocation.options.end()) {
        invocation.options[name] = std::move(value);
      } else if (arg->repeatable) {
        earlier->second += "," + value;
      } else {
        return UsageError(*command, "--" + name + " was given more than once", context);
      }
      continue;
    }
    invocation.positionals.push_back(token);
  }

  size_t positional_count = 0;
  bool takes_the_rest = false;  // the last positional is repeatable
  for (const Arg& arg : command->args) {
    if (arg.kind != Arg::Kind::kPositional) continue;
    ++positional_count;
    takes_the_rest = arg.repeatable;
  }
  if (!takes_the_rest && invocation.positionals.size() > positional_count) {
    return UsageError(*command,
                      command->quiet_words ? std::string("one word too many (it is not said back). Put quotes around a text of several words.")
                                           : "unexpected argument \"" + invocation.positionals[positional_count] + "\"",
                      context);
  }
  size_t next_positional = 0;
  for (const Arg& arg : command->args) {
    if (arg.kind == Arg::Kind::kPositional) {
      ++next_positional;
      if (arg.required && invocation.positionals.size() < next_positional) return UsageError(*command, "missing the required argument <" + arg.name + ">", context);
    } else if (arg.required && !(arg.kind == Arg::Kind::kFlag ? invocation.Flag(arg.name) : invocation.options.contains(arg.name))) {
      return UsageError(*command, "missing the required argument " + ArgSpelling(arg), context);
    }
  }
  return command->run(invocation, context);
}

// ---- The commands ----

int RunCommands(const Invocation& invocation, Context& context) {
  if (invocation.Flag("json")) {
    context.out << CommandsJson(*context.table);
  } else {
    context.out << TopHelp(*context.table);
  }
  return kExitOk;
}

CommandTable DefaultCommands() {
  CommandTable table;
  table.Add({"commands",
             "List every command, with its arguments and examples",
             {{"json", Arg::Kind::kFlag, "", "Print the commands as JSON, for a program to read."}},
             {{"crescent commands --json", "Every command: route, summary, arguments, examples and exit codes."}},
             {{0, "The list was printed."}, {2, "The command was used wrongly."}},
             RunCommands});
  table.Add({"commands run",
             "Run one of Crescent's commands by its id, in the running browser",
             {{"id", Arg::Kind::kPositional, "", "The command's id, such as tab.new.", true},
              {"window", Arg::Kind::kOption, "number", "Run it in this window (a number an earlier run gave) instead of the front window."},
              {"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
              {"profile", Arg::Kind::kOption, "name", "Run it in a window of this Profile, by name or directory."}},
             {{"crescent commands run tab.new", "Open a new tab in the front window."},
              {"crescent commands run url.copy_clean --json", "A command that acts on what you have open: Crescent asks you first."}},
             {{0, "The command ran."},
              {1, "The browser answered with an error (no such id or window, or the command is not available there now), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted."},
              {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
              {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
              {4, "The browser refused: a grant is missing or was denied, no script may run this command (one that closes tabs is such a command), or this Crescent cannot run it from a script."},
              {5, "The tool and the running browser speak different versions of the protocol."}},
             RunCommandsRun,
             /*envelope=*/true});
  table.Add({"theme render",
             "Render the theme templates in the running browser, to themed/out/ and to the files local/themed.toml names",
             {{"template", Arg::Kind::kPositional, "", "One template, by its file name or its output name, such as colors.css. Without it every template and every target."},
              {"check", Arg::Kind::kFlag, "", "Write nothing: say what would be written and what would be left alone."},
              {"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
              {"profile", Arg::Kind::kOption, "name", "Ask the browser through this Profile, by name or directory."}},
             {{"crescent theme render", "Render every template with the theme the browser shows, and write the targets."},
              {"crescent theme render --check", "Say what would be written, and write nothing."},
              {"crescent theme render colors.css --json", "One template and the targets that use it, as JSON."}},
             {{0, "The templates were rendered (or, with --check, would be), and no template or target is in error."},
              {1, "A template does not render, `local/themed.toml` does not read, a target was refused or could not be written, the note of what was written could not be saved, the hook is paused, the browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. A target left alone because its file was changed is not an error."},
              {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
              {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
              {4, "The browser refused: a grant is missing or was denied."},
              {5, "The tool and the running browser speak different versions of the protocol."}},
             RunThemeRender,
             /*envelope=*/true});
  table.Add({"theme look",
             "Draw a theme that need not be in use, light and dark, with sample words, and check its contrast",
             {{"id", Arg::Kind::kPositional, "", "The theme's folder name in themes/, or the name of a theme that comes with Crescent, such as afterglow.", true},
              {"out", Arg::Kind::kOption, "folder", "Write the pictures to this folder, which must be there. Without it they go to a new private folder in the temporary folder."},
              {"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
              {"profile", Arg::Kind::kOption, "name", "Ask the browser through this Profile, by name or directory."}},
             {{"crescent theme look harbor", "Draw themes/harbor/ and print where the pictures are and what each contrast check gave. Nobody's theme changes."},
              {"crescent theme look harbor --out . --json", "Write harbor-light.png and harbor-dark.png here, and print the checks as JSON."}},
             {{0, "The pictures were written, and every contrast check passed."},
              {1, "The pictures were written and a contrast check failed; or there is no such theme, it has a mistake and does not load, a picture could not be written, another look is being drawn, the browser answered with an error, its reply could not be used, or it did not answer in time."},
              {2, "The command was used wrongly (no folder can have that name, --out is no folder that is there, or it holds a file with the name of one of the pictures), or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
              {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
              {4, "The browser refused: a grant is missing or was denied."},
              {5, "The tool and the running browser speak different versions of the protocol."}},
             RunThemeLook,
             /*envelope=*/true});
  table.Add({"config check",
             "Check the config folder the way Crescent reads it, without writing anything",
             {{"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."},
              {"dir", Arg::Kind::kOption, "folder", "Check this folder (a full path) instead of the one Crescent would use."}},
             {{"crescent config check", "Check ~/.config/crescent (or where CRESCENT_CONFIG_DIR points) and say what is wrong, with line and column."},
              {"crescent config check --json --dir /tmp/crescent-test", "The same for a test folder, as JSON."}},
             {{0, "Every file loaded. Warnings are listed but do not change the code."},
              {1, "A file, a theme (your own, or the one Follow Omarchy offers), a page or `pages.toml` has an error, something in the config folder could not be looked at, or Crescent's shipped defaults were not found or could not be looked at."},
              {2, "The command was used wrongly."},
              {3, "There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read."}},
             RunConfigCheck});
  table.Add({"config reload",
             "Have the running browser read the config folder again now, and say what it made of each file",
             {{"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
              {"profile", Arg::Kind::kOption, "name", "Ask the browser through this Profile, by name or directory."}},
             {{"crescent config reload", "Read the files, and print each with its state and its problems. Crescent also reads a file by itself soon after you save it."}},
             {{0, "The files were read, and none has a mistake or a warning."},
              {1, "The files were read and one has a mistake or a warning, there is no config folder or safe mode leaves it unread, the browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request."},
              {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
              {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
              {4, "The browser refused: a grant is missing or was denied."},
              {5, "The tool and the running browser speak different versions of the protocol."}},
             RunConfigReload,
             /*envelope=*/true});
  const Arg history_json = {"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."};
  const Arg history_data = {"user-data-dir", Arg::Kind::kOption, "path", "Use the history in this data folder (a full path)."};
  const ExitMeaning history_usage = {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR or CRESCENT_CONTROL_ENDPOINT holds something that cannot be used."};
  const ExitMeaning history_folder = {3, "There is no config folder or no data folder: none could be chosen."};
  table.Add({"config history",
             "List the changes of the config folder that Crescent recorded, the newest first",
             {{"days", Arg::Kind::kOption, "n", "Only the changes of the last n days."}, history_json, history_data},
             {{"crescent config history", "Every change that is kept: its number, when, who made it as far as Crescent can tell, the files, and what of them was not kept."},
              {"crescent config history --days 2 --json", "The changes of the last two days, as JSON."}},
             {{0, "The list was printed; it may be empty."},
              {1, "There is no history yet, it is damaged or cannot be read, a later version of Crescent wrote it, or it is of another config folder."},
              history_usage,
              history_folder},
             RunConfigHistory});
  table.Add({"config diff",
             "Show what one change did to each of its files",
             {{"n", Arg::Kind::kPositional, "", "The number of the change, as config history lists it.", /*required=*/true}, history_json, history_data},
             {{"crescent config diff 12", "The files of change 12, each with a unified diff. Control characters are written \\xNN."},
              {"crescent config diff 12 --json", "The same as JSON, with the texts as they are."}},
             {{0, "The change was shown. A version that was not kept, or not any more, is named with the reason."},
              {1, "There is no such change, a version could not be read, or the history cannot be used (see config history)."},
              history_usage,
              history_folder},
             RunConfigDiff});
  table.Add({"config restore",
             "Put one data file of the config folder back as it was before a change, while Crescent is closed",
             {{"file", Arg::Kind::kPositional, "", "The file, by its path in the config folder, such as rules.toml.", /*required=*/true},
              {"before", Arg::Kind::kOption, "n", "The number of the change, as config history lists it.", /*required=*/true},
              history_json,
              history_data},
             {{"crescent config restore rules.toml --before 12", "Put rules.toml back as it was before change 12, and say where the file that was there is now."}},
             {{0, "The file is as it was then, or was already."},
              {1, "The file was left as it is, with the reason: it is code (its old text is printed) or a mod, there was no such file then, that version was not kept, what is there now could not be recorded, "
                  "Crescent is open or it cannot be told that it is not, there is no such change, or the history cannot be used (see config history)."},
              history_usage,
              {3, "There is no config folder or no data folder: none could be chosen, or the config folder does not exist or cannot be read."}},
             RunConfigRestore});
  table.Add({"mods validate",
             "Check a mod's folder the way Crescent checks it, without writing anything",
             {{"folder", Arg::Kind::kPositional, "", "The mod's folder.", /*required=*/true},
              {"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."}},
             {{"crescent mods validate ~/.config/crescent/mods/alex.pomodoro", "Check the mod and say what is wrong, with the key, and what it asks to be allowed."},
              {"crescent mods validate ./alex.pomodoro --json", "The same for a folder you are still writing, as JSON."}},
             {{0, "The mod passes every check. Warnings are listed but do not change the code."},
              {1, "The mod has an error, needs a newer Crescent, or its folder could not be read."},
              {2, "The command was used wrongly."}},
             RunModsValidate});
  table.Add({"mods list",
             "List the mods in the config folder and whether each one can be loaded",
             {{"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."},
              {"dir", Arg::Kind::kOption, "folder", "Look in this config folder (a full path) instead of the one Crescent would use."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path) which mods are on."},
              {"profile", Arg::Kind::kOption, "name", "Ask about this Profile, by name or directory."}},
             {{"crescent mods list", "Every mod in ~/.config/crescent/mods, with its name, version, and the first problem if it has one."}},
             {{0, "The mods were listed."},
              {1, "Something in mods/ could not be looked at."},
              {2, "The command was used wrongly."},
              {3, "There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read."}},
             RunModsList});
  const std::vector<Arg> mods_browser = {{"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
                                         {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
                                         {"profile", Arg::Kind::kOption, "name", "Ask the browser through this Profile, by name or directory."}};
  const auto with = [&mods_browser](Arg first) {
    std::vector<Arg> args = {std::move(first)};
    args.insert(args.end(), mods_browser.begin(), mods_browser.end());
    return args;
  };
  const std::vector<ExitMeaning> mods_exits = {
      {0, "The mod waits for a person to review it in Crescent."},
      {1, "The browser answered with an error (the folder or the repository is not a mod that can be taken, or it could not be fetched), or did not answer."},
      {2, "The command was used wrongly."},
      {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
      {4, "The browser refused: a grant is missing or was denied."},
      {5, "The tool and the running browser speak different versions of the protocol."}};
  table.Add({"mods add",
             "Put a mod from a folder or a git address where a person reviews it; it is not installed until they do",
             with({"source", Arg::Kind::kPositional, "", "A mod's folder, or the https address of a git repository that holds one mod at its top.", /*required=*/true}),
             {{"crescent mods add ~/Downloads/alex.pomodoro", "The browser copies the folder into quarantine."},
              {"crescent mods add https://example.org/alex/pomodoro", "The same from a git repository (a shallow clone; no password is ever asked for)."}},
             mods_exits,
             RunModsAdd,
             /*envelope=*/true});
  table.Add({"mods update",
             "Fetch a mod again from where it came from, for a person to review",
             with({"id", Arg::Kind::kPositional, "", "The mod's id.", /*required=*/true}),
             {{"crescent mods update alex.pomodoro", "Fetch the newest version of a mod that was added from a folder or an address."}},
             mods_exits,
             RunModsUpdate,
             /*envelope=*/true});
  table.Add({"mods new",
             "Make a small working mod, switched off, to start from",
             {{"id", Arg::Kind::kPositional, "", "The mod's id: <user>.<name>, each of 1 to 32 letters, digits and \"-\".", /*required=*/true},
              {"kind", Arg::Kind::kOption, "kind", "What it fills: panel (the default), sidebar_widget, start_page or page."},
              {"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."},
              {"dir", Arg::Kind::kOption, "folder", "Make it in this config folder (a full path) instead of the one Crescent would use."}},
             {{"crescent mods new alex.pomodoro", "Make mods/alex.pomodoro with a side panel that passes `mods validate`."},
              {"crescent mods new alex.clock --kind start_page", "A start page instead."}},
             {{0, "The folder was made."},
              {1, "Nothing was made: the id is not allowed, the folder is already there, or it could not be written."},
              {2, "The command was used wrongly, or --kind is not one of the four."},
              {3, "There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read."}},
             RunModsNew});
  table.Add({"mods remove",
             "Move a mod's folder to config-backups/; Crescent then unloads the mod and deletes what it saved",
             {{"id", Arg::Kind::kPositional, "", "The mod's id, the name of its folder in mods/.", /*required=*/true},
              {"yes", Arg::Kind::kFlag, "", "Do it. Without this nothing is moved, and the tool says what would go."},
              {"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."},
              {"dir", Arg::Kind::kOption, "folder", "Look in this config folder (a full path) instead of the one Crescent would use."}},
             {{"crescent mods remove alex.pomodoro --yes", "Move mods/alex.pomodoro to config-backups/. What the mod saved in Crescent goes too, and does not come back."}},
             {{0, "The folder was moved."},
              {1, "Nothing was moved: --yes was not given, there is no such mod, what is there is a link or a file, or it could not be moved."},
              {2, "The command was used wrongly."},
              {3, "There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read."}},
             RunModsRemove});
  table.Add({"skills install",
             "Link Crescent's skills into the folders your coding agents read",
             SkillsArgs(/*dry_run=*/true, /*makes_folders=*/true),
             {{"crescent skills install", "Link the skills for every agent whose folder (~/.claude, ~/.codex, ...) already exists."},
              {"crescent skills install --agent codex --dry-run", "Show what linking for Codex would do, and do nothing."}},
             {{0, "Every skill is linked, or was already."},
              {1, "Something was not done: a link could not be made, something of yours is already under a skill's name (it is left alone and listed), an old Crescent link was found (it is listed, never removed), an agent's folder or an entry in it could not be used or read, a new link could not be read back (it is taken away again), or this program's own place could not be found out, or Crescent's skills were not found or could not all be read."},
              {2, "The command was used wrongly."}},
             RunSkillsInstall});
  table.Add({"skills status",
             "Show which of Crescent's skills each agent has",
             SkillsArgs(/*dry_run=*/false, /*makes_folders=*/false),
             {{"crescent skills status --json", "Every agent and every skill, with its state, as JSON."}},
             {{0, "The state was printed. Something of yours under a skill's name, and old Crescent links, are listed and do not change the code."},
              {1, "Something could not be looked at, or Crescent's skills were not found: this program's own place, Crescent's skills, an agent's folder, or an entry in it. Nothing is classified then."},
              {2, "The command was used wrongly."}},
             RunSkillsStatus});
  table.Add({"skills remove",
             "Remove the links that skills install made; nothing else",
             SkillsArgs(/*dry_run=*/true, /*makes_folders=*/false),
             {{"crescent skills remove --all", "Remove Crescent's links from every agent's folder."},
              {"crescent skills remove --dry-run", "Show what would be removed."}},
             {{0, "Every link of Crescent's was removed. Anything else is left alone."},
              {1, "Something was not done: a link could not be removed or read, an old Crescent link is still there (it is listed with a line to remove it by hand), an agent's folder or an entry in it could not be used or read, or this program's own place could not be found out, or Crescent's skills were not found or could not all be read."},
              {2, "The command was used wrongly."}},
             RunSkillsRemove});
  table.Add({"status",
             "Say whether Crescent is running and what it answers",
             {{"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."},
              {"profile", Arg::Kind::kOption, "name", "Ask about this Profile, by name or directory."}},
             {{"crescent status", "The browser of the app this tool is in."},
              {"crescent status --json --user-data-dir /tmp/crescent-test", "The browser of a test data folder, as JSON."}},
             {{0, "The browser answered."},
              {1, "The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted."},
              {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
              {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
              {4, "The browser refused: a grant is missing or was denied, or no script may do this."},
              {5, "The tool and the running browser speak different versions of the protocol."}},
             RunStatus,
             /*envelope=*/true});
  table.Add({"instances",
             "List the running copies of Crescent",
             {{"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."}},
             {{"crescent instances --json", "Every running copy with its process id and data folder."}},
             {{0, "The list was printed; it may be empty."}, {2, "The command was used wrongly."}, {3, "The run folder is not safe to use or cannot be listed."}},
             RunInstances,
             /*envelope=*/true});

  // The read verbs: each has --json, --user-data-dir and --profile after its own arguments, and the same codes.
  const auto add_read = [&table](const char* route, const char* summary, std::vector<Arg> args, std::vector<Example> examples, const char* failed, Handler run) {
    args.push_back({"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."});
    args.push_back({"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."});
    args.push_back({"profile", Arg::Kind::kOption, "name", "Ask about this Profile, by name or directory."});
    table.Add({route,
               summary,
               std::move(args),
               std::move(examples),
               {{0, "The list was printed; it may be empty."},
                {1, failed},
                {2, "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used."},
                {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
                {4, "The browser refused: a grant is missing or was denied, or no script may do this."},
                {5, "The tool and the running browser speak different versions of the protocol."}},
               run,
               /*envelope=*/true});
  };
  const char* const unanswered =
      "The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request.";
  const char* const unmatched =
      "The browser answered with an error (no such Space or folder, a name that two of them have, or no window), its reply could not be used, it did not answer "
      "in time, or it closed the connection after it got the request.";
  const Arg space{"space", Arg::Kind::kOption, "space", "Only this Space: its name, its id or \"active\"."};
  const Arg urls{"urls", Arg::Kind::kFlag, "", "Ask Crescent for the addresses and titles. It asks you when you have not allowed that."};
  add_read("tabs list", "List the tabs of the running browser's windows",
       {space,
        {"today", Arg::Kind::kFlag, "", "Only Today tabs."},
        {"pinned", Arg::Kind::kFlag, "", "Only pinned tabs and Favorites."},
        {"older-than", Arg::Kind::kOption, "age", "Only tabs last viewed longer ago than this: 7d, 12h or 30m."},
        urls},
       {{"crescent tabs list", "Every tab of the Profile, with its Space and folder."},
        {"crescent tabs list --today --older-than 7d --json", "Today tabs nobody has looked at for a week, as JSON."}},
       unmatched, RunTabsList);
  add_read("spaces list", "List the Spaces", {},
       {{"crescent spaces list", "Each Space, and the windows that show it."}}, unanswered, RunSpacesList);
  add_read("pins list", "List pins and Favorites",
       {space, {"folder", Arg::Kind::kOption, "folder", "Only this folder and what it holds: its path, such as Code/Reviews, or its id."}, urls},
       {{"crescent pins list --space active", "The Favorites and the pins of the Space you see."},
        {"crescent pins list --folder Code/Reviews --urls --json", "One folder's pins with their addresses, as JSON."}},
       unmatched, RunPinsList);
  add_read("folders list", "List the folders of the sidebar", {space}, {{"crescent folders list", "Each Space's folders, as a tree."}}, unmatched, RunFoldersList);
  add_read("commands list", "List every command of Crescent's own, with whether a script may run it", {},
       {{"crescent commands list", "Each command's id for commands run, and what a script needs to run it: safe is nothing, ask is your permission, never is refused. Your entries of commands.jsonc and the commands of mods are not in it."}}, unanswered,
       RunCommandsList);
  add_read("mode list", "List your modes, and say which one is on", {}, {{"crescent mode list --json", "Every mode with its title, as JSON."}}, unanswered, RunModeList);
  add_read("log", "Show what scripts have done", {}, {{"crescent log --json", "The recent lines of the script log, as JSON."}}, unanswered, RunLog);

  // The actions: each has --json, --user-data-dir and --profile after its own arguments.
  const auto add_action = [&table](const char* route, const char* summary, std::vector<Arg> args, std::vector<Example> examples, const char* done,
                                   const char* failed, const char* wrong, Handler run, std::vector<std::string> aliases = {}, bool page_act = false,
                                   bool quiet_words = false) {
    args.push_back({"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."});
    args.push_back({"user-data-dir", Arg::Kind::kOption, "path", "Ask the browser of this data folder (a full path)."});
    args.push_back({"profile", Arg::Kind::kOption, "name", "Act in this Profile, by name or directory."});
    std::vector<ExitMeaning> exits = {
        {0, done},
        {1, failed},
        {2, wrong},
        {3, "No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first."},
        {4, "The browser refused: a grant is missing or was denied, or no script may do this."},
        {5, "The tool and the running browser speak different versions of the protocol."}};
    if (page_act) exits.push_back({control::kExitNotConfirmed, "Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again."});
    table.Add({route, summary, std::move(args), std::move(examples), std::move(exits), run, /*envelope=*/true, std::move(aliases), /*quiet_words=*/page_act || quiet_words});
  };
  const char* const wrong_use = "The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used.";
  const Arg ids{"id", Arg::Kind::kPositional, "", "The tabs: each an id from `tabs list`, its first 8 characters or more, \"active\", or a session's t1.", true, false, true};
  const char* const some_tabs_failed =
      "Nothing was done to any tab (an id names none or more than one, or there is no window), something was refused, the reply could not be used, it did not "
      "answer in time, or it closed the connection after it got the request, so it may have acted.";
  const char* const close_failed =
      "Nothing was done to any tab (an id names none or more than one, there is no window, a tab is in a split view, or a tab group would be left with no tab), something was refused, the "
      "reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted.";
  add_action("tabs open", "Open an http or https address in a new Today tab",
             {{"url", Arg::Kind::kPositional, "", "The address, written in full, such as https://example.com/.", true},
              {"space", Arg::Kind::kOption, "space", "Put it in this Space: its name, its id or \"active\"."},
              {"background", Arg::Kind::kFlag, "", "Do not select the tab."},
              {"window", Arg::Kind::kOption, "number|new", "Open it in this window, or in a new one, instead of the front window."}},
             {{"crescent tabs open https://example.com/", "A new tab in the front window."},
              {"crescent tabs open https://example.com/ --space Work --background --json", "A tab in the Space Work, not selected."}},
             "The tab was opened.",
             "The browser answered with an error (no such Space or window), its reply could not be used, it did not answer in time, or it closed the connection "
             "after it got the request, so it may have acted.",
             "The command was used wrongly or the address is not http or https, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds "
             "something that cannot be used.",
             RunTabsOpen);
  const Arg of_session{"session", Arg::Kind::kOption, "name", "The script session whose tab ids (t1, t2) may be given; \"default\" without it."};
  add_action("tabs close", "Do to tabs what Cmd+W does: a Today tab goes to the Archive; a pin, a tab in a split view, or a tab whose page asks before it is left, is left open", {ids, of_session},
             {{"crescent tabs close active", "Close the tab you see."}, {"crescent tabs close 0f3a9c2e 77b1d0aa --json", "Two tabs, by their ids."}},
             "Each tab was closed, or left open with the reason (a page that asks before it is left is never waited for).", close_failed, wrong_use, RunTabsClose);
  add_action("tabs archive", "Send Today tabs to the Archive; a pin, a Favorite or a tab in a split view is refused", {ids, of_session},
             {{"crescent tabs archive 0f3a9c2e 77b1d0aa", "Two Today tabs, or neither if one of them is a pin."}},
             "Each tab was archived, or left open with the reason.",
             "Nothing was done to any tab (an id names none or more than one, or a pin, a Favorite, a tab in a split view or the last tab of a tab group), something was "
             "refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted.",
             wrong_use, RunTabsArchive);
  add_action("tabs mute", "Mute tabs, or unmute them with --off", {ids, {"off", Arg::Kind::kFlag, "", "Unmute them."}, of_session},
             {{"crescent tabs mute active", "Mute the tab you see."}, {"crescent tabs mute 0f3a9c2e --off", "Unmute one tab."}},
             "Each tab was muted or unmuted.", some_tabs_failed, wrong_use, RunTabsMute);
  add_action("spaces new", "Make a Space",
             {{"name", Arg::Kind::kPositional, "", "The Space's name, 1 to 256 characters.", true},
              {"switch", Arg::Kind::kFlag, "", "Show it in the front window."}},
             {{"crescent spaces new Trips", "A new Space; the window keeps the one it shows."}, {"crescent spaces new Trips --switch", "A new Space, shown."}},
             "The Space was made.",
             "The browser answered with an error (a name it cannot take, or no room for another Space), the Space was made and the window could not show it, the "
             "reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted.",
             wrong_use, RunSpacesNew);
  add_action("spaces switch", "Show a Space in a window",
             {{"space", Arg::Kind::kPositional, "", "The Space: its name, its id or \"active\".", true},
              {"window", Arg::Kind::kOption, "number", "Show it in this window instead of the front window."}},
             {{"crescent spaces switch Work", "The front window shows the Space Work."}},
             "The window shows the Space.",
             "The browser answered with an error (no such Space or window, a name that two Spaces have, or a window that cannot change Spaces), its reply could "
             "not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted.",
             wrong_use, RunSpacesSwitch);

  const char* const mode_failed =
      "The browser answered with an error (no such mode, its file does not read, or Crescent is in safe mode), its reply could not be used, it did not answer in time, or it closed the "
      "connection after it got the request, so it may have acted.";
  add_action("mode set", "Turn a mode on, in place of the one that is on",
             {{"mode", Arg::Kind::kPositional, "", "The mode: the name of its file in modes/, without .toml. The word off turns modes off.", true}},
             {{"crescent mode set focus", "Turn on modes/focus.toml for the whole browser."}},
             "The mode is on, or was already.", mode_failed, wrong_use, RunModeSet);
  add_action("mode off", "Turn off the mode that is on", {}, {{"crescent mode off", "Your own settings, rules and widgets are back."}}, "No mode is on.",
             "The browser answered with an error (Crescent is in safe mode), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may "
             "have acted.",
             wrong_use, RunModeOff);

  const char* const move_failed =
      "Nothing was done (an id or a name stands for none or for more than one, or there is no window), something was refused, the reply could not be used, it did "
      "not answer in time, or it closed the connection after it got the request, so it may have acted.";
  const char* const wrong_move =
      "The command was used wrongly or names a thing it does not move (a Favorite, a split pane, a tab of a tab group or a Live Folder's item), or "
      "CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used.";
  const char* const add_failed =
      "The browser answered with an error (no such Space or folder, a name it cannot take, a limit, or no window), its reply could not be used, it did not answer "
      "in time, or it closed the connection after it got the request, so it may have acted.";
  const Arg into{"folder", Arg::Kind::kOption, "folder", "A folder of that Space: its path, such as Code/Reviews, or its id."};
  add_action("tabs move", "Move tabs to a Space, or into one of its folders as pins",
             {ids,
              {"space", Arg::Kind::kOption, "space", "The Space to move them to: its name, its id or \"active\".", true},
              into,
              {"pin", Arg::Kind::kFlag, "", "Pin them there."},
              of_session},
             {{"crescent tabs move active --space Home", "The tab you see goes to the Space Home."},
              {"crescent tabs move 0f3a9c2e 77b1d0aa --space Work --folder Code/Reviews", "Two tabs become pins of one folder."}},
             "Each tab was moved, or was there already.", move_failed, wrong_move, RunTabsMove);
  add_action("pins add", "Add a pin that is not loaded",
             {{"url", Arg::Kind::kPositional, "", "The address, written in full, such as https://example.com/.", true},
              {"space", Arg::Kind::kOption, "space", "Put it in this Space: its name, its id or \"active\"."},
              into,
              {"name", Arg::Kind::kOption, "name", "Call the pin this, instead of the page's title."},
              {"favorite", Arg::Kind::kFlag, "", "Make it a Favorite, which is in every Space."}},
             {{"crescent pins add https://example.com/", "A pin in the Space you see."},
              {"crescent pins add https://example.com/ --folder Code/Reviews --name Reviews", "A named pin in a folder."}},
             "The pin was added.", add_failed,
             "The command was used wrongly or the address is not http or https, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds "
             "something that cannot be used.",
             RunPinsAdd);
  add_action("pins move", "Move a pin to another Space or folder",
             {{"id", Arg::Kind::kPositional, "", "The pin: its id from `pins list`, its first 8 characters or more, or \"active\".", true},
              {"space", Arg::Kind::kOption, "space", "The Space to move it to: its name, its id or \"active\"."},
              {"folder", Arg::Kind::kOption, "folder", "The folder to put it in: its path or id. Without one, or with \"\", the top of the Space."}},
             {{"crescent pins move 0f3a9c2e --folder Code/Reviews", "Into a folder of its Space."},
              {"crescent pins move 0f3a9c2e --space Home", "To the top of the Space Home."}},
             "The pin was moved, or was there already.", move_failed,
             "The command was used wrongly or names a thing it does not move (a tab that is no pin, a Favorite, a split pane or a Live Folder's item), or "
             "CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used.",
             RunPinsMove);
  add_action("pin", "Pin an open tab, into a folder when asked",
             {{"tab", Arg::Kind::kPositional, "", "The tab: its id from `tabs list`, its first 8 characters or more, \"active\", or a session's t1. The session's active tab without it."},
              {"folder", Arg::Kind::kOption, "folder", "A folder of the tab's Space: its path or id."},
              of_session},
             {{"crescent pin active", "Pin the tab you see."}, {"crescent pin 0f3a9c2e --folder Code/Reviews", "Pin a tab into a folder."}},
             "The tab was pinned, or was a pin already.", move_failed,
             "The command was used wrongly or asks what it does not do (to pin a split pane or a tab of a tab group, or to put a pin or a Favorite in a folder), "
             "or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used.",
             RunPin);
  add_action("folders new", "Make a folder in the sidebar",
             {{"name", Arg::Kind::kPositional, "", "The folder's name, 1 to 256 characters.", true},
              {"space", Arg::Kind::kOption, "space", "Make it in this Space: its name, its id or \"active\"."},
              {"parent", Arg::Kind::kOption, "folder", "Make it inside this folder: its path or id."}},
             {{"crescent folders new Reading", "A folder in the Space you see."},
              {"crescent folders new Later --parent Reading", "A folder inside another."}},
             "The folder was made.", add_failed, wrong_use, RunFoldersNew);
  add_action("folders move", "Move a folder into another, or to the top of its Space",
             {{"folder", Arg::Kind::kPositional, "", "The folder: its path or id.", true},
              {"parent", Arg::Kind::kOption, "folder", "The folder to put it in, of the same Space: its path or id, or \"\" for the top.", true}},
             {{"crescent folders move Later --parent Reading", "The folder Later goes into Reading."},
              {"crescent folders move Reading/Later --parent \"\"", "Back to the top of its Space."}},
             "The folder was moved, or was there already.",
             "The browser answered with an error (no such folder, a name that two have, or folders too deep), its reply could not be used, it did not answer in "
             "time, or it closed the connection after it got the request, so it may have acted.",
             "The command was used wrongly, or puts a folder into itself, into one it holds or into another Space, or CRESCENT_USER_DATA_DIR, "
             "CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used.",
             RunFoldersMove);

  // ---- Page sessions, in agent-browser's words ----
  const Arg session{"session", Arg::Kind::kOption, "name", "The script session to use; \"default\" without it."};
  const char* const page_failed =
      "The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did "
      "not answer in time, or it closed the connection after it got the request, so it may have acted.";
  const auto add_page = [&](const char* route, const char* summary, std::vector<Arg> args, std::vector<Example> examples, const char* done, Handler run,
                            std::vector<std::string> aliases = {}) {
    args.push_back(session);
    add_action(route, summary, std::move(args), std::move(examples), done, page_failed, wrong_use, std::move(run), std::move(aliases));
  };
  const Arg focus{"focus", Arg::Kind::kFlag, "", "Show the tab. Without it a script's tabs stay behind yours."};
  const Arg isolated{"isolated", Arg::Kind::kFlag, "",
                     "Start a throwaway session: a window of its own with no cookie, sign-in or extension of yours, where no site is asked about, `eval` runs, and nothing is kept. "
                     "The next commands find it by --session."};
  add_page("open", "Show an address in the session's tab, opening one when it has none",
           {{"url", Arg::Kind::kPositional, "", "The address; \"example.com\" means https://example.com.", true}, focus, isolated},
           {{"crescent open example.com", "The session's tab, or a new one behind yours, loads the page."},
            {"crescent open --isolated http://localhost:3000 --session check", "A throwaway session called check. `crescent close --session check` ends it."}}, "The page loaded, or is still loading.", RunOpen, {"goto", "navigate"});
  add_page("back", "Go back in the session's tab", {}, {{"crescent back", "The page before. Crescent asks you about the site first."}},
           "The page loaded, or is still loading.", RunBack);
  add_page("forward", "Go forward in the session's tab", {}, {{"crescent forward", "The page after."}}, "The page loaded, or is still loading.", RunForward);
  add_page("reload", "Reload the session's tab", {}, {{"crescent reload", "Load the page again."}}, "The page loaded, or is still loading.", RunReload);
  add_page("close", "End the session", {{"tabs", Arg::Kind::kFlag, "", "Also close the tabs the session opened. Tabs you handed over stay, and so does any pin, any tab in a split view and any tab whose page asks before it is left."}},
           {{"crescent close", "The session ends and its tabs stay open; a throwaway session goes with its window."}, {"crescent close --tabs", "The tabs it opened go to the Archive too."}},
           "The session ended, or there was none.", RunClose);
  add_page("tab", "List the session's tabs, or make one active", {{"tab", Arg::Kind::kPositional, "", "A tab's id, such as t2, or its label."}},
           {{"crescent tab", "The session's tabs."}, {"crescent tab docs", "The tab labelled docs is the one the next commands use."}},
           "The list was printed, or the tab is active.", RunTab);
  add_page("tab new", "Open a new tab of the session",
           {{"url", Arg::Kind::kPositional, "", "The address; a blank page without it."},
            {"label", Arg::Kind::kOption, "label", "A name for the tab: a letter, then letters, digits, - and _."},
            focus, isolated},
           {{"crescent tab new example.com --label docs", "A second tab of the session, called docs."}}, "The tab was opened.", RunTabNew);
  add_page("tab close", "Close a tab of the session; a pin, a tab in a split view or a page that asks before it is left is refused", {{"tab", Arg::Kind::kPositional, "", "A tab's id or label; the active tab without it."}},
           {{"crescent tab close t2", "A tab the session opened. One you handed over is asked for first."}},
           "The tab was closed.", RunTabClose);
  add_page("tab adopt", "Ask to use a tab you have open",
           {{"id", Arg::Kind::kPositional, "", "The tab: its id from `tabs list`, its first 8 characters or more, or \"active\".", true}},
           {{"crescent tab adopt active", "Crescent asks you whether the script may use the tab you see."}}, "The session has the tab.", RunTabAdopt);

  // ---- Reading the page, in agent-browser's words ----
  const char* const read_done = "It was read.";
  const char* const read_failed =
      "The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, "
      "or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed.";
  const auto add_page_read = [&](const char* route, const char* summary, std::vector<Arg> args, std::vector<Example> examples, const char* done, Handler run) {
    args.push_back(session);
    add_action(route, summary, std::move(args), std::move(examples), done, read_failed, wrong_use, std::move(run));
  };
  const Arg element{"selector", Arg::Kind::kPositional, "", "A CSS selector, or a ref such as @e3 from `snapshot`.", true};
  const Example ref_example{"crescent get text @e3", "The text of the element the last snapshot called e3."};
  add_page_read("snapshot", "Show the page as a tree, with refs for what a script may act on",
           {{"interactive", Arg::Kind::kFlag, "", "Only what a script may act on, one to a line.", false, false, false, 'i'}},
           {{"crescent snapshot", "The page as a tree. Crescent asks you about the site first."}, {"crescent snapshot -i", "Only its links, buttons and fields, as @e1, @e2 …"}},
           "The tree was printed.", RunSnapshot);
  add_page_read("get text", "Read an element's text", {element}, {{"crescent get text h1", "The text of the first h1."}, ref_example}, read_done, RunGetText);
  // Not asked of any browser, so no other code comes.
  table.Add({"get html", "Not in this version of Crescent: it answers `unsupported`",
             {{"selector", Arg::Kind::kPositional, "", "Not used: the command is not in this version.", false}, session,
              {"json", Arg::Kind::kFlag, "", "Print one line of JSON: success, then data or error and code."},
              {"user-data-dir", Arg::Kind::kOption, "path", "Not used."},
              {"profile", Arg::Kind::kOption, "name", "Not used."}},
             {{"crescent get html", "Says that it is not in this version."}},
             {{1, "Always: the command is not in this version. The tool says so (`unsupported`), and asks no browser."}, {2, "The command was used wrongly."}}, RunGetHtml, /*envelope=*/true});
  add_page_read("get value", "Read a field's value; a field that holds a secret gives none", {element}, {{"crescent get value \"input[name=q]\"", "What is typed in the search field."}},
           read_done, RunGetValue);
  add_page_read("get attr", "Read an element's attribute",
           {element, {"name", Arg::Kind::kPositional, "", "The attribute: letters, digits, - _ . and :.", true}}, {{"crescent get attr a href", "Where the first link goes."}},
           read_done, RunGetAttr);
  add_page_read("get title", "Read the page's title", {}, {{"crescent get title", "The tab's title."}}, read_done, RunGetTitle);
  add_page_read("get url", "Read the page's address", {}, {{"crescent get url", "The tab's address."}}, read_done, RunGetUrl);
  add_page_read("get count", "Count the elements a CSS selector matches", {{"selector", Arg::Kind::kPositional, "", "A CSS selector.", true}},
           {{"crescent get count \"li.item\"", "How many list items there are."}}, read_done, RunGetCount);
  add_page_read("get box", "Read where an element is, in pixels from the page's corner", {element}, {{"crescent get box @e2", "x, y, width and height."}}, read_done, RunGetBox);
  add_page_read("is visible", "Say whether an element is visible; false when there is none", {element}, {{"crescent is visible \"#banner\"", "true or false."}},
           read_done, RunIsVisible);
  add_page_read("is enabled", "Say whether an element is enabled", {element}, {{"crescent is enabled @e5", "true or false."}}, read_done, RunIsEnabled);
  add_page_read("is checked", "Say whether a box is ticked", {element}, {{"crescent is checked \"#agree\"", "true or false."}}, read_done, RunIsChecked);
  add_page_read("wait", "Wait for an element, a time, some text, an address or a load state",
           {{"for", Arg::Kind::kPositional, "", "An element (a CSS selector or a ref) to show, or a number of milliseconds to wait."},
            {"text", Arg::Kind::kOption, "text", "Wait until the page shows this text."},
            {"url", Arg::Kind::kOption, "pattern", "Wait until the tab's address matches: ** is any run, * a run with no /."},
            {"load", Arg::Kind::kOption, "state", "Wait for load or domcontentloaded. networkidle is not in this version."},
            {"timeout", Arg::Kind::kOption, "ms", "Give up after this many milliseconds (at most 60000); 25000 without it."}},
           {{"crescent wait \"#results\"", "Until the element shows."}, {"crescent wait 500", "Half a second."}, {"crescent wait --text Done", "Until the page says Done."},
            {"crescent wait --load load", "Until the page has loaded."}},
           "What was waited for happened.", RunWait);

  {
    std::vector<Arg> args = {{"script", Arg::Kind::kPositional, "", "The JavaScript, at most 256 KiB. A promise it ends with is waited for. One that starts with a dash goes after --.", true}, session};
    add_action("eval", "Run JavaScript in the page of a throwaway session", std::move(args),
               {{"crescent eval \"document.title\"", "The title, as JSON. The session was started with --isolated."}}, "It ran, and what it gave was printed as JSON.",
               "The browser answered with an error (the script threw, took more than ten seconds, or gave more than 1 MiB or something JSON does not have; the tab went elsewhere; no tab in "
               "the session), its reply could not be used, it did not answer in time, or it closed the connection. What the script did until then is not undone.",
               wrong_use, RunEval, {}, /*page_act=*/false, /*quiet_words=*/true);
  }

  add_action("screenshot", "Take a picture of the page and write it to a new PNG file",
             {{"path", Arg::Kind::kPositional, "", "The file to write. Its folder is there and the file is not: nothing is written over. Without it, a new file in your temporary folder."},
              {"full", Arg::Kind::kFlag, "", "The whole page, not only what its view shows."},
              session},
             {{"crescent screenshot", "Prints where the picture is. Crescent asks you about the site first."}, {"crescent screenshot page.png --full", "The whole page, in page.png of this folder."}},
             "The picture was written, and its full path printed.",
             "The browser answered with an error (no tab in the session, a page that went away, a picture too large to give), its reply could not be used, it did not answer in time, it closed the "
             "connection, or the file could not be written. No other file was changed.",
             "The command was used wrongly, something is at that path already, its folder is not there or cannot be used, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE "
             "holds something that cannot be used.",
             RunScreenshot);

  // ---- Recording ----
  const char* const record_failed =
      "The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it "
      "did not answer in time, or it closed the connection after it got the request, so it may have acted.";
  const char* const video_failed =
      "The browser answered with an error (no such recording of a script's, or another video is being made), its reply could not be used, it did not answer in time, or the file could not be written. "
      "The recording is kept for seven days: `crescent record list`.";
  const char* const wrong_video =
      "The command was used wrongly, something is at that path already, its folder is not there or cannot be used, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds "
      "something that cannot be used.";
  const std::vector<Arg> look = {{"background", Arg::Kind::kOption, "name", "Show the page as a window on a background: dawn, dusk, night or paper. Without it the page fills the video."},
                                 {"margin", Arg::Kind::kOption, "size", "How much of the background shows around the window: narrow, medium or wide. Medium without it."},
                                 {"title", Arg::Kind::kOption, "text", "What the window's title bar says; nothing without it."},
                                 {"no-bar", Arg::Kind::kFlag, "", "The window has no title bar."},
                                 {"no-zoom", Arg::Kind::kFlag, "", "Do not move closer to what is used."},
                                 {"no-captions", Arg::Kind::kFlag, "", "Do not show the names of moments."}};
  add_action("record start", "Film pages into a video, with what is done in them",
             {{"window", Arg::Kind::kFlag, "", "Film what you see in Crescent's window. Without it the film goes with the pages that a script or another tool works in, also behind your tab."},
              {"longest", Arg::Kind::kOption, "seconds", "End by itself after this long; 600 without it, 3600 at most."},
              {"sound", Arg::Kind::kFlag, "", "Keep the sound that the pages play too, never the microphone. The question you are asked names it."},
              session},
             {{"crescent record start", "The session's tab, or the page you see when the session has none. Crescent asks you first."}, {"crescent record start --window --longest 60", "A minute of your window."}},
             "It is filming: the first picture is taken.", record_failed, wrong_use, RunRecordStart);
  add_action("record pause", "Leave out what comes until it resumes", {}, {{"crescent record pause", "The video has no gap where it was."}}, "It is paused.", record_failed, wrong_use, RunRecordPause);
  add_action("record resume", "Go on filming after a pause", {}, {{"crescent record resume", "Filming goes on."}}, "It is filming.", record_failed, wrong_use, RunRecordResume);
  add_action("record mark", "Name this moment, as a caption of the video",
             {{"name", Arg::Kind::kPositional, "", "The caption, at most 200 bytes.", true}}, {{"crescent record mark \"Add a customer\"", "Shown from here to the next one, seven seconds at most."}},
             "The moment has its name.", record_failed, wrong_use, RunRecordMark);
  {
    std::vector<Arg> args = {{"path", Arg::Kind::kPositional, "", "The file to write. Its folder is there and the file is not: nothing is written over. Without it Crescent keeps the video for seven days."},
                             {"raw", Arg::Kind::kFlag, "", "The plain film: no cursor, zoom or captions, and nothing cut."}};
    args.insert(args.end(), look.begin(), look.end());
    add_action("record stop", "End the recording and make its video, with a cursor, zoom and captions", std::move(args),
               {{"crescent record stop demo.mp4", "The video, in demo.mp4 of this folder."}, {"crescent record stop demo.mp4 --background dusk --title \"My app\"", "As a window on a background."}},
               "The video is there, and its full path printed.", video_failed, wrong_video, RunRecordStop);
  }
  {
    std::vector<Arg> args = {{"id", Arg::Kind::kPositional, "", "The recording, from `record list`; the newest without it."},
                             {"out", Arg::Kind::kOption, "path", "The file to write. Its folder is there and the file is not: nothing is written over."}};
    args.insert(args.end(), look.begin(), look.end());
    add_action("record finish", "Make the video of a recording again, in another look", std::move(args),
               {{"crescent record finish --background night --out night.mp4", "The last one, without filming again."}}, "The video is there, and its full path printed.", video_failed, wrong_video,
               RunRecordFinish);
  }
  add_action("record restart", "End the recording that runs and start another like it", {}, {{"crescent record restart", "A second take. The first one is kept too."}},
             "The new one is filming.", record_failed, wrong_use, RunRecordRestart);
  add_action("record cancel", "End the recording and delete it", {}, {{"crescent record cancel", "Nothing of it is kept."}}, "It is gone.", record_failed, wrong_use, RunRecordCancel);
  add_action("record status", "Say what is being recorded", {}, {{"crescent record status --json", "state is idle, starting, recording, paused or finishing."}}, "The state was printed.", record_failed,
             wrong_use, RunRecordStatus);
  add_read("record list", "List the recordings scripts made in the last seven days", {}, {{"crescent record list", "Each with its id, length and file."}}, unanswered, RunRecordList);

  // ---- Acting on the page, in agent-browser's words ----
  const char* const act_failed =
      "The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds "
      "a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may "
      "have acted. An act is never sent twice: look at the page before you run it again.";
  const auto add_page_act = [&](const char* route, const char* summary, std::vector<Arg> args, std::vector<Example> examples, const char* done, Handler run,
                                std::vector<std::string> aliases = {}) {
    args.push_back(session);
    add_action(route, summary, std::move(args), std::move(examples), done, act_failed, wrong_use, std::move(run), std::move(aliases), /*page_act=*/true);
  };
  add_page_act("click", "Press an element, as the mouse does", {element},
               {{"crescent click @e3", "The element the last snapshot called e3."}, {"crescent click \"button[type=submit]\"", "The first button that sends a form."}},
               "It was pressed.", RunClick);
  add_page_act("dblclick", "Press an element twice", {element}, {{"crescent dblclick @e3", "Two presses, as a double click."}}, "It was pressed.", RunDblclick);
  add_page_act("fill", "Clear a field and write in it",
               {element, {"text", Arg::Kind::kPositional, "", "What the field then holds; \"\" clears it. A text that starts with a dash goes after --. It is not written to the script log.", true}},
               {{"crescent fill @e2 \"hello\"", "The field holds hello."}, {"crescent fill @e2 -- \"-5\"", "A text that starts with a dash."}}, "The field was filled.", RunFill);
  add_page_act("type", "Type into a field, key by key, after what it holds",
               {element, {"text", Arg::Kind::kPositional, "", "What to type; a line break starts a new line in a field of many lines. A text that starts with a dash goes after --. It is not written to the script log.", true}},
               {{"crescent type @e2 \"more\"", "Four key presses at the end of the field."}}, "It was typed.", RunType);
  add_page_act("press", "Press a key where the keyboard is in the page",
               {{"key", Arg::Kind::kPositional, "", "Enter, Tab, Escape, Backspace, Delete, Space, Home, End, PageUp, PageDown, ArrowUp, ArrowDown, ArrowLeft, ArrowRight or one "
                                                   "character, with Shift+ before it when wanted. Control, Command and Alt are not pressed.",
                 true}},
               {{"crescent press Enter", "Enter, in the field that has the keyboard."}, {"crescent press Shift+Tab", "Back one field."}}, "The key was pressed.", RunPress);
  add_page_act("hover", "Put the pointer over an element", {element}, {{"crescent hover @e4", "What the page shows on hover shows."}}, "The pointer is over it.", RunHover);
  add_page_act("focus", "Put the keyboard in an element", {element}, {{"crescent focus \"input[name=q]\"", "The search field has the keyboard."}}, "It has the keyboard.", RunFocus);
  add_page_act("select", "Choose an option of a list, by its value or its text",
               {element, {"value", Arg::Kind::kPositional, "", "The option's value, or the text it shows.", true}},
               {{"crescent select @e5 \"Germany\"", "The list's option of that name."}}, "It was chosen.", RunSelect);
  add_page_act("check", "Tick a box or a radio button", {element}, {{"crescent check \"#agree\"", "Ticked; a box that is ticked already is left."}}, "It is ticked.", RunCheck);
  add_page_act("uncheck", "Untick a box", {element}, {{"crescent uncheck \"#agree\"", "Not ticked."}}, "It is not ticked.", RunUncheck);
  add_page_act("scroll", "Turn the wheel over the page",
               {{"direction", Arg::Kind::kPositional, "", "up, down, left or right.", true},
                {"px", Arg::Kind::kPositional, "", "How far, in pixels, 1 to 10000; 300 without it."}},
               {{"crescent scroll down", "300 pixels down."}, {"crescent scroll up 1000", "Back up."}}, "The wheel was turned.", RunScroll);
  add_page_act("scrollintoview", "Bring an element on screen", {element}, {{"crescent scrollintoview @e9", "The element is in view."}}, "It is in view.", RunScrollIntoView,
               {"scrollinto"});

  const Arg action{"action", Arg::Kind::kPositional, "", "click, dblclick, fill, type, hover, focus, check or uncheck.", true};
  const Arg find_value{"value", Arg::Kind::kPositional, "", "What fill and type write; the others take none. A text that starts with a dash goes after --."};
  const Arg exact{"exact", Arg::Kind::kFlag, "", "The whole text, with its capitals, instead of a part of it."};
  const char* const found_done = "One element matched and it was done.";
  add_page_act("find role", "Find the one element of a role, and act on it",
               {{"role", Arg::Kind::kPositional, "", "A role, such as button, link, textbox or checkbox.", true}, action, find_value,
                {"name", Arg::Kind::kOption, "name", "Only the element with this name."}, exact},
               {{"crescent find role button click --name Save", "Press the button named Save."}}, found_done, RunFindRole);
  add_page_act("find text", "Find the one element that shows a text, and act on it", {{"text", Arg::Kind::kPositional, "", "The text.", true}, action, find_value, exact},
               {{"crescent find text \"Sign up\" click", "Press what says Sign up."}}, found_done, RunFindText);
  add_page_act("find label", "Find the one field of a label, and act on it", {{"label", Arg::Kind::kPositional, "", "The label's text.", true}, action, find_value, exact},
               {{"crescent find label Email fill name@example.com", "Fill the field labelled Email."}}, found_done, RunFindLabel);
  add_page_act("find placeholder", "Find the one field by its placeholder, and act on it",
               {{"placeholder", Arg::Kind::kPositional, "", "The placeholder's text.", true}, action, find_value, exact},
               {{"crescent find placeholder Search type shoes", "Type in the search field."}}, found_done, RunFindPlaceholder);
  add_page_act("find testid", "Find the one element of a data-testid, and act on it",
               {{"testid", Arg::Kind::kPositional, "", "The whole value of data-testid.", true}, action, find_value},
               {{"crescent find testid submit click", "Press the element the page marks submit."}}, found_done, RunFindTestid);
  return table;
}

}  // namespace crescent::cli
