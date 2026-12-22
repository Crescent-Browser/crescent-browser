// Copyright 2026 Crescent Authors. MIT License.
// When a QA switch of sync is honoured (the Hub's and the joined computer's: tools/windows-sync-qa.mjs and the chromium-*-qa.mjs scripts). Included by browser code only.
#ifndef CRESCENT_SYNC_QA_RUN_H_
#define CRESCENT_SYNC_QA_RUN_H_

#include "base/command_line.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include "base/files/file_path.h"
#include "base/path_service.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/chrome_paths_internal.h"
#endif

namespace crescent {

// Never in an official (release) build, and only with --use-mock-keychain. On Windows that switch changes nothing (the key there is a random one for each data folder, kept in the folder's Local State and
// sealed with DPAPI for this Windows account), so what keeps a test run away from the person's own data is a data folder of its own: the one in use must not be the usual one.
inline bool SyncQaRun(const char* qa_switch) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  if (!command.HasSwitch(qa_switch) || !command.HasSwitch("use-mock-keychain")) return false;
#if BUILDFLAG(IS_WIN)
  base::FilePath used, usual;
  if (command.GetSwitchValuePath("user-data-dir").empty() || !base::PathService::Get(chrome::DIR_USER_DATA, &used) || !chrome::GetDefaultUserDataDirectory(&usual)) return false;
  return !base::FilePath::CompareEqualIgnoreCase(used.StripTrailingSeparators().value(), usual.StripTrailingSeparators().value());
#else
  return true;
#endif
#else
  return false;
#endif
}

}  // namespace crescent

#endif  // CRESCENT_SYNC_QA_RUN_H_
