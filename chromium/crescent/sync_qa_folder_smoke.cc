// Copyright 2026 Crescent Authors. MIT License.
// Which data folder a test run of sync may work in (sync_qa_folder.h), on Windows: one the browser marked while it held nothing of a person's, and no other, by
// whatever name it is reached. Synthetic files in a temporary folder.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "crescent/sync_qa_folder.h"

namespace {

int checks = 0;

#define CHECK_TEST(condition)                                                                      \
  do {                                                                                             \
    ++checks;                                                                                      \
    if (!(condition)) {                                                                            \
      std::fprintf(stderr, "Failed at line %d: %s (last error %lu)\n", __LINE__, #condition, ::GetLastError()); \
      std::exit(1);                                                                                \
    }                                                                                              \
  } while (false)

bool Junction(const base::FilePath& link, const base::FilePath& target) {
  std::wstring line = L"cmd.exe /d /c mklink /J \"" + link.value() + L"\" \"" + target.value() + L"\" >nul";
  STARTUPINFOW startup = {sizeof(startup)};
  PROCESS_INFORMATION process = {};
  if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return false;
  ::WaitForSingleObject(process.hProcess, 30000);
  DWORD code = 1;
  ::GetExitCodeProcess(process.hProcess, &code);
  ::CloseHandle(process.hThread);
  ::CloseHandle(process.hProcess);
  return code == 0;
}

base::FilePath QaFolder(const base::FilePath& data) {
  return data.AppendASCII(crescent::kSyncQaFolderName);
}

void Folders(const base::FilePath& root) {
  // New: marked, and it stays a test run's after the browser has filled it.
  const base::FilePath fresh = root.AppendASCII("fresh");
  CHECK_TEST(base::CreateDirectory(fresh) && base::WriteFile(fresh.AppendASCII("Local State"), "{}") && base::CreateDirectory(fresh.AppendASCII("Crashpad")));
  CHECK_TEST(crescent::AcceptSyncQaFolder(fresh));
  CHECK_TEST(base::CreateDirectory(fresh.AppendASCII("Default")) && base::WriteFile(fresh.AppendASCII("Default").AppendASCII("Preferences"), "{}"));
  CHECK_TEST(crescent::AcceptSyncQaFolder(fresh));

  // A person's: a Profile, by either name or by its file, or anything sync keeps. Nothing is made there.
  int number = 0;
  for (const char* held : {"Default", "Profile 3", "Guest Profile", "Another name", "Crescent Sync"}) {
    const base::FilePath theirs = root.AppendASCII("theirs-" + std::to_string(number++));
    CHECK_TEST(base::CreateDirectory(theirs.AppendASCII(held)));
    if (std::string(held) == "Another name") CHECK_TEST(base::WriteFile(theirs.AppendASCII(held).AppendASCII("Preferences"), "{}"));
    CHECK_TEST(!crescent::AcceptSyncQaFolder(theirs));
    CHECK_TEST(!base::PathExists(QaFolder(theirs)));
  }

  // A mark copied there marks nothing.
  const base::FilePath real = root.AppendASCII("theirs-0");
  std::string mark;
  CHECK_TEST(base::ReadFileToString(QaFolder(fresh).AppendASCII(crescent::kSyncQaMarkName), &mark));
  CHECK_TEST(base::CreateDirectory(QaFolder(real)) && base::WriteFile(QaFolder(real).AppendASCII(crescent::kSyncQaMarkName), mark));
  CHECK_TEST(!crescent::AcceptSyncQaFolder(real));

  // By another name: a link to a person's folder is that folder, and so is a link to the run's.
  const base::FilePath to_real = root.AppendASCII("to-real"), to_fresh = root.AppendASCII("to-fresh");
  CHECK_TEST(Junction(to_real, root.AppendASCII("theirs-1")) && Junction(to_fresh, fresh));
  CHECK_TEST(!crescent::AcceptSyncQaFolder(to_real));
  CHECK_TEST(crescent::AcceptSyncQaFolder(to_fresh));
  CHECK_TEST(crescent::SameFolder(to_real, root.AppendASCII("theirs-1")) && !crescent::SameFolder(to_real, fresh) && !crescent::SameFolder(root.AppendASCII("none"), fresh));

  // The run's folder of files may not be a link.
  const base::FilePath linked = root.AppendASCII("linked");
  CHECK_TEST(base::CreateDirectory(linked) && Junction(QaFolder(linked), QaFolder(fresh)));
  CHECK_TEST(!crescent::AcceptSyncQaFolder(linked));
}

// What a test run of the joined computer reads and writes: nothing in a folder with no mark, whoever asks, and both once the folder has it.
void MarkedOnly(const base::FilePath& root) {
  const base::FilePath data = root.AppendASCII("edits"), edits = root.AppendASCII("client-edits.json"), trace = root.AppendASCII("client-trace.jsonl");
  CHECK_TEST(base::CreateDirectory(data) && base::WriteFile(edits, "[1]"));
  crescent::AddSyncQaTrace(data, trace, "{}");
  CHECK_TEST(crescent::TakeSyncQaEdits(data, edits).empty() && base::PathExists(edits) && !base::PathExists(trace));
  CHECK_TEST(crescent::TakeSyncQaEdits(base::FilePath(), edits).empty() && base::PathExists(edits));
  CHECK_TEST(crescent::AcceptSyncQaFolder(data));
  crescent::AddSyncQaTrace(data, trace, "{}");
  crescent::AddSyncQaTrace(data, trace, "[]");
  std::string written;
  CHECK_TEST(crescent::TakeSyncQaEdits(data, edits) == "[1]" && !base::PathExists(edits));
  CHECK_TEST(base::ReadFileToString(trace, &written) && written == "{}\n[]\n");
}

// Each kind of test run's start marks an empty folder, the run of a PC on Crescent Cloud too; a start that asks for no run does not.
void Starts(const base::FilePath& root) {
#if !defined(OFFICIAL_BUILD)
  base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  command.AppendSwitch("use-mock-keychain");
  int number = 0;
  for (const char* run : {"", "crescent-phone-sync-qa", "crescent-join-hub-qa", "crescent-sync-origin-qa"}) {
    const base::FilePath data = root.AppendASCII("start-" + std::to_string(number++));
    CHECK_TEST(base::CreateDirectory(data));
    if (*run) command.AppendSwitch(run);
    crescent::StartSyncQaRun(data);
    CHECK_TEST(crescent::SyncQaRunFolder().empty() == !*run);
    CHECK_TEST(base::PathExists(QaFolder(data)) == !!*run);
    // A launched process is told the run's sync server only by an accepted run that names one.
    base::CommandLine child(base::CommandLine::NO_PROGRAM);
    crescent::ForwardSyncQaRun(&child);
    CHECK_TEST(!child.HasSwitch("crescent-sync-qa-endpoint"));
    command.AppendSwitchASCII("crescent-sync-origin-qa", "http://127.0.0.1:8787");
    crescent::ForwardSyncQaRun(&child);
    CHECK_TEST(child.HasSwitch("crescent-sync-qa-endpoint") == !!*run);
    command.RemoveSwitch("crescent-sync-origin-qa");
    if (*run) command.RemoveSwitch(run);
  }
#endif
}

}  // namespace

int main() {
  base::CommandLine::Init(0, nullptr);
  base::ScopedTempDir temp;
  CHECK_TEST(temp.CreateUniqueTempDir());
  Folders(temp.GetPath());
  MarkedOnly(temp.GetPath());
  Starts(temp.GetPath());
  std::printf("%d checks, 0 failures\n", checks);
}
