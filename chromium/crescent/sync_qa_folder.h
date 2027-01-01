// Copyright 2026 Crescent Authors. MIT License.
// Which data folder a test run of sync may work in (crescent/sync_qa_run.h). Nothing on a command line says that a folder is nobody's: one that is
// a person's other data folder, or a link to their usual one, looks like any other. So a test run's folder has a mark in it. On Windows the browser itself marks
// a data folder, at a start that finds nothing of a person's in it, and only a folder it marked is a test run's. The files of a run are in one folder inside it,
// by fixed names. On macOS the test scripts write the mark, and it is asked for where a test run edits a library or writes it to a trace.
#ifndef CRESCENT_SYNC_QA_FOLDER_H_
#define CRESCENT_SYNC_QA_FOLDER_H_

#include <string>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "build/build_config.h"

namespace crescent {

inline constexpr char kSyncQaFolderName[] = "Crescent Sync QA";
inline constexpr char kSyncQaMarkName[] = "mark";

// A test of the joined computer's sync edits the library that is open and writes what is in it to a trace. The switches alone allow neither: the data folder has
// to hold the mark, and so does the folder a Hub has to be paired in to count as a test Hub by its own word (sync_replica_service.cc). All of these block.
inline bool HasSyncQaMark(const base::FilePath& user_data_dir) {
  return !user_data_dir.empty() && base::PathExists(user_data_dir.AppendASCII(kSyncQaFolderName).AppendASCII(kSyncQaMarkName));
}

// The edits a test has written to `file`, read once and deleted. "" when there are none, and in a data folder with no mark (the file is left there).
inline std::string TakeSyncQaEdits(const base::FilePath& user_data_dir, const base::FilePath& file) {
  std::string text;
  if (!HasSyncQaMark(user_data_dir) || !base::PathExists(file) || !base::ReadFileToString(file, &text)) return std::string();
  base::DeleteFile(file);
  return text;
}

// One line added to a trace. Nothing in a data folder with no mark.
inline void AddSyncQaTrace(const base::FilePath& user_data_dir, const base::FilePath& file, const std::string& line) {
  if (!HasSyncQaMark(user_data_dir)) return;
  base::File out(file, base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
  if (!out.IsValid()) return;
  const std::string text = line + "\n";
  out.WriteAtCurrentPos(base::as_byte_span(text));
}

}  // namespace crescent

#if BUILDFLAG(IS_WIN)

namespace base {
class CommandLine;
}

namespace crescent {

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
