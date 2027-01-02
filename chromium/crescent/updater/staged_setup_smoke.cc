// Copyright 2026 Crescent Authors. MIT License.
// The half of a Windows update that runs in setup.exe (staged_setup_win.h): what counts as a finished staging, whose turn it is, and that the browser comes
// back when the person asked for it. In temporary folders: copies of this program stand in for the browser ("chrome.exe --stay" runs until a file tells it to
// end, "chrome.exe ... --restore-last-session" writes down that it was opened, and how). Nothing that is installed is looked at.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "crescent/updater/staged_setup_win.h"

using namespace crescent::updater;

namespace {

int checks = 0;

#define CHECK_TEST(condition)                                                                                   \
  do {                                                                                                          \
    ++checks;                                                                                                   \
    if (!(condition)) {                                                                                         \
      std::fprintf(stderr, "Failed at line %d: %s (last error %lu)\n", __LINE__, #condition, ::GetLastError()); \
      std::exit(1);                                                                                             \
    }                                                                                                           \
  } while (false)

base::FilePath Self() {
  base::FilePath self;
  base::PathService::Get(base::FILE_EXE, &self);
  return self;
}

// One installed browser with its product folder, and a release staged beside it.
struct Place {
  base::ScopedTempDir temp;
  base::FilePath product, application, versions, staging;

  explicit Place(const char* installed = "0.1.6", const char* staged = "0.1.7") {
    CHECK_TEST(temp.CreateUniqueTempDir());
    product = temp.GetPath().Append(L"Crescent Test");
    application = product.Append(L"Application");
    versions = application.Append(L"160.0.1.2");
    staging = product.Append(L".CrescentUpdate-abc");
    CHECK_TEST(base::CreateDirectory(versions) && base::CopyFile(Self(), application.Append(L"chrome.exe")));
    CHECK_TEST(base::WriteFile(versions.Append(L"chrome.dll"), "old"));
    if (*installed) CHECK_TEST(base::WriteFile(versions.Append(L"crescent-version"), installed));
    const base::FilePath inside = staging.Append(L"source\\Chrome-bin\\160.0.1.2");
    CHECK_TEST(base::CreateDirectory(inside) && base::WriteFile(inside.Append(L"chrome.dll"), "new"));
    CHECK_TEST(base::WriteFile(staging.Append(L"source\\Chrome-bin\\chrome.exe"), "new"));
    CHECK_TEST(base::WriteFile(staging.Append(L"source\\chrome.7z"), "the archive inside the installer"));
    if (*staged) CHECK_TEST(base::WriteFile(inside.Append(L"crescent-version"), staged) && base::WriteFile(inside.Append(L"crescent-update-build"), "8"));
  }
  bool Finish() { return FinishStaging(staging, Self(), "CrescentBrowser.Dev"); }

  base::Process OpenBrowser(const wchar_t* stop) {
    base::CommandLine command(application.Append(L"chrome.exe"));
    command.AppendSwitchPath("stay", temp.GetPath().Append(stop));
    base::Process process = base::LaunchProcess(command, base::LaunchOptions());
    CHECK_TEST(process.IsValid());
    while (!base::PathExists(temp.GetPath().Append(std::wstring(stop) + L".up"))) base::PlatformThread::Sleep(base::Milliseconds(10));
    return process;
  }
  void Quit(const wchar_t* stop) { base::WriteFile(temp.GetPath().Append(stop), ""); }
  void StagedBy(const base::Process& browser) { base::WriteFile(staging.Append(L".staging.pid"), base::NumberToString(browser.Pid())); }
  void AskForRestart() { base::WriteFile(staging.Append(L"relaunch"), "--user-data-dir=C:\\a b\n--restore-last-session\n--flag\nnot a switch\n"); }
  // What the opened browser was given; empty when none was opened within a few seconds.
  std::string Opened(int tenths = 100) {
    std::string text;
    for (int i = 0; i < tenths && !base::ReadFileToString(application.Append(L"opened"), &text); ++i) base::PlatformThread::Sleep(base::Milliseconds(100));
    return text;
  }
};

void Folders() {
  Place place;
  CHECK_TEST(!MayStageInto(place.staging));  // something is unpacked in it
  const base::FilePath fresh = place.product.Append(L".CrescentUpdate-fresh");
  CHECK_TEST(!MayStageInto(fresh) && base::CreateDirectory(fresh) && MayStageInto(fresh));
  const base::FilePath other = place.product.Append(L"Somewhere");
  CHECK_TEST(base::CreateDirectory(other) && !MayStageInto(other) && !MayStageInto(base::FilePath(L".CrescentUpdate-abc")) && !MayStageInto(base::FilePath()));

  CHECK_TEST(!ReadStagedFacts(place.staging));
  CHECK_TEST(place.Finish());
  const auto facts = ReadStagedFacts(place.staging);
  CHECK_TEST(facts && facts->app_id == "CrescentBrowser.Dev" && facts->version == "0.1.7" && facts->build == 8);
  CHECK_TEST(base::PathExists(place.staging.Append(L"setup.exe")) && !base::PathExists(place.staging.Append(L"source\\chrome.7z")));
  CHECK_TEST(!MayStageInto(place.staging));

  Place nameless("0.1.6", "");  // a development build's installer: it names no release
  CHECK_TEST(!nameless.Finish() && !ReadStagedFacts(nameless.staging));
  Place empty;
  CHECK_TEST(base::DeleteFile(empty.staging.Append(L"source\\Chrome-bin\\160.0.1.2\\chrome.dll")) && !empty.Finish());
}

void Releases() {
  Place place;
  const InstalledRelease now = FindInstalledRelease(place.application);
  CHECK_TEST(now.folder == place.versions && now.version == "0.1.6" && now.build == 0);
  // The newest version folder that holds a browser: by number, and not one that is only half gone.
  const base::FilePath newer = place.application.Append(L"160.0.1.10"), half = place.application.Append(L"161.0.0.0");
  CHECK_TEST(base::CreateDirectory(newer) && base::WriteFile(newer.Append(L"chrome.dll"), "") && base::CreateDirectory(half));
  CHECK_TEST(base::WriteFile(newer.Append(L"crescent-version"), "0.1.9\r\n") && base::WriteFile(newer.Append(L"crescent-update-build"), "12\r\n"));
  const InstalledRelease later = FindInstalledRelease(place.application);
  CHECK_TEST(later.folder == newer && later.version == "0.1.9" && later.build == 12);
  CHECK_TEST(FindInstalledRelease(place.product).folder.empty());

  const base::FilePath inside = place.staging.Append(L"source\\Chrome-bin\\160.0.1.2");
  CHECK_TEST(HoldsAnotherRelease(inside, place.versions));
  CHECK_TEST(!HoldsAnotherRelease(inside, inside));
  CHECK_TEST(base::WriteFile(place.versions.Append(L"crescent-version"), "0.1.7") && HoldsAnotherRelease(inside, place.versions));  // another build of it
  CHECK_TEST(base::WriteFile(place.versions.Append(L"crescent-update-build"), "8") && !HoldsAnotherRelease(inside, place.versions));
}

// The ordinary way: the browser runs, asks for a restart and quits; then it is this update's turn, and the browser is opened with the switches it had.
void WaitsAndOpens() {
  Place place;
  CHECK_TEST(place.Finish());
  CHECK_TEST(!ApplicationInUse(place.application));
  const base::Process browser = place.OpenBrowser(L"stop");
  CHECK_TEST(ApplicationInUse(place.application));
  CHECK_TEST(RunsProgram(browser.Pid(), place.application.Append(L"chrome.exe")) && !RunsProgram(browser.Pid(), Self()));
  place.StagedBy(browser);
  base::TimeTicks asked;
  std::thread person([&] {
    base::PlatformThread::Sleep(base::Milliseconds(700));
    place.AskForRestart();
    asked = base::TimeTicks::Now();
    place.Quit(L"stop");
  });
  {
    StagedUpdate update(place.staging, place.application);
    CHECK_TEST(update.active() && update.source() == place.staging.Append(L"source"));
    CHECK_TEST(ReadPidFile(place.staging.Append(L".swap.pid")) == ::GetCurrentProcessId());
    CHECK_TEST(update.WaitForTurn());
    const base::TimeDelta waited = base::TimeTicks::Now() - asked;
    person.join();
    CHECK_TEST(!browser.IsRunning());
    std::printf("its turn %d ms after the browser was told to quit\n", static_cast<int>(waited.InMilliseconds()));
    CHECK_TEST(update.StillDue());
    CHECK_TEST(place.Opened(5).empty());  // not before the files are in place
    update.set_installed(true);
  }
  const std::string opened = place.Opened();
  CHECK_TEST(opened.find("--user-data-dir=\"C:\\a b\"") != std::string::npos && opened.find("--flag") != std::string::npos);
  CHECK_TEST(opened.find("not a switch") == std::string::npos);
  CHECK_TEST(opened.find("--restore-last-session") == opened.rfind("--restore-last-session"));
  CHECK_TEST(!ReadStagedFacts(place.staging) && !base::PathExists(place.staging.Append(L"relaunch")) && !base::PathExists(place.staging.Append(L"source")));
}

// A plain quit installs and opens nothing; so does an installation that failed, which leaves nothing to try over and over.
void OpensNothingUnasked() {
  for (const bool installed : {true, false}) {
    Place place;
    CHECK_TEST(place.Finish());
    {
      StagedUpdate update(place.staging, place.application);
      CHECK_TEST(update.WaitForTurn());
      update.set_installed(installed);
      if (!installed) CHECK_TEST(update.MayTryAgain());
    }
    CHECK_TEST(place.Opened(10).empty() && !ReadStagedFacts(place.staging));
  }
}

void NothingToDo() {
  Place same("0.1.7");
  CHECK_TEST(same.Finish());
  same.AskForRestart();
  {
    StagedUpdate update(same.staging, same.application);
    CHECK_TEST(!update.WaitForTurn());  // another browser's update was faster
  }
  CHECK_TEST(!same.Opened().empty());  // the person who asked still gets the browser

  Place gone;
  CHECK_TEST(gone.Finish() && base::DeletePathRecursively(gone.application));
  gone.AskForRestart();
  {
    StagedUpdate update(gone.staging, gone.application);
    CHECK_TEST(!update.WaitForTurn());  // uninstalled
  }
  CHECK_TEST(!base::PathExists(gone.application));

  // A folder that is not this browser's, or was not finished: nothing in it is touched.
  Place place, other;
  CHECK_TEST(place.Finish());
  place.AskForRestart();
  {
    StagedUpdate update(place.staging, other.application);
    CHECK_TEST(update.active() && !update.WaitForTurn());
  }
  CHECK_TEST(ReadStagedFacts(place.staging) && base::PathExists(place.staging.Append(L"relaunch")) && other.Opened(5).empty());
  {
    StagedUpdate update(base::FilePath(), other.application);
    CHECK_TEST(!update.active());
  }
}

// The uninstaller takes a waiting update away with the browser.
void Uninstalled() {
  Place place;
  CHECK_TEST(place.Finish());
  const base::Process browser = place.OpenBrowser(L"stop");  // (not the one that staged it: the files are in use)
  std::thread uninstaller([&] {
    base::PlatformThread::Sleep(base::Milliseconds(500));
    RemoveStagedUpdates(place.product);
  });
  {
    StagedUpdate update(place.staging, place.application);
    CHECK_TEST(!update.WaitForTurn());
  }
  uninstaller.join();
  CHECK_TEST(!base::PathExists(place.staging) && base::PathExists(place.application));
  place.Quit(L"stop");
  int code = 0;
  CHECK_TEST(browser.WaitForExit(&code));
}

// A second Crescent with a user data folder of its own goes on running from the same files: the person who asked for the restart gets the browser back.
void AnotherBrowser() {
  Place place;
  CHECK_TEST(place.Finish());
  const base::Process first = place.OpenBrowser(L"first"), second = place.OpenBrowser(L"second");
  place.StagedBy(first);
  place.AskForRestart();
  place.Quit(L"first");
  std::string opened;
  std::thread person([&] {
    opened = place.Opened(250);
    place.Quit(L"second");
  });
  StagedUpdate update(place.staging, place.application);
  const base::TimeTicks start = base::TimeTicks::Now();
  CHECK_TEST(update.WaitForTurn());  // (after the second one quit)
  person.join();
  CHECK_TEST(!opened.empty() && base::TimeTicks::Now() - start > base::Seconds(10));
  CHECK_TEST(!base::PathExists(place.staging.Append(L"relaunch")));
  update.set_installed(true);
}

// This program as the browser.
std::optional<int> AsBrowser(const base::CommandLine& command) {
  const base::FilePath stop = command.GetSwitchValuePath("stay");
  if (!stop.empty()) {
    base::WriteFile(base::FilePath(stop.value() + L".up"), "");
    for (int i = 0; i < 6000 && !base::PathExists(stop); ++i) base::PlatformThread::Sleep(base::Milliseconds(10));
    return 0;
  }
  if (!command.HasSwitch("restore-last-session")) return std::nullopt;
  const base::FilePath note = Self().DirName().Append(L"opened.new");
  base::WriteFile(note, base::WideToUTF8(::GetCommandLineW()));
  base::Move(note, Self().DirName().Append(L"opened"));
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  if (const auto code = AsBrowser(*base::CommandLine::ForCurrentProcess())) return *code;
  // The copies of this program find its libraries here (a development build has them beside it).
  auto environment = base::Environment::Create();
  environment->SetVar("PATH", base::WideToUTF8(Self().DirName().value()) + ";" + environment->GetVar("PATH").value_or(std::string()));
  Folders();
  Releases();
  WaitsAndOpens();
  OpensNothingUnasked();
  NothingToDo();
  Uninstalled();
  AnotherBrowser();
  std::printf("STAGED_SETUP_PASS %d checks\n", checks);
  return 0;
}
