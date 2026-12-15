// Copyright 2026 Crescent Authors. MIT License.
// `crescent skills install|status|remove`: Crescent ships skills for coding agents (defaults/agents/skills/<name>/SKILL.md, inside the app). This links each skill folder
// into the skills folder of every agent harness the person uses, so the agent finds it, and updates with the app, since the link points into the app.
//
// The threat is a mistake, not an attacker: `crescent skills` runs as the person, in their own home, and must never damage their files by a wrong guess about what is
// Crescent's, a failure half-way, or a crash. It does not try to beat another process of the same user that changes entries within microseconds on purpose: such a
// process could delete the same files itself.
//
// There is no record, no state folder and no lock: nothing is written outside the agents' skills folders. A link is OURS by one definition only: the entry's name, as
// the directory lists it (byte for byte, so a file system that ignores case cannot make `Crescent` match `crescent`), is the name of a skill this app ships as a real
// folder inside itself, AND the link's target is, byte for byte, the absolute path of that skill folder in this app. Everything else is left alone: install reports it
// and exits 1, remove does not touch it. A link that looks like an old Crescent link (its target ends in /Contents/Resources/defaults/agents/skills/<its own name>) and is
// not ours (a retired skill, an older or moved app) is only ever reported, with a line the person can copy to remove it, and install and remove exit 1 while one exists.
//
// Each entry is looked at and then changed on its own, through the open descriptor of the agent's skills folder (fstatat, readlinkat, symlinkat, unlinkat), never through
// a path, and no temporary names are made there. A new link is made with symlinkat, which refuses to replace anything. A skills folder that is, or sits under, a link is
// not written through: it is reported and left alone. Removing a link takes away the link, not the folder it points to. The app's own files are never written.
#include <algorithm>
#include <cctype>
#include <cstring>
#include <ostream>
#include <map>
#include <set>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/fs/fs.h"
#include "native/core/config/loader.h"

namespace crescent::cli {

using namespace crescent::fs;  // the file layer moved to native/core/fs (namespace crescent::fs); the tool uses it unqualified

namespace {

// One coding agent: where it keeps its home, and where it reads skills. `confirmed` records whether the skills path was checked against the agent's own public
// documentation when this was written; the ones that were not are written from what is known of them and may need fixing.
struct Harness {
  const char* id;     // what --agent takes
  const char* name;   // as a person says it
  const char* home;   // under the person's home folder
  const char* skills; // under the person's home folder
  bool confirmed;
};
constexpr Harness kHarnesses[] = {
    {"claude", "Claude Code", ".claude", ".claude/skills", true},
    // UNVERIFIED (not checked against the agents' current documentation when written; confirm before relying on them): Codex reads ~/.codex/skills (newer
    // versions also read ~/.agents/skills); Pi reads ~/.pi/agent/skills; Gemini CLI reads ~/.gemini/skills; ~/.agents/skills is the shared folder several agents read.
    {"codex", "Codex", ".codex", ".codex/skills", false},
    {"agents", "the shared agents folder", ".agents", ".agents/skills", false},
    {"pi", "Pi", ".pi", ".pi/agent/skills", false},
    {"gemini", "Gemini CLI", ".gemini", ".gemini/skills", false},
};

// A skill of this app, at its place in an agent's folder: not there, ours, or something else is.
// kUnknown: the entry could not be looked at, so nothing is known of it (it is not "yours" and not ours): no action is taken on it, and it is an error.
enum class State { kMissing, kInstalled, kYours, kUnknown };

const char* StateName(State state) {
  switch (state) {
    case State::kMissing: return "missing";
    case State::kInstalled: return "installed";
    case State::kYours: return "yours";
    case State::kUnknown: return "unknown";
  }
  return "missing";
}

struct SkillResult {
  std::string name;
  std::string path;                  // where the link goes in the agent's skills folder
  State state = State::kMissing;     // as it was found
  std::string action;                // install/remove: link, unlink, unchanged, left_alone, absent, error; empty for status
  bool done = false;                 // the action was carried out (false for --dry-run, and for actions that change nothing)
  std::optional<std::string> target; // where the link there points now
  std::string note;                  // what else there is to know (an entry of another spelling)
  std::string error;
};

// An entry in an agent's skills folder that could not be looked at (a link that cannot be read, say), so Crescent cannot tell whether it is an old Crescent link. Not
// something to pass over: it makes the command exit 1.
struct EntryProblem {
  std::string name;
  std::string path;
  std::string error;
  bool not_utf8 = false;
};

struct HarnessResult {
  const Harness* harness = nullptr;
  std::string home;
  std::string skills_folder;
  bool home_exists = false;
  bool selected = false;
  std::string skipped;  // why it was not acted on
  std::string error;    // the skills folder could not be used
  std::vector<SkillResult> skills;
  std::vector<OldLink> old_links;
  std::vector<EntryProblem> problems;
};

const Harness* FindHarness(const std::string& id) {
  for (const Harness& harness : kHarnesses) {
    if (id == harness.id) return &harness;
  }
  return nullptr;
}

std::string AgentList() {
  std::string text;
  for (const Harness& harness : kHarnesses) text += (text.empty() ? "" : ", ") + std::string(harness.id);
  return text;
}

// ---- Where things are ----

std::optional<std::string> HomeFolder(const Environment& env) {
  const std::optional<std::string> home = env.Var(env.os == config::Os::kWindows ? "USERPROFILE" : "HOME");
  if (!home || home->empty() || !config::IsAbsolutePath(env.os, *home)) return std::nullopt;
  std::string trimmed = *home;
  while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
  return trimmed;
}

std::string Tilde(const std::string& path, const std::string& home) {
  if (path == home) return "~";
  if (path.size() > home.size() && path.compare(0, home.size(), home) == 0 && path[home.size()] == '/') return "~" + path.substr(home.size());
  return path;
}

std::vector<std::string> SplitPath(const std::string& path) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= path.size()) {
    size_t slash = path.find('/', start);
    if (slash == std::string::npos) slash = path.size();
    if (slash > start) parts.push_back(path.substr(start, slash - start));
    start = slash + 1;
  }
  return parts;
}

