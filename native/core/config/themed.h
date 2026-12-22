// Copyright 2026 Crescent Authors. MIT License.
// The rules of the theme templates' targets (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2): `local/themed.toml`, where the rendered files may be written, and
// when a file the browser wrote before may be written again. The browser half (chromium/crescent/themed_engine.h) gathers the facts from the disk and does the writing;
// everything here is a decision that needs no file system, no clock and no browser. See README.md ("Theme templates, the browser half").
//
//   # local/themed.toml: never synced
//   [themed]
//   follow = "profile"      # "profile" (the default): the Profile's theme. "space": the look of the Space in front.
//
//   [target.obsidian]
//   template = "obsidian.css"                           # an output name
//   path = "~/Notes/.obsidian/snippets/crescent.css"    # absolute, or starting with ~/, or {path:name} of local/paths.toml
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clocks, no threads.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/loader.h"
#include "native/core/config/places.h"
#include "native/core/config/themed_status.h"

namespace crescent::config {

inline constexpr char kThemedFileName[] = "local/themed.toml";
// Rendered files go to <config>/themed/out/, always.
inline constexpr char kThemedOutFolderName[] = "out";
// The old file a Replace keeps, beside the target.
inline constexpr char kThemedBackupSuffix[] = ".crescent-bak";
inline constexpr size_t kMaxThemedTargets = 64;
inline constexpr size_t kMaxThemedWarnings = 20;
// Runs are collected: a change waits this long for more before a pass runs.
inline constexpr int64_t kThemedCollectMs = 2000;
// The files a `themed-written` hook is told of: at most this many.
inline constexpr size_t kMaxThemedHookPaths = 128;
// A target file larger than this was never written by Crescent (an output is at most kMaxThemeTemplateOutputBytes).
inline constexpr size_t kMaxThemedTargetReadBytes = 1024u * 1024u;

// ---- local/themed.toml ----

enum class ThemedFollow { kProfile, kSpace };
const char* ThemedFollowName(ThemedFollow follow);  // "profile", "space"

struct ThemedTargetSpec {
  ThemedTargetSpec();
  ThemedTargetSpec(const ThemedTargetSpec&);
  ThemedTargetSpec(ThemedTargetSpec&&);
  ThemedTargetSpec& operator=(const ThemedTargetSpec&);
  ThemedTargetSpec& operator=(ThemedTargetSpec&&);
  ~ThemedTargetSpec();

  std::string name;           // [target.<name>]: a place name's shape
  std::string template_name;  // `template`: an output name such as "obsidian.css"
  std::string path;           // as written
  bool operator==(const ThemedTargetSpec&) const = default;
};

struct ThemedConfig {
  ThemedConfig();
  ThemedConfig(const ThemedConfig&);
  ThemedConfig(ThemedConfig&&);
  ThemedConfig& operator=(const ThemedConfig&);
  ThemedConfig& operator=(ThemedConfig&&);
  ~ThemedConfig();

  ThemedFollow follow = ThemedFollow::kProfile;
  std::vector<ThemedTargetSpec> targets;  // in file order, at most kMaxThemedTargets
  std::vector<std::string> warnings;      // one for each key that is not known, at most kMaxThemedWarnings
  size_t more_warnings = 0;
  // Every other mistake (a wrong type, a wrong value, a target without template or path, a name that is no name, too many targets, a file that is not a table) is an
  // error: the file is wrong as a whole, `targets` is empty, no target is written, and the records of what was written are kept as they are until it is mended.
  std::vector<std::string> errors;        // at most kMaxThemedWarnings
  size_t more_errors = 0;
};

// Reads the merged value of local/themed.toml (there is no shipped default). Never fails: an unknown key is a warning, any other mistake is an error (see ThemedConfig).
ThemedConfig ReadThemedConfig(const Value& root);

// ---- Where a target may be ----

// The folders a target must stay out of (all absolute, as this computer writes them; an empty one is not judged).
struct ThemedFolders {
  ThemedFolders();
  ThemedFolders(const ThemedFolders&);
  ThemedFolders(ThemedFolders&&);
  ThemedFolders& operator=(const ThemedFolders&);
  ThemedFolders& operator=(ThemedFolders&&);
  ~ThemedFolders();

  Os os = Os::kLinux;
  std::string app_bundle;     // the app, or the folder the program and its resources are in
  std::string data_folder;    // the browser's data folder (every Profile is inside it)
  std::string config_folder;  // only <config>/themed/out/ may be written inside it
};

struct ThemedPathJudgement {
  ThemedPathJudgement();
  ThemedPathJudgement(const ThemedPathJudgement&);
  ThemedPathJudgement(ThemedPathJudgement&&);
  ThemedPathJudgement& operator=(const ThemedPathJudgement&);
  ThemedPathJudgement& operator=(ThemedPathJudgement&&);
  ~ThemedPathJudgement();

