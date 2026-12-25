// Copyright 2026 Crescent Authors. MIT License.
// `crescent mods validate`, `mods list`, `mods new` and `mods remove`: a mod's manifest and files checked the way the browser checks them, the mods in the config folder, a
// small working mod to start from, and a mod's folder moved out of mods/.
//
// Nothing here decides what is right. A folder's files are read into the data native/core/config/mod_manifest.h wants (ReadModFolder), and the report is made of
// its answer, so the tool and the browser cannot disagree. What is left to this file is the file system (listing a folder, reading what is in it, making a new mod
// with exclusive creation) and the words. `validate` and `list` never write; `new` writes only a folder of its own under mods/,
// and `remove` moves one folder to config-backups/ and deletes nothing: that the mod's saved data goes is the browser's doing, when the folder is gone.
//
// Whether a mod is turned on is kept by the browser, in the Profile, never in the config folder, and only a click in Crescent's own window turns one on. This tool
// has no verb for that; `list` asks a running browser which are on.
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ostream>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/config/code_item.h"
#include "native/core/config/config_undo.h"
#include "native/core/config/loader.h"
#include "native/core/config/mod_folder_read.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/fs/fs.h"

namespace crescent::cli {

using namespace crescent::fs;

// ---- The config folder ----

Folder OpenConfigFolder(const Invocation& invocation, const Environment& env, std::string* folder, std::string* why) {
  config::FolderInputs inputs;
  inputs.os = env.os;
  inputs.switch_dir = invocation.Option("dir");
  inputs.env_dir = env.Var("CRESCENT_CONFIG_DIR");
  inputs.xdg_config_home = env.Var("XDG_CONFIG_HOME");
  inputs.home = env.Var("HOME");
  inputs.appdata = env.Var("APPDATA");
  const config::FolderResult found = config::ResolveConfigFolder(inputs);
  if (!found.ok) {
    *why = found.error;
    return Folder();
  }
  *folder = found.path;
  OpenResult opened = OpenResult::kFailed;
  int error = 0;
  Folder root = Folder::Open(found.path, &opened, &error, /*follow_link=*/true);
  if (!root.ok()) {
    switch (opened) {
      case OpenResult::kMissing: *why = "The config folder " + found.path + " does not exist."; break;
      case OpenResult::kNotFolder: *why = "The config folder " + found.path + " is not a folder."; break;
      case OpenResult::kLink: *why = "The config folder " + found.path + " cannot be opened (it is a link that does not lead to a folder)."; break;
      case OpenResult::kDenied: *why = "The config folder " + found.path + " cannot be read (permission denied)."; break;
      case OpenResult::kFailed:
      case OpenResult::kOk: *why = "The config folder " + found.path + " cannot be read (" + ErrnoText(error) + ")."; break;
    }
    return Folder();
  }
  if (const int denied = root.Access(); denied != 0) {
    *why = "The config folder " + found.path + " cannot be read (" + (denied == EACCES || denied == EPERM ? std::string("permission denied") : ErrnoText(denied)) + ").";
    return Folder();
  }
  return root;
}

namespace {

using namespace crescent::config;

// ---- The words ----

const char* AskKindName(CodeAskKind kind) {
  switch (kind) {
    case CodeAskKind::kSite: return "site";
    case CodeAskKind::kScope: return "scope";
    case CodeAskKind::kCrescent: return "crescent";
    case CodeAskKind::kHost: return "host";
    case CodeAskKind::kMatch: return "match";
    case CodeAskKind::kBrowser: return "browser";
    case CodeAskKind::kSecret: return "secret";
    case CodeAskKind::kHistory: return "history";
  }
  return "scope";
}

std::string KindsText(const ModManifest& manifest) {
  std::string out;
  for (const ModKind kind : manifest.kinds) out += (out.empty() ? "" : ", ") + std::string(ModKindName(kind));
  return out;
}

std::string KindsJson(const ModManifest* manifest) {
  std::string out = "[";
  if (manifest != nullptr) {
    for (size_t i = 0; i < manifest->kinds.size(); ++i) out += (i ? ", " : "") + JsonString(ModKindName(manifest->kinds[i]));
  }
  return out + "]";
}

std::string ProblemJson(const ModProblem& problem) {
  return "{\"code\": " + JsonString(ModProblemCodeName(problem.code)) + ", \"severity\": " + (problem.warning ? "\"warning\"" : "\"error\"") + ", \"key\": " + JsonString(problem.key) +
         ", \"message\": " + JsonString(problem.message) + "}";
}

std::string ProblemText(const ModProblem& problem) {
  return std::string(ModProblemCodeName(problem.code)) + (problem.key.empty() ? std::string() : " " + problem.key) + ": " + problem.message;
}

std::string ProblemLine(const ModProblem& problem) { return std::string(problem.warning ? "warning " : "ERROR   ") + ProblemText(problem); }

// What the reading came to, and what the file system said: a failure of the file system is never beside "ok".
const char* StateName(const ModReading& reading, bool file_system_failed) { return file_system_failed ? "problem" : reading.needs_newer ? "needs_newer" : reading.ok ? "ok" : "problem"; }

std::string CountText(size_t count, const char* one, const char* many) { return std::to_string(count) + " " + (count == 1 ? one : many); }

std::string JsonFailure(const char* route, int code, const std::string& error) {
  return std::string("{\n  \"version\": 1,\n  \"command\": \"") + route + "\",\n  \"ok\": false,\n  \"exitCode\": " + std::to_string(code) + ",\n  \"error\": " + JsonString(error) + "\n}\n";
}

// The name of the folder at `path`: its last part, or for "." and ".." what the file system says it is.
std::string FolderNameOf(const std::string& path) {
  std::string trimmed = path;
  while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
  const size_t slash = trimmed.find_last_of('/');
  std::string name = slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
  if (name.empty() || name == "." || name == "..") {
    const std::string real = Canonical(path);
    const size_t at = real.find_last_of('/');
    if (!real.empty()) name = at == std::string::npos ? real : real.substr(at + 1);
  }
  return name;
}

}  // namespace

// ---- crescent mods validate ----

int RunModsValidate(const Invocation& invocation, Context& context) {
  const std::string path = invocation.positionals.empty() ? std::string() : invocation.positionals[0];
  const bool json = invocation.Flag("json");
  const auto fail = [&](const std::string& why) {
    if (json) {
      context.out << EscapeJsonFormatChars(JsonFailure("mods validate", kExitProblem, why));
    } else {
      context.out << "Mod folder: " << ShownName(path) << "\n" << ShownName(why) << "\nResult: it cannot be checked\n";
    }
    return kExitProblem;
  };
  // The folder is opened once, without following a link at its end, and everything below is asked of that open folder.
  OpenResult opened = OpenResult::kFailed;
  int open_error = 0;
  const Folder root = Folder::Open(path, &opened, &open_error);
  if (!root.ok()) {
    switch (opened) {
      case OpenResult::kMissing: return fail("There is no folder at " + path + ".");
      case OpenResult::kLink: return fail(path + " is a link. A mod is a folder in mods/, and a link is not loaded; check the folder it points to.");
      case OpenResult::kNotFolder: return fail(path + " is not a folder.");
      case OpenResult::kDenied:
      case OpenResult::kFailed:
      case OpenResult::kOk: return fail(path + " cannot be opened (" + ErrnoText(open_error) + ").");
    }
  }

  ModFolderFiles read;
  ReadFolderFiles(root, &read);
  ModFolderInput input;
  input.folder_name = FolderNameOf(path);
  input.files = read.files;
  ModReading reading = ReadModFolder(input);
  DropIfIncomplete(read, &reading);

  // The counts are of every problem the reading found, not of the ones its list had room for.
  const size_t errors = reading.error_count + read.fs_problems.size();
  const size_t warnings = reading.warning_count;
  const int exit_code = errors > 0 || reading.needs_newer ? kExitProblem : kExitOk;
  const CodePrompt prompt = reading.item ? DescribeCodeItem(nullptr, *reading.item) : CodePrompt();

  if (json) {
    std::string out = "{\n  \"version\": 1,\n  \"command\": \"mods validate\",\n  \"ok\": " + std::string(exit_code == kExitOk ? "true" : "false") + ",\n  \"exitCode\": " +
                      std::to_string(exit_code) + ",\n  \"folder\": " + JsonString(path) + ",\n  \"state\": " + JsonString(StateName(reading, !read.fs_problems.empty())) + ",\n  \"id\": " +
                      (reading.manifest && !reading.manifest->id.empty() ? JsonString(reading.manifest->id) : std::string("null")) + ",\n  \"name\": " +
                      (reading.manifest && !reading.manifest->name.empty() ? JsonString(reading.manifest->name) : std::string("null")) + ",\n  \"modVersion\": " +
                      (reading.manifest && !reading.manifest->version.empty() ? JsonString(reading.manifest->version) : std::string("null")) + ",\n  \"kinds\": " +
                      KindsJson(reading.manifest ? &*reading.manifest : nullptr) + ",\n  \"files\": " + (reading.item ? std::to_string(reading.item->files.size()) : "null") +
                      ",\n  \"hiddenEntries\": " + std::to_string(reading.hidden_files) + ",\n  \"hash\": " + (reading.hash.empty() ? std::string("null") : JsonString(reading.hash)) +
                      ",\n  \"asks\": [";
    for (size_t i = 0; i < prompt.asks.size(); ++i) {
      const CodeAsk& ask = prompt.asks[i];
      out += std::string(i ? ", " : "") + "{\"kind\": " + JsonString(AskKindName(ask.kind)) + ", \"name\": " + JsonString(ask.name) + ", \"text\": " + JsonString(ask.text) +
             ", \"later\": " + (ask.later ? "true" : "false") + "}";
    }
    out += "],\n  \"errorCount\": " + std::to_string(errors) + ",\n  \"warningCount\": " + std::to_string(warnings) + ",\n  \"moreProblems\": " + std::to_string(reading.more_problems) +
           ",\n  \"problems\": [";
    for (size_t i = 0; i < reading.problems.size(); ++i) out += (i ? ", " : "") + ProblemJson(reading.problems[i]);
    out += "],\n  \"fsProblems\": [";
    for (size_t i = 0; i < read.fs_problems.size(); ++i) out += (i ? ", " : "") + JsonString(read.fs_problems[i]);
    out += "]\n}\n";
    context.out << EscapeJsonFormatChars(out);
    return exit_code;
  }

  const auto shown = [](const std::string& text) { return ShownName(text); };
  context.out << "Mod folder: " << shown(path) << "\n";
  if (reading.manifest && !reading.manifest->name.empty()) {
    context.out << "Mod: " << shown(reading.manifest->name) << (reading.manifest->id.empty() ? std::string() : " (" + shown(reading.manifest->id) + ")") << " "
                << shown(reading.manifest->version) << (reading.manifest->kinds.empty() ? std::string() : ", " + KindsText(*reading.manifest)) << "\n";
  }
  if (reading.item) context.out << "Files: " << reading.item->files.size() << (reading.hidden_files > 0 ? ", " + CountText(reading.hidden_files, "hidden entry", "hidden entries") + " left out" : std::string()) << "\n";
  for (const bool later : {false, true}) {
    bool header = false;
    for (const CodeAsk& ask : prompt.asks) {
      if (ask.later != later) continue;
      if (!header) context.out << (later ? "It asks later, when it needs to:\n" : "When it is turned on it can:\n");
      header = true;
      context.out << "  - " << shown(ask.text) << "\n";
    }
  }
  if (!reading.hash.empty()) context.out << "Content hash: " << reading.hash << "\n";
  if (reading.needs_newer) context.out << "This mod needs a newer Crescent, so this one does not load it.\n";
  if (!reading.problems.empty() || !read.fs_problems.empty()) context.out << "\n";
  for (const ModProblem& problem : reading.problems) context.out << shown(ProblemLine(problem)) << "\n";
  if (reading.more_problems > 0) context.out << "and " << reading.more_problems << " more\n";
  for (const std::string& line : read.fs_problems) context.out << "ERROR   FILES: " << shown(line) << "\n";
  context.out << "\nResult: ";
  if (exit_code == kExitOk) {
    context.out << "ok" << (warnings > 0 ? ", " + CountText(warnings, "warning", "warnings") : std::string()) << "\n";
  } else {
    context.out << (reading.needs_newer ? "needs a newer Crescent" : CountText(errors, "error", "errors")) << (warnings > 0 ? ", " + CountText(warnings, "warning", "warnings") : std::string()) << "\n";
  }
  return exit_code;
}

// ---- crescent mods list ----

namespace {

struct ListedMod {
  std::string folder;
  ModReading reading;
  std::vector<std::string> fs_problems;
  std::string not_read;  // why the folder was not read at all: a link, or not a folder
};

}  // namespace

int RunModsList(const Invocation& invocation, Context& context) {
  const bool json = invocation.Flag("json");
  std::string config_folder, why;
  const Folder config_root = OpenConfigFolder(invocation, context.env, &config_folder, &why);
  if (!config_root.ok()) {
    if (json) {
      context.out << EscapeJsonFormatChars(JsonFailure("mods list", kExitNoFolder, why));
    } else {
      context.out << "No config folder: " << ShownName(why) << "\n";
    }
    return kExitNoFolder;
  }
  const std::string mods = Join(config_folder, kModsFolderName);
  std::vector<std::string> names;
  bool cut_short = false;
  std::vector<std::string> fs_problems;
  // mods/ is opened in the config folder that is already open, without following a link: a mod is code, and a link at mods/ would put another folder's files in its place.
  OpenResult opened = OpenResult::kFailed;
  int open_error = 0;
  const Folder mods_folder = config_root.OpenChild(kModsFolderName, &opened, &open_error);
  if (mods_folder.ok()) {
    int list_error = 0;
    names = mods_folder.NamesUpTo(kMaxModFolderEntries, &cut_short, &list_error);
    if (list_error != 0) {
      names.clear();
      cut_short = false;
      fs_problems.push_back(mods + " could not be listed: " + ErrnoText(list_error));
    }
  } else if (opened == OpenResult::kLink) {
    fs_problems.push_back(mods + " is a link, and mods are only read from a real folder; nothing in it was looked at");
  } else if (opened == OpenResult::kNotFolder) {
    fs_problems.push_back(mods + " is not a folder");
  } else if (opened != OpenResult::kMissing) {
    fs_problems.push_back(mods + " cannot be opened (" + ErrnoText(open_error) + ")");
  }
  const ModFolders chosen = SelectModFolders(std::move(names), cut_short);
  std::vector<ListedMod> listed;
  for (const std::string& id : chosen.read) {
    ModDiskRead read = ReadModFromDisk(mods_folder, id, mods);
    ListedMod mod;
    mod.folder = id;
    mod.not_read = std::move(read.not_read);
    mod.fs_problems = std::move(read.fs_problems);
    mod.reading = std::move(read.reading);
    listed.push_back(std::move(mod));
  }
  const auto is_ok = [](const ListedMod& mod) { return mod.not_read.empty() && mod.fs_problems.empty() && mod.reading.ok; };
  for (const ListedMod& mod : listed) {
    for (const std::string& line : mod.fs_problems) fs_problems.push_back(line);
  }
  const int exit_code = fs_problems.empty() ? kExitOk : kExitProblem;

  // Which mods are on is the browser's to say. It is shown only when a browser answers and reads this same folder.
  std::optional<control::Json> states = AskModStates(invocation, context);
  if (states) {
    const control::Json* there = states->is_object() ? states->Get("folder") : nullptr;
    if (!there || !there->is_string() || Canonical(there->as_string()) != Canonical(config_folder)) states.reset();
  }
  const auto state_of = [&states](const std::string& id) -> std::string {
    const control::Json* list = states ? states->Get("mods") : nullptr;
    if (!list || !list->is_array()) return std::string();
    for (const control::Json& item : list->items()) {
      const control::Json* name = item.Get("id");
      if (!name || !name->is_string() || name->as_string() != id) continue;
      const control::Json* state = item.Get("state");
      return state && state->is_string() ? state->as_string() : std::string();
    }
    return std::string();
  };

  if (json) {
    std::string out = "{\n  \"version\": 1,\n  \"command\": \"mods list\",\n  \"ok\": " + std::string(exit_code == kExitOk ? "true" : "false") + ",\n  \"exitCode\": " +
                      std::to_string(exit_code) + ",\n  \"folder\": " + JsonString(mods) + ",\n  \"mods\": [";
    for (size_t i = 0; i < listed.size(); ++i) {
      const ListedMod& mod = listed[i];
      const ModManifest* manifest = mod.reading.manifest ? &*mod.reading.manifest : nullptr;
      const char* state = !mod.not_read.empty() ? "problem" : StateName(mod.reading, !mod.fs_problems.empty());
      out += std::string(i ? ",\n    " : "\n    ") + "{\"id\": " + JsonString(mod.folder) + ", \"state\": " + JsonString(state) + ", \"origin\": \"config folder\", \"profileState\": " +
             (state_of(mod.folder).empty() ? std::string("null") : JsonString(state_of(mod.folder))) + ", \"name\": " +
             (manifest && !manifest->name.empty() ? JsonString(manifest->name) : std::string("null")) + ", \"modVersion\": " +
             (manifest && !manifest->version.empty() ? JsonString(manifest->version) : std::string("null")) + ", \"kinds\": " + KindsJson(manifest) + ", \"hash\": " +
             (mod.reading.hash.empty() ? std::string("null") : JsonString(mod.reading.hash)) + ", \"problems\": [";
      if (!mod.not_read.empty()) {
        out += ProblemJson({ModProblemCode::kFiles, false, std::string(), mod.not_read});
      }
      for (size_t p = 0; p < mod.reading.problems.size(); ++p) out += (p ? ", " : "") + ProblemJson(mod.reading.problems[p]);
      out += "], \"moreProblems\": " + std::to_string(mod.reading.more_problems) + "}";
    }
    out += std::string(listed.empty() ? "" : "\n  ") + "],\n  \"skipped\": [";
    for (size_t i = 0; i < chosen.skipped.size(); ++i) {
      out += std::string(i ? ", " : "") + "{\"name\": " + (chosen.skipped[i].name.empty() ? std::string("null") : JsonString(chosen.skipped[i].name)) + ", \"reason\": " +
             JsonString(chosen.skipped[i].reason) + "}";
    }
    out += "],\n  \"fsProblems\": [";
    for (size_t i = 0; i < fs_problems.size(); ++i) out += (i ? ", " : "") + JsonString(fs_problems[i]);
    out += "]\n}\n";
    context.out << EscapeJsonFormatChars(out);
    return exit_code;
  }

  const auto shown = [](const std::string& text) { return ShownName(text); };
  context.out << "Mods in " << shown(mods) << "\n";
  if (listed.empty()) context.out << "  none. \"crescent mods new <id>\" makes one.\n";
  size_t width = 0;
  for (const ListedMod& mod : listed) width = std::max(width, mod.folder.size());
  for (const ListedMod& mod : listed) {
    context.out << "  " << shown(mod.folder) << std::string(width - mod.folder.size() + 2, ' ');
    if (!mod.not_read.empty()) {
      context.out << "can't be loaded: " << shown(mod.not_read) << "\n";
      continue;
    }
    const ModManifest* manifest = mod.reading.manifest ? &*mod.reading.manifest : nullptr;
    if (!mod.fs_problems.empty()) {
      context.out << "can't be loaded: " << shown(mod.fs_problems.front()) << "\n";
    } else if (mod.reading.needs_newer) {
      context.out << "needs a newer Crescent\n";
    } else if (!mod.reading.ok) {
      const auto first = std::find_if(mod.reading.problems.begin(), mod.reading.problems.end(), [](const ModProblem& problem) { return !problem.warning; });
      context.out << "can't be loaded: " << (first == mod.reading.problems.end() ? std::string("its folder could not be read") : shown(ProblemText(*first)));
      if (mod.reading.error_count > 1) context.out << " (and " << mod.reading.error_count - 1 << " more)";
      context.out << "\n";
    } else {
      context.out << shown(manifest->name) << " " << shown(manifest->version) << (manifest->kinds.empty() ? std::string() : ", " + KindsText(*manifest)) << ", " << mod.reading.item->files.size()
                  << " files";
      const size_t warnings = mod.reading.warning_count;
      if (warnings > 0) context.out << ", " << CountText(warnings, "warning", "warnings");
      const std::string in_profile = state_of(mod.folder);
      if (!in_profile.empty()) context.out << ", " << (in_profile == "changed" ? "off (changed)" : in_profile == "held_back" ? "on (held back by safe mode)" : in_profile == "cannot_load" ? "not running" : shown(in_profile));
      context.out << "\n";
    }
  }
  for (const ModFolderSkip& skip : chosen.skipped) context.out << "Skipped" << (skip.name.empty() ? std::string() : " " + shown(skip.name)) << ": " << shown(skip.reason) << "\n";
  for (const std::string& line : fs_problems) context.out << "Could not be checked: " << shown(line) << "\n";
  const size_t ready = static_cast<size_t>(std::count_if(listed.begin(), listed.end(), is_ok));
  context.out << "\n" << CountText(listed.size(), "mod", "mods") << ", " << ready << " ready. "
              << (states ? "On and off are what the running Crescent says for its Profile." : "Whether a mod is turned on is kept by the browser, not in this folder, and no browser answered, so it is not shown.")
              << " A mod is off until a person turns it on in Crescent.\n";
  return exit_code;
}

// ---- crescent mods new ----

int RunModsNew(const Invocation& invocation, Context& context) {
  const bool json = invocation.Flag("json");
  const std::string id = invocation.positionals.empty() ? std::string() : invocation.positionals[0];
  const auto refuse = [&](int code, const std::string& why) {
    if (json) {
      context.out << EscapeJsonFormatChars(JsonFailure("mods new", code, why));
    } else {
      context.err << "crescent mods new: " << ShownName(why) << "\n";
    }
    return code;
  };
  ModKind kind = ModKind::kPanel;
  if (const std::optional<std::string> word = invocation.Option("kind")) {
    const std::optional<ModKind> chosen = ModKindFromName(*word);
    if (!chosen) return refuse(kExitUsage, "--kind must be panel, sidebar_widget, start_page or page, not \"" + PrintableCodeText(*word) + "\"");
    kind = *chosen;
  }
  if (const std::string bad = CheckCodeItemId(CodeKind::kMod, id); !bad.empty()) return refuse(kExitProblem, "No mod was made: " + bad + ".");
  if (IsReservedModId(id)) return refuse(kExitProblem, "No mod was made: ids that start with \"crescent.\" are for the mods that ship with Crescent.");
  std::string config_folder, why;
  const Folder config_root = OpenConfigFolder(invocation, context.env, &config_folder, &why);
  if (!config_root.ok()) return refuse(kExitNoFolder, why);

  const std::string mods = Join(config_folder, kModsFolderName);
  const std::string folder = Join(mods, id);
  // Everything below is done in the folders that were opened: the config folder, once, then mods/ in it (made there when it is not), with no link followed, then the
  // new folder made in that, then each file made in that. A path changed after this point leads nowhere that is written to.
  OpenResult opened = OpenResult::kFailed;
  int open_error = 0;
  Folder mods_folder = config_root.OpenChild(kModsFolderName, &opened, &open_error);
  if (!mods_folder.ok() && opened == OpenResult::kMissing) {
    const int made_mods = config_root.MakeFolder(kModsFolderName, 0755);
    if (made_mods == 0 || made_mods == EEXIST) {
      mods_folder = config_root.OpenChild(kModsFolderName, &opened, &open_error);
    } else {
      opened = OpenResult::kFailed;
      open_error = made_mods;
    }
  }
  if (!mods_folder.ok()) {
    return refuse(kExitProblem, "No mod was made: " + mods +
                                    (opened == OpenResult::kLink      ? " is a link, and a mod is not made behind one."
                                     : opened == OpenResult::kNotFolder ? " is not a folder."
                                                                        : " could not be opened (" + ErrnoText(open_error) + ")."));
  }
  if (const int error = mods_folder.MakeFolder(id, 0755); error != 0) {
    return refuse(kExitProblem, error == EEXIST ? "No mod was made: " + folder + " is already there. Choose another id, or remove it first."
                                                : "No mod was made: " + folder + " could not be made (" + ErrnoText(error) + ").");
  }
  OpenResult made_result = OpenResult::kFailed;
  int made_error = 0;
  const Folder made = mods_folder.OpenChild(id, &made_result, &made_error);
  if (!made.ok()) return refuse(kExitProblem, "No mod was made: " + folder + " could not be opened after it was made (" + ErrnoText(made_error) + "). It is empty; remove it before you try again.");

  const std::vector<ModSkeletonFile> files = ModSkeleton(id, kind);
  std::vector<std::string> written;
  for (const ModSkeletonFile& file : files) {
    const int error = made.WriteNewFile(file.path, 0644, file.text);
    if (error != 0) {
      return refuse(kExitProblem, folder + "/" + file.path + " could not be written (" + ErrnoText(error) + "). " +
                                      (written.empty() ? std::string("The folder is empty; remove it before you try again.") : "What was written is in " + folder + "."));
    }
    written.push_back(file.path);
  }
  if (json) {
    std::string out = "{\n  \"version\": 1,\n  \"command\": \"mods new\",\n  \"ok\": true,\n  \"exitCode\": 0,\n  \"id\": " + JsonString(id) + ",\n  \"kind\": " +
                      JsonString(ModKindName(kind)) + ",\n  \"folder\": " + JsonString(folder) + ",\n  \"files\": [";
    for (size_t i = 0; i < written.size(); ++i) out += (i ? ", " : "") + JsonString(written[i]);
    out += "]\n}\n";
    context.out << EscapeJsonFormatChars(out);
  } else {
    context.out << "Made " << ShownName(folder) << " (a " << ModKindName(kind) << " mod):\n";
    for (const std::string& name : written) context.out << "  " << name << "\n";
    context.out << "Check it with: crescent mods validate " << ShownName(folder) << "\n"
                << "It is switched off. A person turns it on in Crescent, where its permissions are shown first.\n";
  }
  return kExitOk;
}

// ---- crescent mods remove ----

int RunModsRemove(const Invocation& invocation, Context& context) {
  const bool json = invocation.Flag("json");
  const std::string id = invocation.positionals.empty() ? std::string() : invocation.positionals[0];
  const auto refuse = [&](int code, const std::string& why) {
    if (json) {
      context.out << EscapeJsonFormatChars(JsonFailure("mods remove", code, why));
    } else {
      context.err << "crescent mods remove: " << ShownName(why) << "\n";
    }
    return code;
  };
  if (const std::string bad = CheckCodeItemId(CodeKind::kMod, id); !bad.empty()) return refuse(kExitProblem, "Nothing was moved: " + bad + ".");
  std::string config_folder, why;
  const Folder config_root = OpenConfigFolder(invocation, context.env, &config_folder, &why);
  if (!config_root.ok()) return refuse(kExitNoFolder, why);

  // As in `mods new`: the config folder is opened once, then mods/ in it, with no link followed, and the folder is moved by its name in that.
  const std::string mods = Join(config_folder, kModsFolderName);
  const std::string folder = Join(mods, id);
  OpenResult opened = OpenResult::kFailed;
  int error = 0;
  const Folder mods_folder = config_root.OpenChild(kModsFolderName, &opened, &error);
  if (opened == OpenResult::kMissing) return refuse(kExitProblem, "Nothing was moved: there is no mod " + id + " in " + mods + ".");
  if (!mods_folder.ok()) {
    return refuse(kExitProblem, "Nothing was moved: " + mods +
                                    (opened == OpenResult::kLink        ? " is a link, and a mod is not removed behind one."
                                     : opened == OpenResult::kNotFolder ? " is not a folder."
                                                                        : " could not be opened (" + ErrnoText(error) + ")."));
  }
  // The name as the folder has it: where the case of letters does not count, another name would be found too.
  error = 0;
  const std::vector<std::string> names = mods_folder.Names(&error);
  if (std::find(names.begin(), names.end(), id) == names.end()) {
    return refuse(kExitProblem, "Nothing was moved: " + (error != 0 ? mods + " could not be listed (" + ErrnoText(error) + ")." : "there is no mod " + id + " in " + mods + "."));
  }
  EntryStat seen;
  if (const PathKind kind = mods_folder.StatOfEntry(id, &seen, &error); kind != PathKind::kFolder) {
    return refuse(kExitProblem, "Nothing was moved: " + folder +
                                    (kind == PathKind::kInaccessible ? " could not be looked at (" + ErrnoText(error) + ")."
                                     : kind == PathKind::kLink       ? std::string(" is a link, which Crescent does not load. Remove it yourself.")
                                                                     : std::string(" is not a folder. Remove it yourself.")));
  }
  if (!invocation.Flag("yes")) {
    return refuse(kExitProblem, "Nothing was moved. " + folder + " would go to config-backups/, and Crescent would unload the mod and delete what it saved, in every Profile. "
                                "The files can be put back; what it saved cannot. Run it again with --yes to do it.");
  }
  if (context.before_change) context.before_change(folder);
  std::string kept;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  if (const std::string failed = MoveFolderToConfigBackups(config_root, kModsFolderName, mods_folder, id, {seen.device, seen.inode}, now, &kept); !failed.empty()) {
    return refuse(kExitProblem, "Nothing was moved, and " + folder + " is as it was: " + failed + ".");
  }
  const std::string moved_to = Join(config_folder, kept);
  if (json) {
    context.out << EscapeJsonFormatChars("{\n  \"version\": 1,\n  \"command\": \"mods remove\",\n  \"ok\": true,\n  \"exitCode\": 0,\n  \"id\": " + JsonString(id) + ",\n  \"folder\": " +
                                         JsonString(folder) + ",\n  \"movedTo\": " + JsonString(moved_to) + ",\n  \"savedDataGoes\": true\n}\n");
  } else {
    context.out << "Moved " << ShownName(folder) << " to " << ShownName(moved_to) << "\n"
                << "Crescent unloads the mod and deletes what it saved, in each Profile: in a moment where it is open, else when it is opened next. That cannot be undone.\n"
                << "To have the mod again, move the folder back. It is switched off then, and starts with nothing saved. A Profile that was not opened in between keeps its switch and "
                   "what the mod saved there.\n";
  }
  return kExitOk;
}

}  // namespace crescent::cli
