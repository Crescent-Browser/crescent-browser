// Copyright 2026 Crescent Authors. MIT License.
// Which data folder a test run of sync may work in, on Windows (crescent/sync_qa_run.h). Nothing on a command line says that a folder is nobody's: one that is
// a person's other data folder, or a link to their usual one, looks like any other. So the browser itself marks a data folder, at a start that finds nothing of a
// person's in it, and only a folder it marked is a test run's. The files of a run are in one folder inside it, by fixed names.
#ifndef CRESCENT_SYNC_QA_FOLDER_H_
#define CRESCENT_SYNC_QA_FOLDER_H_

#include "base/files/file_path.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)

namespace base {
class CommandLine;
}

namespace crescent {

inline constexpr char kSyncQaFolderName[] = "Crescent Sync QA";
inline constexpr char kSyncQaMarkName[] = "mark";

// Whether `user_data_dir` is a test run's: it has the mark made for it, or it holds no Profile and nothing of sync, and is marked now. The mark names the folder
// by what it is on the disk (volume and file id), so a mark that is copied elsewhere marks nothing. Blocks.
bool AcceptSyncQaFolder(const base::FilePath& user_data_dir);

// Once, at the start, before a Profile is made. Does nothing unless the command line asks for a test run of sync, and nothing in an official build.
void StartSyncQaRun(const base::FilePath& user_data_dir);

// The folder of the run's files; empty when StartSyncQaRun did not accept the data folder.
base::FilePath SyncQaRunFolder();

// For a process about to be launched: a run that was accepted and names a sync server on this computer (--crescent-sync-origin-qa) tells the process that server
// (cloud_endpoints.h: kSyncQaEndpointSwitch), for the network service's request policy. Nothing otherwise.
void ForwardSyncQaRun(base::CommandLine* child);

// Whether both lead to one folder on the disk, by whatever names and through whatever links. False when either cannot be looked at.
bool SameFolder(const base::FilePath& a, const base::FilePath& b);

}  // namespace crescent

#endif  // BUILDFLAG(IS_WIN)

#endif  // CRESCENT_SYNC_QA_FOLDER_H_
