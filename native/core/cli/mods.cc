// Copyright 2026 Crescent Authors. MIT License.
// `crescent mods validate`, `mods list` and `mods new`: a mod's manifest and files checked the way the browser checks them, the mods in the config folder, and a small
// working mod to start from.
//
// Nothing here decides what is right. A folder's files are read into the data native/core/config/mod_manifest.h wants (ReadModFolder), and the report is made of
// its answer, so the tool and the browser cannot disagree. What is left to this file is the file system (listing a folder, reading what is in it, making a new mod
// with exclusive creation) and the words. `validate` and `list` never write; `new` writes only a folder of its own under mods/.
//
// Whether a mod is turned on is kept by the browser, in the Profile, never in the config folder, and only a click in Crescent's own window turns one on. This tool
// has no verb for it and cannot say which mods are on.
#include <algorithm>
#include <cerrno>
#include <deque>
#include <ostream>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/config/code_item.h"
#include "native/core/config/loader.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/fs/fs.h"

namespace crescent::cli {

using namespace crescent::fs;

namespace {

using namespace crescent::config;

constexpr int kMaxFolderDepth = 32;

// ---- Reading a mod's folder ----

std::string SizeText(uint64_t bytes) {
  if (bytes < 1024) return std::to_string(bytes) + " bytes";
  if (bytes < 1024 * 1024) return std::to_string((bytes + 512) / 1024) + " KB";
  return std::to_string((bytes + 512 * 1024) / (1024 * 1024)) + " MB";
}

struct FolderRead {
  std::deque<std::string> storage;  // the bytes the views in `files` point into
  std::vector<CodeFileInput> files;
  std::vector<std::string> fs_problems;  // what the file system would not say: a path and a reason
  uint64_t bytes = 0;
  size_t counted = 0;  // files and links that are not hidden
  size_t visited = 0;  // every entry looked at: files, folders and hidden ones, against kMaxModEntriesVisited
  bool stopped = false;
};

CodeFileInput EmptyInput(const std::string& path, CodeFileType type) {
  CodeFileInput input;
  input.path = path;
  input.type = type;
  input.sha256 = std::string(64, '0');
  return input;
}

void Walk(const Folder& dir, const std::string& relative, int depth, FolderRead* out);

// A reading of a folder that the file system would not give whole is no reading: whatever it came to, it has no hash and no item (so no preview), and it is not ok.
void DropIfIncomplete(const FolderRead& read, ModReading* reading) {
  if (read.fs_problems.empty()) return;
  reading->ok = false;
  reading->hash.clear();
  reading->item.reset();
}

void OutOfEntries(FolderRead* out) {
  if (!out->stopped) {
    out->fs_problems.push_back("the folder has more than " + std::to_string(kMaxModEntriesVisited) + " entries (files, folders and hidden ones count); looking stopped");
  }
  out->stopped = true;
}

// One entry of `dir`. Everything is asked of the open folder by the entry's name, never by a path, so what was looked at is what is opened.
void Visit(const Folder& dir, const std::string& relative, const std::string& name, int depth, FolderRead* out) {
  const std::string path = relative.empty() ? name : relative + "/" + name;
  // A hidden entry is added as it is, without being read, so ReadModFolder can count it.
  if (name.starts_with('.')) {
    out->files.push_back(EmptyInput(path, CodeFileType::kRegular));
    return;
  }
  int error = 0;
  const PathKind kind = dir.Kind(name, &error);
  const std::string shown = relative.empty() ? name : path;
  // Listed, and then gone: the folder is not what was listed, so what was read of it is not the mod.
  if (kind == PathKind::kAbsent) {
    out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    return;
  }
  if (kind == PathKind::kInaccessible) {
    out->fs_problems.push_back(shown + " could not be looked at: " + ErrnoText(error));
    return;
  }
  if (kind == PathKind::kFolder) {
    if (depth >= kMaxFolderDepth) {
      out->files.push_back(EmptyInput(path, CodeFileType::kOther));
      ++out->counted;
      return;
    }
    OpenResult opened = OpenResult::kFailed;
    Folder child = dir.OpenChild(name, &opened, &error);
    if (child.ok()) {
      Walk(child, path, depth + 1, out);
    } else if (opened == OpenResult::kLink || opened == OpenResult::kNotFolder) {
      // Something else took the folder's place since it was looked at: it is no folder of the mod's.
      out->files.push_back(EmptyInput(path, opened == OpenResult::kLink ? CodeFileType::kSymbolicLink : CodeFileType::kOther));
      ++out->counted;
    } else if (opened == OpenResult::kMissing) {
      out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    } else {
      out->fs_problems.push_back(shown + " could not be opened: " + ErrnoText(error));
    }
    return;
  }
  if (++out->counted > kMaxModFiles) {
    out->stopped = true;
    out->files.push_back(EmptyInput(path, CodeFileType::kRegular));
    return;
  }
  if (kind == PathKind::kLink || kind == PathKind::kOther) {
    out->files.push_back(EmptyInput(path, kind == PathKind::kLink ? CodeFileType::kSymbolicLink : CodeFileType::kOther));
    return;
  }
  // An ordinary file. The manifest is read up to a little past its limit, so that a file that is larger is told apart; the rest up to what is left of the mod's bytes.
  const bool is_manifest = path == kModManifestFileName;
  const uint64_t left = out->bytes >= kMaxModBytes ? 0 : kMaxModBytes - out->bytes;
  const size_t most = is_manifest ? kMaxModManifestBytes + 1 : static_cast<size_t>(left) + 1;
  std::string text;
  int read_error = 0;
  unsigned long links = 0;
  unsigned long long size = 0;
  const ReadOutcome read = dir.ReadEntry(name, most, &text, &read_error, &links, &size);
  if (read == ReadOutcome::kAbsent) {
    out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    return;
  }
  // Whatever happens below, the file is in the list (with none of its bytes unless they were all read), so that nothing says it is missing; and whenever there is a
  // problem of the file system, the reading is incomplete and gives no hash.
  CodeFileInput input = EmptyInput(path, CodeFileType::kRegular);
  input.hard_linked = links > 1;
  if (read == ReadOutcome::kOk) {
    out->bytes += text.size();
    if (!is_manifest && out->bytes > kMaxModBytes) out->stopped = true;
    out->storage.push_back(std::move(text));
    input.bytes = std::string_view(out->storage.back());
  } else if (read == ReadOutcome::kNotRegular && links > 1) {
    // A file with another name was refused before any of it was read: the item says it is a hard link.
  } else if (read == ReadOutcome::kTooLarge) {
    // Too large by its size, or grown past the limit while it was read (its size is then what it was): either way it was not read whole, and nothing is made of it.
    if (size > most) {
      out->fs_problems.push_back(shown + (is_manifest ? " is larger than " + SizeText(kMaxModManifestBytes) : " is too large: the files of a mod add up to at most " + SizeText(kMaxModBytes)));
    } else {
      out->fs_problems.push_back(shown + " changed while it was read: it grew past the limit, so it was not read");
    }
    out->stopped = true;
  } else {
    out->fs_problems.push_back(shown + " could not be read" + (read_error != 0 ? ": " + ErrnoText(read_error) : std::string(": it is not an ordinary file any more")));
  }
  out->files.push_back(std::move(input));
}

// Reads `dir` (and, below it, every folder that is not hidden) into `out`. The walk stops once there are more files than a mod may have, more bytes, or more entries
// of any kind than kMaxModEntriesVisited: the item or the problem says so, and nothing more is read, listed or kept.
void Walk(const Folder& dir, const std::string& relative, int depth, FolderRead* out) {
  // The manifest is looked at first, so that a folder with too many entries still says what its manifest says. It is charged to the budget by the listing below.
  const bool top = relative.empty();
  if (top && dir.Kind(kModManifestFileName) != PathKind::kAbsent) Visit(dir, relative, kModManifestFileName, depth, out);
  if (out->stopped) return;
  // The names of every folder are charged to the one budget as they are listed, and no folder is asked for more than what is left of it (and one more, to learn that
  // there are more): the names held at any time stay near the limit however the folders nest, and a folder that is empty is no entry too many.
  const size_t room = out->visited >= kMaxModEntriesVisited ? 0 : kMaxModEntriesVisited - out->visited;
  bool cut_short = false;
  int error = 0;
  const std::vector<std::string> names = dir.NamesUpTo(room, &cut_short, &error);
  if (error != 0) {
    out->fs_problems.push_back((relative.empty() ? std::string("the folder") : relative) + " could not be listed: " + ErrnoText(error));
    return;
  }
  out->visited += names.size();
  for (const std::string& name : names) {
    if (out->stopped) return;
    if (top && name == kModManifestFileName) continue;
    Visit(dir, relative, name, depth, out);
  }
  if (cut_short) OutOfEntries(out);
}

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

// ---- The config folder ----

// The config folder as `config check` finds it, opened once. A link at its end is followed (a dotfile manager's, and the person's own choice of folder), once:
// everything that is asked of the folder after this is asked of the descriptor that was opened here, so a folder put in its place afterwards is never the one read
// or written. What is below it (mods/ and each mod) is never reached through a link. An empty (not ok) folder with `why`
// and exit 3 when it cannot be opened.
Folder OpenConfigFolder(const Invocation& invocation, const Environment& env, std::string* folder, std::string* why) {
  FolderInputs inputs;
  inputs.os = env.os;
  inputs.switch_dir = invocation.Option("dir");
  inputs.env_dir = env.Var("CRESCENT_CONFIG_DIR");
  inputs.xdg_config_home = env.Var("XDG_CONFIG_HOME");
  inputs.home = env.Var("HOME");
  inputs.appdata = env.Var("APPDATA");
  const FolderResult found = ResolveConfigFolder(inputs);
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

  FolderRead read;
  Walk(root, std::string(), 0, &read);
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
    ListedMod mod;
    mod.folder = id;
    int kind_error = 0;
    const PathKind kind = mods_folder.Kind(id, &kind_error);
    if (kind == PathKind::kInaccessible) {
      // The file system would not say what it is: an error of the listing, not a folder that is "not a mod".
      mod.fs_problems.push_back(Join(mods, id) + " could not be looked at: " + ErrnoText(kind_error));
    } else if (kind == PathKind::kAbsent) {
      mod.fs_problems.push_back(Join(mods, id) + " was in the list of mods and is gone: the folder changed while it was read");
    } else if (kind == PathKind::kLink) {
      mod.not_read = "it is a link, which is not loaded";
    } else if (kind != PathKind::kFolder) {
      mod.not_read = "it is not a folder";
    } else {
      OpenResult child_result = OpenResult::kFailed;
      int child_error = 0;
      const Folder child = mods_folder.OpenChild(id, &child_result, &child_error);
      if (!child.ok()) {
        if (child_result == OpenResult::kLink) {
          mod.not_read = "it is a link, which is not loaded";
        } else if (child_result == OpenResult::kNotFolder) {
          mod.not_read = "it is not a folder";
        } else if (child_result == OpenResult::kMissing) {
          mod.fs_problems.push_back(Join(mods, id) + " was in the list of mods and is gone: the folder changed while it was read");
        } else {
          mod.fs_problems.push_back(Join(mods, id) + " could not be opened: " + ErrnoText(child_error));
        }
      } else {
        FolderRead read;
        Walk(child, std::string(), 0, &read);
        ModFolderInput input;
        input.folder_name = id;
        input.files = read.files;
        mod.reading = ReadModFolder(input);
        DropIfIncomplete(read, &mod.reading);
        mod.fs_problems = std::move(read.fs_problems);
      }
    }
    listed.push_back(std::move(mod));
  }
  const auto is_ok = [](const ListedMod& mod) { return mod.not_read.empty() && mod.fs_problems.empty() && mod.reading.ok; };
  for (const ListedMod& mod : listed) {
    for (const std::string& line : mod.fs_problems) fs_problems.push_back(line);
  }
  const int exit_code = fs_problems.empty() ? kExitOk : kExitProblem;

