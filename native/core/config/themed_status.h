// Copyright 2026 Crescent Authors. MIT License.
// What a pass of the theme templates did, as config-status.json, `crescent theme render` and Settings tell it (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2).
// The browser fills a ThemedStatus while it renders and writes (chromium/crescent/themed_engine.h); this header only says what the words are. See themed.h for the
// rules that decide it and README.md ("Theme templates, the browser half").
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace crescent::config {

// Why a template's output or a target was not written, or was left. The codes are the words config-status.json uses; they never change.
enum class ThemedReason {
  kNone,
  kTargetChanged,   // TARGET_CHANGED: the file is not what Crescent last wrote, so it is left alone
  kTargetLink,      // TARGET_LINK: a symbolic link, a hard link, or not a regular file
  kNoParent,        // NO_PARENT: the folder the file goes in is not there
  kRefusedPath,     // REFUSED_PATH: the path may not be written (not absolute, inside the app, the data folder or the config folder, or a folder moved by a link)
  kNoTemplate,      // NO_TEMPLATE: the target names a template that is not there
  kTemplateError,   // TEMPLATE_ERROR: the template did not render, so its last good output stays
  kWriteFailed,     // WRITE_FAILED: the file system refused or the write did not finish; the old file is as it was
  kDuplicatePath,   // DUPLICATE_PATH: another target already writes that file
  kNoPlace,         // NO_PLACE: the path names a {path:name} this computer does not have
  kBackupExists,    // BACKUP_EXISTS: Replace would keep the old file as <file>.crescent-bak, and one is there
  kTargetUnsafe,    // TARGET_UNSAFE: the file is another user's, has a setuid, setgid or sticky bit, or its type cannot be learned
  kNotOnThisSystem, // NOT_ON_THIS_SYSTEM: Crescent writes no targets on Windows yet (the outputs in themed/out/ it does)
  kNoExchange,      // NO_EXCHANGE: the file system cannot swap two files at once, and a file of the person's is never replaced in any other way
};
const char* ThemedReasonCode(ThemedReason reason);     // "TARGET_CHANGED"; "" for kNone
const char* ThemedReasonMessage(ThemedReason reason);  // a plain sentence; "" for kNone

// What one file came to in a pass.
enum class ThemedState {
  kUnchanged,   // it holds what the template gives: nothing written
  kWritten,     // written now
  kWouldWrite,  // a check, or a pass that writes nothing: it would be written
  kLeft,        // left alone (the file was changed by something else)
  kRefused,     // may not be written at all
  kFailed,      // the write was tried and did not finish
};
const char* ThemedStateName(ThemedState state);  // "unchanged", "written", "would-write", "left", "refused", "failed"

// One template, and its file in themed/out/.
struct ThemedTemplateStatus {
  ThemedTemplateStatus();
  ThemedTemplateStatus(const ThemedTemplateStatus&);
  ThemedTemplateStatus(ThemedTemplateStatus&&);
  ThemedTemplateStatus& operator=(const ThemedTemplateStatus&);
  ThemedTemplateStatus& operator=(ThemedTemplateStatus&&);
  ~ThemedTemplateStatus();

  std::string name;    // "obsidian.css.tpl"
  std::string output;  // "obsidian.css"
  std::string source;  // "shipped" or "user"
  bool ok = false;     // it rendered
  size_t line = 0;     // where it failed, from 1; 0 when it did not fail in its text
  size_t column = 0;
  std::string error;   // why it did not render (or could not be read)
  std::string path;    // the file in themed/out/, when it rendered
  ThemedState state = ThemedState::kUnchanged;
  ThemedReason reason = ThemedReason::kNone;
  bool operator==(const ThemedTemplateStatus&) const = default;
};

// One [target.<name>] of local/themed.toml.
struct ThemedTargetStatus {
  ThemedTargetStatus();
  ThemedTargetStatus(const ThemedTargetStatus&);
  ThemedTargetStatus(ThemedTargetStatus&&);
  ThemedTargetStatus& operator=(const ThemedTargetStatus&);
  ThemedTargetStatus& operator=(ThemedTargetStatus&&);
  ~ThemedTargetStatus();

  std::string name;
  std::string template_name;  // the output name it asked for
  std::string path;           // as written
  std::string resolved;       // after ~ and {path:name}; empty when it did not resolve
  ThemedState state = ThemedState::kRefused;
  ThemedReason reason = ThemedReason::kNone;
  std::string message;        // reason, in words, where there is one
  // For a file that is not what Crescent wrote (state left, reason TARGET_CHANGED): the SHA-256 of what it held when it was judged. Settings shows Replace and Leave
  // with it, and a Replace is done only if the file still holds exactly that.
  std::string seen;
  // False when the person chose Leave for what `seen` is: it is reported and is not asked about again until the file (or the target) changes.
  bool asking = true;
  // The file the question is about, as the pass saw it: its identity (device and inode), with `seen` its bytes and `resolved` its name. A Replace or a Leave carries all of
  // them back, and is used only if every one is still so.
  unsigned long long seen_device = 0;
  unsigned long long seen_inode = 0;
  bool operator==(const ThemedTargetStatus&) const = default;
};

struct ThemedStatus {
  ThemedStatus();
  ThemedStatus(const ThemedStatus&);
  ThemedStatus(ThemedStatus&&);
  ThemedStatus& operator=(const ThemedStatus&);
  ThemedStatus& operator=(ThemedStatus&&);
  ~ThemedStatus();

  std::string follow = "profile";  // "profile" or "space"
  bool checked = false;            // a check: nothing was written
  std::vector<ThemedTemplateStatus> templates;
  std::vector<ThemedTargetStatus> targets;
  std::vector<std::string> warnings;  // local/themed.toml, the folder and the templates that were passed over
  size_t more_warnings = 0;
  size_t files_written = 0;           // files written in this pass: outputs and targets
  // local/themed.toml could not be read or does not parse: no target is written, the outputs still are. Empty when it is fine (or not there).
  std::string targets_error;
  // A target was written and the record of it could not be saved: it may be reported as changed by something else at the next pass.
  bool record_failed = false;
  // The `themed-written` hook is not run: files it changed started pass after pass (themed.h, ThemedHookGuard). Until a change that did not follow it.
  bool hook_paused = false;
  bool operator==(const ThemedStatus&) const = default;
};

// {"follow": "profile", "templates": [...], "targets": [...], "warnings": [...]}, two spaces for each level, its closing brace under `base_indent` spaces: 2 for the
// `themed` key of config-status.json, 0 alone.
std::string BuildThemedJson(const ThemedStatus& status, int base_indent = 0);

// True when something went wrong that the person has to fix: a template that does not render or cannot be read, a target that is refused or failed or names no
// template, a local/themed.toml that does not read, a record that was not saved, a hook that was paused. A file left because something else changed it
// (TARGET_CHANGED) is reported and is not a problem.
bool ThemedHasProblem(const ThemedStatus& status);

// One line for Settings, or empty when everything is as it should be: "templates: obsidian.css.tpl, line 3: unknown name (and 1 more)".
std::string ThemedStatusLine(const ThemedStatus& status);

}  // namespace crescent::config