// The skills that ship: the folders of <defaults>/agents/skills that hold a SKILL.md, by name. Each must be a real folder of the app, not a link that leads out of it
// (the path with every link resolved is the path itself). Leaving a name out on purpose (hidden, not a folder, a link out of the app, no SKILL.md) is not the same as
// not being able to look: whatever could not be looked at is in `problems`, and then the list is not to be trusted.
struct Shipped {
  std::vector<std::string> names;
  std::vector<std::string> problems;
};

Shipped ShippedSkills(const std::string& source) {
  Shipped shipped;
  if (source.empty()) return shipped;
  const Listing listing = ListEntries(source);
  // A listing that stopped half-way is no list: what was seen is not used, so nothing is changed on a part of the answer.
  if (listing.error != 0) {
    shipped.problems.push_back(source + " could not be read all the way through (" + ErrnoText(listing.error) + ")");
    return shipped;
  }
  for (const std::string& name : listing.names) {
    if (name.empty() || name[0] == '.') continue;
    if (!ValidUtf8(name) || HasControl(name)) {
      // A skill is named in JSON, on screen and in a link: a name that cannot be written down plainly is not guessed at.
      shipped.problems.push_back(source + " holds an entry whose name is not plain text (not valid UTF-8, or a control character)");
      continue;
    }
    const std::string folder = Join(source, name);
    int why = 0;
    const PathKind kind = KindOf(folder, &why);
    if (kind == PathKind::kInaccessible) {
      shipped.problems.push_back(folder + " could not be looked at (" + ErrnoText(why) + ")");
      continue;
    }
    if (kind != PathKind::kFolder) continue;
    const std::string real = Canonical(folder, &why);
    if (real.empty()) {
      shipped.problems.push_back(folder + " could not be resolved (" + ErrnoText(why) + ")");
      continue;
    }
    if (real != folder) continue;
    const std::string skill_file = Join(folder, "SKILL.md");
    const PathKind file = KindOf(skill_file, &why);
    if (file == PathKind::kInaccessible) {
      shipped.problems.push_back(skill_file + " could not be looked at (" + ErrnoText(why) + ")");
      continue;
    }
    if (file != PathKind::kFile) continue;
    // A skill the agent cannot open is no skill: the SKILL.md must open for reading.
    std::string text;
    const ReadOutcome read = ReadRegularFile(skill_file, 4u * 1024 * 1024, &text, &why);
    if (read == ReadOutcome::kFailed || read == ReadOutcome::kAbsent) {
      shipped.problems.push_back(skill_file + " cannot be read (" + (why ? ErrnoText(why) : std::string("it disappeared")) + ")");
      continue;
    }
    shipped.names.push_back(name);
  }
  return shipped;
}

bool SameIgnoringCase(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  }
  return true;
}

// Whether a link looks like one of Crescent's: it points at <something>/Contents/Resources/defaults/agents/skills/<the entry's own name> (a file system that ignores case
// may have spelled the name differently, so the name is compared ignoring case here, and only here).
bool LooksLikeCrescent(const std::string& name, const std::string& target) {
  std::string path = target;
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  const std::string head = "/Contents/Resources/defaults/agents/skills/";
  const size_t at = path.rfind(head);
  return at != std::string::npos && path.compare(at, head.size(), head) == 0 && SameIgnoringCase(path.substr(at + head.size()), name);
}

