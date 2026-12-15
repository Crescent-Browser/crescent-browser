// Copyright 2026 Crescent Authors. MIT License.
// The hooks folder as the disk shows it (issue #279, PR 6). The rules are in native/core/config/hooks.h; this gathers the facts they are given: owner, mode,
// access list, type, where a link goes and the first bytes of each file, and the same of every folder above it. Every function but HookPathText blocks, so none
// of them runs on the UI thread.
#ifndef CRESCENT_HOOK_FILES_H_
#define CRESCENT_HOOK_FILES_H_

#include <string>

#include "base/files/file_path.h"
#include <native/core/config/hooks.h>

namespace crescent {

// A path as a hook is given it: on macOS and Linux its own bytes, whatever they are.
std::string HookPathText(const base::FilePath& path);
// Whether this platform runs hooks (macOS and Linux for now).
bool HooksSupported();
// hooks/<event> and the files of hooks/<event>.d in the order they run, each with why it is skipped (or nothing). No last runs.
config::HookEventStatus ScanHookEvent(const base::FilePath& config_folder, config::HookEvent event);
// All five events, for config-status.json and Settings.
config::HooksStatus ScanHooks(const base::FilePath& config_folder);

}  // namespace crescent

#endif  // CRESCENT_HOOK_FILES_H_
