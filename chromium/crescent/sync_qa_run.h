// Copyright 2026 Crescent Authors. MIT License.
// When a QA switch of sync is honoured (the Hub's and the joined computer's: tools/windows-sync-qa.mjs and the chromium-*-qa.mjs scripts). Included by browser code only.
#ifndef CRESCENT_SYNC_QA_RUN_H_
#define CRESCENT_SYNC_QA_RUN_H_

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include "base/path_service.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/chrome_paths_internal.h"
#include "crescent/sync_qa_folder.h"
#endif

namespace crescent {

// Never in an official (release) build, and only with --use-mock-keychain. On Windows that switch changes nothing (the key there is a random one for each data folder, kept in the folder's Local State and
// sealed with DPAPI for this Windows account), so what keeps a test run away from the person's own data is a data folder of its own: one this browser marked for test runs while it held nothing of a
// person's (crescent/sync_qa_folder.h), and not the usual one.
inline bool SyncQaRun(const char* qa_switch) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  if (!command.HasSwitch(qa_switch) || !command.HasSwitch("use-mock-keychain")) return false;
#if BUILDFLAG(IS_WIN)
  base::FilePath used, usual;
  if (command.GetSwitchValuePath("user-data-dir").empty() || !base::PathService::Get(chrome::DIR_USER_DATA, &used) || !chrome::GetDefaultUserDataDirectory(&usual)) return false;
  if (base::FilePath::CompareEqualIgnoreCase(used.StripTrailingSeparators().value(), usual.StripTrailingSeparators().value())) return false;
  // Looked at once: by what the folders are on the disk, so the usual one reached through a link is still the usual one.
  static const bool is_usual = SameFolder(used, usual);
  return !is_usual && !SyncQaRunFolder().empty();
#else
  return true;
#endif
#else
  return false;
#endif
}

// A test of the Hub's move between two browsers of one computer (tools/chromium-hub-move-qa.mjs). On Windows a test run's Hub listens on 127.0.0.1 only (phone_sync.cc), so the new Hub is offered
// there and a joined computer may go there. A Mac's test goes over the computer's own network address.
inline bool SyncQaLoopbackMove() {
#if BUILDFLAG(IS_WIN)
  return SyncQaRun("crescent-hub-move-qa");
#else
  return false;
#endif
}

// The file a QA switch is about, empty when there is none. On Windows the switch's value names nothing: each file has its own name in the run's folder, inside the data
// folder, so no switch reaches anything outside it. Elsewhere it is the path the switch gives.
inline base::FilePath SyncQaFile(const char* qa_switch, const char* name) {
#if BUILDFLAG(IS_WIN)
  return SyncQaRun(qa_switch) ? SyncQaRunFolder().AppendASCII(name) : base::FilePath();
#else
  return base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(qa_switch);
#endif
}

}  // namespace crescent

#endif  // CRESCENT_SYNC_QA_RUN_H_