// ---- One command ----

enum class Mode { kInstall, kStatus, kRemove };

// JSON text for a name or message. config::JsonString escapes C0 controls; DEL, the C1 controls and the bidirectional marks and overrides are escaped here too
// (as \uXXXX, so the decoded value is the same), because a raw one shown on screen can reorder or hide what follows, such as a "remove" line.
std::string Quote(const std::string& text) { return EscapeJsonFormatChars(config::JsonString(DisplayName(text))); }

// A path as one word for a shell: in single quotes, a quote inside it written '\''.
std::string ShellQuote(const std::string& text) {
  std::string quoted = "'";
  for (const char c : text) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return quoted + "'";
}

std::string RemoveLine(const std::string& path) { return "rm " + ShellQuote(path); }

std::string ActionText(const SkillResult& skill, bool dry_run) {
  std::string text;
  if (!skill.error.empty()) text = (skill.action == "left_alone" ? "left alone: " : "failed: ") + skill.error;
  else if (skill.action == "link") text = dry_run ? "would link" : "linked";
  else if (skill.action == "unlink") text = dry_run ? "would remove the link" : "link removed";
  else if (skill.action == "unchanged") text = "already linked";
  else if (skill.action == "absent") text = "not linked, nothing to remove";
  else if (skill.action == "left_alone") text = "yours (something of your own is here), left alone";
  if (!skill.note.empty() && skill.error.empty()) text += " (" + skill.note + ")";
  return text;
}

std::string StatusText(const SkillResult& skill) {
  if (!skill.error.empty()) return "could not be looked at: " + skill.error;
  switch (skill.state) {
    case State::kMissing: return "not installed";
    case State::kInstalled: return "installed";
    case State::kYours: return "yours (something of your own is here), left alone" + (skill.note.empty() ? std::string() : " (" + skill.note + ")");
    case State::kUnknown: return "unknown, left alone";
  }
  return "";
}

std::string Errno(int code) { return std::strerror(code); }

struct Actor {
  const Folder* folder = nullptr;
  Context* context = nullptr;
  bool dry_run = false;
};

void Fail(SkillResult* skill, const std::string& why) {
  skill->action = "error";
  skill->error = why;
}

// A link of ours: the link is there and points, byte for byte, where this app's skill is. *error is not 0 when that could not be told (then the answer is false, and
// is not an answer).
bool IsOurLink(const Folder& folder, const std::string& name, const std::string& wanted, int* error) {
  *error = 0;
  if (folder.Kind(name, error) != PathKind::kLink) return false;
  return folder.ReadLink(name, error) == std::optional<std::string>(wanted);
}

void Install(Actor& actor, SkillResult* skill, const std::string& wanted) {
  switch (skill->state) {
    case State::kYours:
      // Anything else with that name is left, and not called a success.
      skill->action = "left_alone";
      if (skill->error.empty()) skill->error = skill->note.empty() ? "something of yours is already there" : skill->note;
      return;
    case State::kUnknown:
      // Nothing is known of what is there: no link is made over it, and it is an error.
      skill->action = "left_alone";
      if (skill->error.empty()) skill->error = "it could not be looked at";
      return;
    case State::kInstalled:
      skill->action = "unchanged";
      return;
    case State::kMissing: {
      skill->action = "link";
      if (actor.dry_run) return;
      if (actor.context->before_change) actor.context->before_change(skill->path);
      const int rc = actor.folder->Symlink(wanted, skill->name);  // refuses to replace anything
      if (rc == EEXIST) return Fail(skill, "something appeared there while Crescent was working, so it was left alone");
      if (rc != 0) return Fail(skill, Errno(rc));
      // A link made under a strict umask (0400, say) may come out unreadable, and then it could never be looked at again: its mode is set outright, and the link is
      // read back before it is called done.
      const int mode_error = actor.folder->SetLinkMode(skill->name, 0755);
      int read_error = 0;
      const std::optional<std::string> back = mode_error == 0 ? actor.folder->ReadLink(skill->name, &read_error) : std::nullopt;
      if (mode_error != 0 || back != std::optional<std::string>(wanted)) {
        // It was made a moment ago by this very call, and it is not as it should be (its mode could not be set, or it does not read back): that link, and only it, is
        // taken away again.
        const int undone = actor.folder->Unlink(skill->name);
        const std::string what = mode_error != 0 ? "the new link's mode could not be set (" + Errno(mode_error) + ")"
                                 : back          ? std::string("the new link reads back as a different path")
                                                 : "the new link cannot be read back (" + Errno(read_error) + ")";
        return Fail(skill, undone != 0 && undone != ENOENT ? what + " and it could not be removed (" + Errno(undone) + "): remove it by hand" : what + ", so it was removed");
      }
      skill->done = true;
      return;
    }
  }
}

