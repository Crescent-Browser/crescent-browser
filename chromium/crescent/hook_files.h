// Copyright 2026 Crescent Authors. MIT License.
// The hooks folder as the disk shows it (issue #279, PR 6). The rules are in native/core/config/hooks.h; this gathers the facts they are given: owner, mode,
// access list, type, where a link goes and the first bytes of each file, and the same of every folder above it. Every function here but HooksSupported blocks, so
// none of them runs on the UI thread.
#ifndef CRESCENT_HOOK_FILES_H_
#define CRESCENT_HOOK_FILES_H_

#include <string>

#include "base/files/file_path.h"
#include "crescent/program_files.h"
#include <native/core/config/hooks.h>

namespace crescent {

// HookPathText, and the facts about one file and the folders above it (AddFolderChain, GatherFileFacts), are in crescent/program_files.h: programs are checked with
// them too.

// Whether this platform runs hooks (macOS and Linux for now).
bool HooksSupported();
// hooks/<event> and the files of hooks/<event>.d in the order they run, each with why it is skipped (or nothing). No last runs.
config::HookEventStatus ScanHookEvent(const base::FilePath& config_folder, config::HookEvent event);
// All five events, for config-status.json and Settings.
config::HooksStatus ScanHooks(const base::FilePath& config_folder);

}  // namespace crescent

#endif  // CRESCENT_HOOK_FILES_H_
