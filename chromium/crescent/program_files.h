// Copyright 2026 Crescent Authors. MIT License.
// What the disk says about a file that Crescent may run, or that says what to run: owner, mode, access list, type, where a link goes, the first bytes, and the same of
// every folder above it (docs/plans/v0.2/files-and-rules.md 0.5). Hooks (crescent/hook_files.h) and programs (crescent/script_runner.h) share it; the rules that read
// the facts are in native/core/config/hooks.h and program_rules.h. Every function but HookPathText blocks, so none of them runs on the UI thread.
//
// POSIX only. Elsewhere nothing is looked at: a file's type is "cannot be looked at", which no rule lets run.
#ifndef CRESCENT_PROGRAM_FILES_H_
#define CRESCENT_PROGRAM_FILES_H_

#include <map>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include <native/core/config/hooks.h>

namespace crescent {

// A path as a hook or a program is given it: on macOS and Linux its own bytes, whatever they are.
std::string HookPathText(const base::FilePath& path);

// The names a hook or a program inherits that this browser has (config::kInheritedHookEnvironment, and on Linux the desktop session's). Reads the environment; the rules
// that choose among them are config::HookEnvironment and config::ProgramEnvironment.
std::map<std::string, std::string> InheritedBrowserEnvironment();

// `folder` and every folder above it, both as the path names them and as they really are (a link on the way is looked at where it goes), added to `chain`.
void AddFolderChain(const base::FilePath& folder, std::vector<config::HookFolderFacts>* chain);

// The facts about `path`, with `folders` as the folders above it (a link's target adds its own). A link is looked at as itself and as where it goes.
config::HookFileFacts GatherFileFacts(const base::FilePath& path, const std::vector<config::HookFolderFacts>& folders);

// The same, with the folders above `path` gathered here.
config::HookFileFacts GatherFileFactsWithFolders(const base::FilePath& path);

}  // namespace crescent

#endif  // CRESCENT_PROGRAM_FILES_H_