void Remove(Actor& actor, SkillResult* skill, const std::string& wanted) {
  switch (skill->state) {
    case State::kYours:
      skill->action = "left_alone";
      return;
    case State::kUnknown:
      skill->action = "left_alone";
      if (skill->error.empty()) skill->error = "it could not be looked at";
      return;
    case State::kMissing:
      skill->action = "absent";
      return;
    case State::kInstalled: {
      skill->action = "unlink";
      if (actor.dry_run) return;
      if (actor.context->before_change) actor.context->before_change(skill->path);
      // Once more, right before: still exactly our link?
      int check_error = 0;
      if (!IsOurLink(*actor.folder, skill->name, wanted, &check_error)) {
        return Fail(skill, check_error != 0 ? "it could not be checked again (" + Errno(check_error) + "), so it was left alone" : "it changed while Crescent was looking at it, so it was left alone");
      }
      const int rc = actor.folder->Unlink(skill->name);  // the link, never what it points to
      if (rc == ENOENT) {
        skill->action = "absent";
      } else if (rc != 0) {
        return Fail(skill, "could not remove the link: " + Errno(rc));
      } else {
        skill->done = true;
      }
      return;
    }
  }
}

// What a command that cannot even start says, as JSON when JSON was asked for.
std::string FailureJson(const std::string& command_name, int exit_code, bool dry_run, const std::string& message) {
  return "{\n  \"version\": 1,\n  \"command\": " + Quote(command_name) + ",\n  \"ok\": false,\n  \"exitCode\": " + std::to_string(exit_code) + ",\n  \"dryRun\": " +
         (dry_run ? "true" : "false") + ",\n  \"error\": " + Quote(message) + ",\n  \"skillsFolder\": null,\n  \"skills\": [],\n  \"notes\": [],\n  \"agents\": []\n}\n";
}

std::string DescribeOpen(OpenResult why, const std::string& shown, int error) {
  switch (why) {
    case OpenResult::kLink: return shown + " is a link, and Crescent does not change folders through a link";
    case OpenResult::kNotFolder: return shown + " is not a folder";
    case OpenResult::kDenied: return shown + " cannot be opened (permission denied)";
    default: return shown + " cannot be opened" + (error != 0 ? " (" + Errno(error) + ")" : std::string());
  }
}