  bool ok = false;
  ThemedReason reason = ThemedReason::kRefusedPath;
  std::string message;  // why, in words, when not ok
  std::string path;     // absolute, with this system's separators, when ok
};

// `text` as the file wrote it. It must be absolute after `~/` and {path:name} are filled in (`inputs` holds home and the names of local/paths.toml; `..` is
// refused), and lie outside the app bundle, the data folder and the config folder, except below <config>/themed/out/. Case is not told apart on macOS and Windows.
// The disk is not asked: a link that leads into one of those folders is the browser's to check (it asks again with the real path, JudgeThemedPath). On Windows every target
// is refused (NOT_ON_THIS_SYSTEM): Crescent writes no file there outside its own folder in this version.
ThemedPathJudgement JudgeThemedTargetPath(std::string_view text, const PlaceInputs& inputs, const ThemedFolders& folders);
// The second half alone, for an absolute path.
ThemedPathJudgement JudgeThemedPath(std::string_view absolute, const ThemedFolders& folders);

// Whether `path` is `folder` or below it (separators and, outside Linux, case are not told apart; the folders are compared by whole names).
bool ThemedPathInside(Os os, std::string_view path, std::string_view folder);
// Two paths that name the same file as far as text can tell (the same by ThemedPathInside both ways).
bool ThemedSamePath(Os os, std::string_view a, std::string_view b);

// ---- When a target may be written ----

struct ThemedTargetFacts {
  ThemedTargetFacts();
  ThemedTargetFacts(const ThemedTargetFacts&);
  ThemedTargetFacts(ThemedTargetFacts&&);
  ThemedTargetFacts& operator=(const ThemedTargetFacts&);
  ThemedTargetFacts& operator=(ThemedTargetFacts&&);
  ~ThemedTargetFacts();

  bool parent_is_folder = true;  // the folder the file goes in is there
  bool exists = false;           // something is at the path (a link counts, whatever it points to)
  bool plain_file = true;        // a regular file with one name, not a link; meaningful when `exists`
  bool safe = true;              // its owner is this user and it has no setuid, setgid or sticky bit; meaningful when `exists` and `plain_file`
  bool readable = true;          // its bytes could be read; meaningful when `exists` and `plain_file`
  std::string current_hash;      // SHA-256, in hex, of what is in it now ("" when it could not be read)
  std::string recorded_hash;     // what Crescent last wrote there ("" when it never did, the record is of another path, or the record could not be read)
  std::string output_hash;       // of what the template gives now
  std::string left_hash;         // what the file held when the person chose Leave ("" when they did not, or the record is of another path)
};

enum class ThemedAction {
  kWrite,      // write it
  kUnchanged,  // it already holds the output: nothing to write
  kLeave,      // it is not what Crescent wrote: left alone, and said so
  kRefuse,     // may not be written
};

struct ThemedDecision {
  ThemedDecision();
  ThemedDecision(const ThemedDecision&);
  ThemedDecision(ThemedDecision&&);
  ThemedDecision& operator=(const ThemedDecision&);
  ThemedDecision& operator=(ThemedDecision&&);
  ~ThemedDecision();

  ThemedAction action = ThemedAction::kRefuse;
  ThemedReason reason = ThemedReason::kNone;
  // Unchanged because the person chose Replace and the file already holds the output: the record is made now.
  bool adopt = false;
  // Left (TARGET_CHANGED) and the person has not answered for these bytes yet: Settings asks. False once they chose Leave, until the file changes again.
  bool ask = false;
};

// The hash rule (the plan's "Crescent replaces only what it wrote"). The folder must be there (NO_PARENT). A path that is not a plain file, or is a link, or has
// another name (TARGET_LINK), or belongs to another user or has a setuid, setgid or sticky bit (TARGET_UNSAFE). A file that is not there is written. A file that holds
// what Crescent last wrote is written over, or is as it should be when that is the output already. Any other file is left (TARGET_CHANGED): first use over an existing
// file, a file edited since, a missing or unreadable record, a file that cannot be read. A file that holds the output already is no exception: Crescent does not take a
// file it did not write, whatever it holds. `replace` is the person's answer to "Replace" for these very bytes (the caller has checked them): the file is written
// over whatever it holds (the browser keeps the old one first), or is only recorded when it holds the output.
ThemedDecision DecideThemedTarget(const ThemedTargetFacts& facts, bool replace = false);

// ---- Files that start passes ----

// A hook of `themed-written` may edit a template or `local/themed.toml`, and that starts another pass, whose files the hook may edit again. This bounds it. Every ask
// for a pass is told (NoteAsk) with the time; every pass that has run says how it ended and whether it wrote, and is told whether to run the hook (PassEnded); the
// caller says when it started the hook (HookStarted) and when it ended (HookEnded). An ask is taken to be the hook's doing when it comes while the hook is running (a
// hook that works for a while and then edits its template) or within kThemedHookEchoMs after it ended; the hook runs for at most kThemedHookEchoLimit such passes in a
// row, then is paused until an ask that does not follow it. A pass that was not started by such an ask, or an ask that does not follow the hook, starts the count again.
// A hook that never says it ended is taken to have ended kThemedHookRunMaxMs after it started. Times are milliseconds on any clock that does not go back.
inline constexpr int64_t kThemedHookEchoMs = 10000;
inline constexpr int64_t kThemedHookRunMaxMs = 60000;
inline constexpr int kThemedHookEchoLimit = 3;

class ThemedHookGuard {
 public:
  // An ask for a pass came (a look changed, a file changed, the browser started, a person's render).
  void NoteAsk(int64_t now_ms);
  // A pass finished, having written files or not: may the hook be run for it? Never when `wrote` is false.
  bool PassEnded(int64_t now_ms, bool wrote);
  // The hook was started (after PassEnded said yes), and it ended.
  void HookStarted(int64_t now_ms);
  void HookEnded(int64_t now_ms);
  bool paused() const { return paused_; }

 private:
  bool has_run_ = false;
  bool running_ = false;
  int64_t started_ms_ = 0;
  int64_t ended_ms_ = 0;
  bool follows_ = false;  // the asks of the pass that is coming were all of the hook's making
  bool any_ask_ = false;
  int echoes_ = 0;
  bool paused_ = false;
};

// ---- The hook ----

// `themed-written`: the full path of each file written in a pass, outputs first and then targets, at most kMaxThemedHookPaths (hooks.h).
std::vector<std::string> ThemedHookPaths(const ThemedStatus& status);

}  // namespace crescent::config