  if (json) {
    std::string out = "{\n  \"version\": 1,\n  \"command\": \"mods list\",\n  \"ok\": " + std::string(exit_code == kExitOk ? "true" : "false") + ",\n  \"exitCode\": " +
                      std::to_string(exit_code) + ",\n  \"folder\": " + JsonString(mods) + ",\n  \"mods\": [";
    for (size_t i = 0; i < listed.size(); ++i) {
      const ListedMod& mod = listed[i];
      const ModManifest* manifest = mod.reading.manifest ? &*mod.reading.manifest : nullptr;
      const char* state = !mod.not_read.empty() ? "problem" : StateName(mod.reading, !mod.fs_problems.empty());
      out += std::string(i ? ",\n    " : "\n    ") + "{\"id\": " + JsonString(mod.folder) + ", \"state\": " + JsonString(state) + ", \"origin\": \"config folder\", \"name\": " +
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
      context.out << "\n";
    }
  }
  for (const ModFolderSkip& skip : chosen.skipped) context.out << "Skipped" << (skip.name.empty() ? std::string() : " " + shown(skip.name)) << ": " << shown(skip.reason) << "\n";
  for (const std::string& line : fs_problems) context.out << "Could not be checked: " << shown(line) << "\n";
  const size_t ready = static_cast<size_t>(std::count_if(listed.begin(), listed.end(), is_ok));
  context.out << "\n" << CountText(listed.size(), "mod", "mods") << ", " << ready << " ready. Whether a mod is turned on is kept by the browser, not in this folder, so it is not shown here; a mod is off until a person turns it on in Crescent.\n";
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

}  // namespace crescent::cli