int Execute(Mode mode, const Invocation& invocation, Context& context) {
  const Environment& env = context.env;
  const bool dry_run = invocation.Flag("dry-run");
  const bool json = invocation.Flag("json");
  const std::string command_name = mode == Mode::kInstall ? "skills install" : mode == Mode::kRemove ? "skills remove" : "skills status";
  auto fail = [&](int exit_code, const std::string& message) {
    if (json) {
      context.out << FailureJson(command_name, exit_code, dry_run, message);
    } else {
      context.err << "crescent " << command_name << ": " << ShownName(message) << "\n";
    }
    return exit_code;
  };

  // Which agents.
  std::vector<const Harness*> named;
  if (const std::optional<std::string> agent = invocation.Option("agent")) {
    if (invocation.Flag("all")) return fail(kExitUsage, "use --agent or --all, not both");
    size_t start = 0;
    while (start <= agent->size()) {
      size_t comma = agent->find(',', start);
      if (comma == std::string::npos) comma = agent->size();
      const std::string id = agent->substr(start, comma - start);
      const Harness* harness = FindHarness(id);
      if (!harness) return fail(kExitUsage, "unknown agent \"" + id + "\". The agents are " + AgentList() + ".");
      if (std::find(named.begin(), named.end(), harness) == named.end()) named.push_back(harness);
      start = comma + 1;
    }
  }

  const std::optional<std::string> home = HomeFolder(env);
  if (!home) return fail(kExitProblem, "your home folder is not known (HOME is not set to a full path)");

  // Where this program lives is found through the file system layer; if that fails, nothing can be classified or changed.
  const DefaultsLocation located = FindDefaults(env);
  if (!located.error.empty()) return fail(kExitProblem, located.error + " Nothing was changed or classified.");
  const std::string& defaults = located.folder;
  const std::string source = defaults.empty() ? std::string() : Join(Join(defaults, "agents"), "skills");
  int source_error = 0;
  const PathKind source_kind = source.empty() ? PathKind::kAbsent : FollowedKindOf(source, &source_error);
  // Not there is "not found"; there and not to be looked at is an error, whatever the command, and then no link is called ours or old.
  if (source_kind == PathKind::kInaccessible) {
    return fail(kExitProblem, "Crescent's shipped skills in " + source + " cannot be looked at (" + Errno(source_error) + "), so nothing was changed or classified.");
  }
  // The shipped skills must be this app's own folders: a link anywhere from the defaults folder down (to the person's own skills, say) would make their links look
  // like Crescent's. Looked at without following links.
  if (source_kind == PathKind::kFolder) {
    // In an app (<app>/Contents/Resources/defaults), Contents and Resources must be real folders too.
    std::vector<std::string> parts;
    const std::string app_tail = "/Contents/Resources/defaults";
    if (defaults.size() > app_tail.size() && defaults.compare(defaults.size() - app_tail.size(), app_tail.size(), app_tail) == 0) {
      const std::string resources = defaults.substr(0, defaults.size() - std::string("/defaults").size());
      parts.push_back(resources.substr(0, resources.size() - std::string("/Resources").size()));
      parts.push_back(resources);
    }
    for (const std::string& part : {defaults, Join(defaults, "agents"), source}) parts.push_back(part);
    for (const std::string& part : parts) {
      int part_error = 0;
      const PathKind kind = KindOf(part, &part_error);
      if (kind == PathKind::kFolder) continue;
      const std::string why = kind == PathKind::kLink ? "is a link, not a folder of the app" : kind == PathKind::kInaccessible ? "cannot be looked at (" + Errno(part_error) + ")" : "is not a folder";
      return fail(kExitProblem, "Crescent's shipped skills cannot be trusted: " + ShownName(part) + " " + why + ", so nothing was changed or classified.");
    }
  }
  const bool source_found = source_kind == PathKind::kFolder;
  const Shipped inspected = source_found ? ShippedSkills(source) : Shipped();
  const std::vector<std::string>& shipped = inspected.names;
  const std::set<std::string> shipped_names(shipped.begin(), shipped.end());
  int exit_code = kExitOk;
  std::vector<std::string> notes;
  if (!source_found) {
    // Without this app's own skills, nothing can be told to be ours or an old link: no remove line is given for a guess, and no command carries on.
    const std::string what = defaults.empty() ? "Crescent's shipped skills were not found next to this program. Run crescent from inside Crescent Browser.app, or through a link to it."
                                              : "Crescent's shipped skills were not found in " + source + ".";
    return fail(kExitProblem, what + " Nothing was changed or classified.");
  } else if (!inspected.problems.empty()) {
    // The list of what ships is not complete, so what is "ours" cannot be told: nothing is installed, removed or called an old link on a guess.
    std::string what = "Crescent's shipped skills could not all be looked at, so nothing was changed or classified: ";
    for (size_t i = 0; i < inspected.problems.size(); ++i) what += (i ? "; " : "") + inspected.problems[i];
    what += ".";
    return fail(kExitProblem, what);
  } else if (shipped.empty() && mode == Mode::kInstall) {
    return fail(kExitProblem, source + " holds no skill (a real folder with a SKILL.md)");
  }

  // Each agent: open its skills folder, then look at each skill and change it, one at a time.
  std::vector<HarnessResult> results;
  size_t old_link_count = 0;
  for (const Harness& harness : kHarnesses) {
    HarnessResult result;
    result.harness = &harness;
    result.home = Join(*home, harness.home);
    result.skills_folder = Join(*home, harness.skills);
    const bool is_named = std::find(named.begin(), named.end(), &harness) != named.end();
    // Which agents are looked at: all of them, or the ones named. With neither, status looks at all five, and install and remove at those whose folder is there.
    const bool in_scope = invocation.Flag("all") || named.empty() || is_named;
    if (!in_scope) continue;
    int home_error = 0;
    const PathKind home_followed = FollowedKindOf(result.home, &home_error);
    result.home_exists = home_followed == PathKind::kFolder;
    // Something is at the agent's home, but it is not a folder (a link to nowhere, a file): not the same as an agent that is not installed. And one that cannot be
    // looked at is neither present nor absent.
    int link_error = 0;
    const PathKind home_kind = KindOf(result.home, &link_error);
    if (home_kind == PathKind::kInaccessible || home_followed == PathKind::kInaccessible || (!result.home_exists && home_kind != PathKind::kAbsent)) {
      const std::string shown = Tilde(result.home, *home);
      result.selected = false;
      result.skipped = shown +
                       (home_followed == PathKind::kInaccessible ? " cannot be looked at (" + Errno(home_error) + ")"
                        : home_kind == PathKind::kInaccessible   ? " cannot be looked at (" + Errno(link_error) + ")"
                        : home_kind == PathKind::kLink           ? " is a link that leads nowhere"
                                                                 : " is not a folder") +
                       ", so " + harness.name + " is skipped and left alone.";
      exit_code = kExitProblem;
      results.push_back(std::move(result));
      continue;
    }
    result.selected = invocation.Flag("all") || is_named || mode == Mode::kStatus || result.home_exists;
    if (!result.selected) {
      result.skipped = Tilde(result.home, *home) + " is not there, so " + harness.name + " is left out. Use --agent " + harness.id + " to set it up anyway.";
      results.push_back(std::move(result));
      continue;
    }

    const std::vector<std::string> components = SplitPath(harness.skills);
    OpenResult opened = OpenResult::kFailed;
    size_t failed_at = 0;
    int open_error = 0;
    Folder folder = Folder::OpenBelow(*home, components, /*create=*/mode == Mode::kInstall && !dry_run, &opened, &failed_at, 0755, &open_error);
    bool folder_missing = false;
    if (opened == OpenResult::kMissing) {
      folder_missing = true;  // nothing there yet: every skill is "not installed"
    } else if (opened != OpenResult::kOk) {
      std::string at = *home;
      for (size_t i = 0; i <= failed_at && i < components.size(); ++i) at = Join(at, components[i]);
      result.error = DescribeOpen(opened, Tilde(at, *home), open_error);
      if (opened == OpenResult::kLink) result.error += ", so " + Tilde(result.skills_folder, *home) + " was left alone";
    }

    // The names as the directory lists them: these, byte for byte, are what "ours" is compared with.
    std::vector<std::string> names;
    if (folder.ok()) {
      int names_error = 0;
      names = folder.Names(&names_error);
      if (names_error != 0) result.error = Tilde(result.skills_folder, *home) + " cannot be listed (" + Errno(names_error) + ")";
    }
    if (!result.error.empty()) {
      exit_code = kExitProblem;
      results.push_back(std::move(result));
      continue;
    }
    const std::set<std::string> listed(names.begin(), names.end());

    Actor actor;
    actor.folder = folder.ok() && !folder_missing ? &folder : nullptr;
    actor.context = &context;
    actor.dry_run = dry_run;

    // Each entry is looked at once, and what was found is what every later step uses: an answer that was an error stays an error.
    struct Seen {
      PathKind kind = PathKind::kAbsent;
      int kind_error = 0;
      std::optional<std::string> target;
      int read_error = 0;
    };
    std::map<std::string, Seen> seen;
    // Links that look like old Crescent links and are not ours: reported, never touched.
    for (const std::string& name : names) {
      if (!actor.folder) continue;
      Seen& entry = seen[name];
      entry.kind = folder.Kind(name, &entry.kind_error);
      if (entry.kind == PathKind::kLink) entry.target = folder.ReadLink(name, &entry.read_error);
      // What cannot be looked at may be an old link: said, not skipped. (A skill of this app's own name is reported with that skill, below.)
      const bool own_name = shipped_names.contains(name);
      if (entry.kind == PathKind::kInaccessible) {
        if (!own_name) result.problems.push_back({name, Join(result.skills_folder, name), "it could not be looked at (" + Errno(entry.kind_error) + ")", !ValidUtf8(name) || !ValidUtf8(result.skills_folder)});
        continue;
      }
      if (entry.kind != PathKind::kLink) continue;
      if (!entry.target) {
        if (!own_name) result.problems.push_back({name, Join(result.skills_folder, name), "the link could not be read: " + Errno(entry.read_error), !ValidUtf8(name) || !ValidUtf8(result.skills_folder)});
        continue;
      }
      const bool ours = own_name && *entry.target == Join(source, name);
      if (!ours && LooksLikeCrescent(name, *entry.target)) result.old_links.push_back(MakeOldLink(name, result.skills_folder, *entry.target));
    }
    old_link_count += result.old_links.size();
    if (!result.problems.empty()) exit_code = kExitProblem;

    for (const std::string& name : shipped) {
      SkillResult skill;
      skill.name = name;
      skill.path = Join(result.skills_folder, name);
      const std::string wanted = Join(source, name);
      if (actor.folder && listed.contains(name)) {
        // Something is there under exactly this name.
        const Seen& entry = seen[name];
        if (entry.kind == PathKind::kLink) {
          skill.target = entry.target;
          skill.state = skill.target == std::optional<std::string>(wanted) ? State::kInstalled : State::kYours;
          if (!skill.target) {
            skill.state = State::kUnknown;
            skill.error = "the link could not be read: " + Errno(entry.read_error);
          }
        } else if (entry.kind == PathKind::kInaccessible) {
          skill.state = State::kUnknown;
          skill.error = "could not be looked at (" + Errno(entry.kind_error) + ")";
        } else {
          skill.state = State::kYours;
        }
      } else if (actor.folder) {
        int other_error = 0;
        const PathKind other = folder.Kind(name, &other_error);
        if (other == PathKind::kInaccessible) {
          // Not "something of another spelling": the entry could not be looked at, so nothing is known of it.
          skill.state = State::kUnknown;
          skill.error = "could not be looked at (" + Errno(other_error) + ")";
        } else if (other != PathKind::kAbsent) {
          // The file system finds something under this name that the directory does not list by it: an entry of another spelling, which is not ours.
          skill.state = State::kYours;
          for (const std::string& other_name : names) {
            if (SameIgnoringCase(other_name, name)) skill.note = "an entry spelled \"" + other_name + "\" is here, and this file system treats it as the same name";
          }
          if (skill.note.empty()) skill.note = "something is here under this name";
        }
      }
      if (mode == Mode::kInstall) {
        if (!actor.folder && !dry_run) Fail(&skill, "the skills folder could not be made");
        else Install(actor, &skill, wanted);
      } else if (mode == Mode::kRemove) {
        Remove(actor, &skill, wanted);
      }
      if (!skill.error.empty()) exit_code = kExitProblem;  // a failure, or (install) something else is already there
      result.skills.push_back(std::move(skill));
    }
    results.push_back(std::move(result));
  }
  if (old_link_count > 0 && mode != Mode::kStatus) exit_code = kExitProblem;

  // Report.
  if (json) {
    std::string out = "{\n  \"version\": 1,\n  \"command\": " + Quote(command_name) + ",\n  \"ok\": " + (exit_code == kExitOk ? "true" : "false") +
                      ",\n  \"exitCode\": " + std::to_string(exit_code) + ",\n  \"dryRun\": " + (dry_run ? "true" : "false") +
                      ",\n  \"skillsFolder\": " + (source_found ? Quote(source) : std::string("null")) + ",\n  \"skills\": [";
    for (size_t i = 0; i < shipped.size(); ++i) out += (i ? ", " : "") + Quote(shipped[i]);
    out += "],\n  \"notes\": [";
    for (size_t i = 0; i < notes.size(); ++i) out += (i ? ", " : "") + Quote(notes[i]);
    out += "],\n  \"agents\": [";
    for (size_t h = 0; h < results.size(); ++h) {
      const HarnessResult& result = results[h];
      out += h ? ",\n    {" : "\n    {";
      out += "\"agent\": " + Quote(result.harness->id) + ", \"name\": " + Quote(result.harness->name) + ", \"home\": " + Quote(result.home) +
             ", \"homeExists\": " + (result.home_exists ? "true" : "false") + ", \"skillsFolder\": " + Quote(result.skills_folder) +
             ", \"selected\": " + (result.selected ? "true" : "false");
      if (!result.skipped.empty()) out += ", \"skipped\": " + Quote(result.skipped);
      if (!result.error.empty()) out += ", \"error\": " + Quote(result.error);
      out += ", \"skills\": [";
      for (size_t i = 0; i < result.skills.size(); ++i) {
        const SkillResult& skill = result.skills[i];
        out += i ? ",\n      {" : "\n      {";
        out += "\"name\": " + Quote(skill.name) + ", \"path\": " + Quote(skill.path) + ", \"state\": " + Quote(StateName(skill.state));
        if (mode != Mode::kStatus) out += ", \"action\": " + Quote(skill.action) + ", \"done\": " + (skill.done ? "true" : "false");
        out += ", \"target\": " + (skill.target ? Quote(*skill.target) : std::string("null"));
        if (!skill.note.empty()) out += ", \"note\": " + Quote(skill.note);
        if (!skill.error.empty()) out += ", \"error\": " + Quote(skill.error);
        out += "}";
      }
      out += result.skills.empty() ? "]" : "\n    ]";
      out += ", \"oldLinks\": [";
      for (size_t i = 0; i < result.old_links.size(); ++i) {
        out += i ? ",\n      " : "\n      ";
        out += OldLinkJson(result.old_links[i]);
      }
      out += result.old_links.empty() ? "]" : "\n    ]";
      out += ", \"problems\": [";
      for (size_t i = 0; i < result.problems.size(); ++i) {
        const EntryProblem& problem = result.problems[i];
        out += i ? ",\n      {" : "\n      {";
        out += "\"name\": " + Quote(problem.name) + ", \"path\": " + Quote(problem.path) + ", \"nameNotUtf8\": " + (problem.not_utf8 ? "true" : "false") + ", \"error\": " + Quote(problem.error) + "}";
      }
      out += result.problems.empty() ? "]" : "\n    ]";
      out += "}";
    }
    out += "\n  ]\n}\n";
    context.out << out;
    return exit_code;
  }

  // Every line of the text output is shown with control characters escaped: a name that is printed (an entry of another spelling, a folder) must never
  // start a new line or move the cursor, which could make a line look like a remove line.
  auto line = [&](const std::string& text) { context.out << ShownName(text) << "\n"; };
  for (const std::string& note : notes) line("Note: " + note);
  bool anything = false;
  for (const HarnessResult& result : results) {
    if (!result.selected) {
      line(std::string(result.harness->name) + ": skipped. " + result.skipped);
      continue;
    }
    anything = true;
    line(std::string(result.harness->name) + " (" + Tilde(result.skills_folder, *home) + ")");
    if (!result.error.empty()) {
      line("  skipped, left alone: " + result.error);
      continue;
    }
    size_t width = 0;
    for (const SkillResult& skill : result.skills) width = std::max(width, ShownName(skill.name).size());
    for (const SkillResult& skill : result.skills) {
      const std::string shown = ShownName(skill.name);
      line("  " + shown + std::string(width - shown.size() + 2, ' ') + (mode == Mode::kStatus ? StatusText(skill) : ActionText(skill, dry_run)));
    }
    if (result.skills.empty()) context.out << "  (no skills here)\n";
    for (const EntryProblem& problem : result.problems) line("  " + problem.path + " could not be checked: " + problem.error);
    for (const OldLink& link : result.old_links) context.out << OldLinkText(link);
  }
  if (!anything && mode != Mode::kStatus) context.out << "No agent folder was found. Name one with --agent (" << AgentList() << "), or use --all.\n";
  if (dry_run) context.out << "\nThis was a dry run: nothing was changed.\n";
  return exit_code;
}

}  // namespace

OldLink MakeOldLink(const std::string& name, const std::string& skills_folder, const std::string& target) {
  OldLink link;
  link.name = name;
  link.path = Join(skills_folder, name);
  link.target = target;
  link.not_utf8 = !ValidUtf8(name) || !ValidUtf8(skills_folder);
  link.target_not_utf8 = !ValidUtf8(target);
  link.has_control = HasControl(DisplayName(name)) || HasControl(DisplayName(skills_folder));
  return link;
}

std::string OldLinkJson(const OldLink& link) {
  return "{\"name\": " + Quote(link.name) + ", \"path\": " + Quote(link.path) + ", \"target\": " + Quote(link.target) + ", \"nameNotUtf8\": " + (link.not_utf8 ? "true" : "false") +
         ", \"targetNotUtf8\": " + (link.target_not_utf8 ? "true" : "false") + ", \"nameHasControl\": " + (link.has_control ? "true" : "false") +
         ", \"remove\": " + (link.not_utf8 || link.has_control || link.path.find_first_of("\"\\") != std::string::npos ? std::string("null") : Quote(RemoveLine(link.path))) + "}";
}

std::string OldLinkText(const OldLink& link) {
  std::string text = "  A link that looks like an old Crescent link was left alone: " + ShownName(link.path) + " -> " + ShownName(link.target) + "\n";
  if (link.has_control) text += "      its name holds a control character, so no remove line is given (bytes shown as \\xNN); find it with ls -b and remove it by hand\n";
  else if (link.not_utf8) text += "      its name is not valid text, so no remove line is given (bytes shown as \\xNN); find it with ls and remove it by hand\n";
  else text += "      to remove it yourself: " + RemoveLine(link.path) + "\n";
  return text;
}

std::vector<Arg> SkillsArgs(bool dry_run, bool makes_folders) {
  std::vector<Arg> args = {
      {"agent", Arg::Kind::kOption, "name", std::string("Only this agent: claude, codex, agents (the shared ~/.agents folder), pi or gemini. Several may be joined with commas, or the option repeated.") + (makes_folders ? " A named agent's skills folder is made if it is not there." : ""), false, false, true},
      {"all", Arg::Kind::kFlag, "", "Every agent, whether or not its folder exists."},
  };
  if (dry_run) args.push_back({"dry-run", Arg::Kind::kFlag, "", "Show what would be done, and do nothing."});
  args.push_back({"json", Arg::Kind::kFlag, "", "Print the result as JSON, for a program to read."});
  return args;
}

int RunSkillsInstall(const Invocation& invocation, Context& context) { return Execute(Mode::kInstall, invocation, context); }
int RunSkillsStatus(const Invocation& invocation, Context& context) { return Execute(Mode::kStatus, invocation, context); }
int RunSkillsRemove(const Invocation& invocation, Context& context) { return Execute(Mode::kRemove, invocation, context); }

}  // namespace crescent::cli
