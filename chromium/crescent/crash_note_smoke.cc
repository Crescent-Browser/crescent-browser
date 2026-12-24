// Copyright 2026 Crescent Authors. MIT License.
// The times of the crash files (crash_note_files.h): which folders and names count, the order, a folder that is not there, is a link or cannot be looked at, links
// among the files, more entries than are looked at, and that no file is opened, changed or moved.
#include <array>
#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/crash_note_files.h"

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

// The parts that Crashpad has on this system, and on the others.
#if BUILDFLAG(IS_WIN)
constexpr std::array<const char*, 1> kParts = {"reports"};
constexpr std::array<const char*, 3> kOtherParts = {"new", "pending", "completed"};
#else
constexpr std::array<const char*, 3> kParts = {"new", "pending", "completed"};
constexpr std::array<const char*, 1> kOtherParts = {"reports"};
#endif

const base::Time kNoon = base::Time::FromSecondsSinceUnixEpoch(1790000000);

bool Put(const base::FilePath& file, base::Time time) {
  return base::CreateDirectory(file.DirName()) && base::WriteFile(file, "memory") && base::TouchFile(file, time, time);
}

bool g_complete = false;
std::optional<std::vector<base::Time>> ListTimes(const base::FilePath& folder) { return crescent::CrashFileTimes(folder, g_complete); }

void Times() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a folder for the test");
  const base::FilePath folder = dir.GetPath().AppendASCII("Crashpad");
  Check(!ListTimes(base::FilePath()), "no folder is not known");
  Check(!ListTimes(folder), "a folder that is not there is not known, and not \"no crash file\"");
  Check(!base::PathExists(folder), "asking does not make it");
  Check(base::CreateDirectory(folder) && ListTimes(folder) == std::vector<base::Time>() && g_complete, "a crash folder without its parts has no crash file");
  Check(base::CreateDirectory(folder.AppendASCII(kParts.front())) && base::CreateDirectory(folder.AppendASCII(kParts.back())), "an empty crash folder");
  Check(ListTimes(folder) == std::vector<base::Time>() && g_complete, "an empty crash folder has no crash file");

  const base::FilePath part = folder.AppendASCII(kParts.front());
  const base::FilePath one = part.AppendASCII("one.dmp");
  Check(Put(one, kNoon) && Put(folder.AppendASCII(kParts[1 % kParts.size()]).AppendASCII("two.dmp"), kNoon + base::Hours(2)) &&
            Put(folder.AppendASCII(kParts.back()).AppendASCII("three.dmp"), kNoon + base::Hours(1)),
        "a crash file in each part");
  // What else is in there: Crashpad's own files, a folder with such a name, a file in no part, and the parts of the other systems.
  Check(Put(part.AppendASCII("one.meta"), kNoon + base::Hours(9)) && Put(folder.AppendASCII("settings.dat"), kNoon + base::Hours(9)) &&
            Put(folder.AppendASCII("stray.dmp"), kNoon + base::Hours(9)) && Put(folder.AppendASCII("attachments").AppendASCII("x.dmp"), kNoon + base::Hours(9)) &&
            base::CreateDirectory(part.AppendASCII("folder.dmp")),
        "other files");
  for (const char* other : kOtherParts) Check(Put(folder.AppendASCII(other).AppendASCII("other.dmp"), kNoon + base::Hours(9)), "a file where another system has them");
  const std::vector<base::Time> want = {kNoon + base::Hours(2), kNoon + base::Hours(1), kNoon};
  Check(ListTimes(folder) == want && g_complete, "the crash files' times, the newest first, and nothing else's");

  std::string text;
  base::File::Info info;
  Check(base::ReadFileToString(one, &text) && text == "memory" && base::GetFileInfo(one, &info) && info.last_modified == kNoon, "a crash file is as it was");
#if BUILDFLAG(IS_POSIX)
  // The times come from the folder, so a file that may not be read counts as well: nothing opens it.
  Check(base::SetPosixFilePermissions(one, 0), "a crash file that nobody may read");
  Check(ListTimes(folder) == want, "it is counted without being opened");
  if (geteuid() != 0) {
    Check(base::SetPosixFilePermissions(part, 0), "a folder that may not be listed");
    std::vector<base::Time> rest = want;  // without the first part's file, the oldest
    rest.resize(kParts.size() - 1);
    Check(ListTimes(folder) == rest && !g_complete, "a part that cannot be listed: the other times, and the list is not complete");
#if !BUILDFLAG(IS_WIN)
    Check(base::SetPosixFilePermissions(part, 0600) && ListTimes(folder) == rest && !g_complete, "a crash file that is there and cannot be looked at");
#endif
    Check(base::SetPosixFilePermissions(part, 0700), "the folder is put back");
    Check(base::SetPosixFilePermissions(folder, 0), "a crash folder that may not be read");
    Check(!ListTimes(folder) || !g_complete, "it is not \"no crash file\"");
    Check(base::SetPosixFilePermissions(folder, 0600), "a crash folder that can be listed and not searched");
    Check(!ListTimes(folder) || !g_complete, "its parts cannot be looked up: that is not \"no crash file\"");
    Check(base::SetPosixFilePermissions(folder, 0700), "the crash folder is put back");
    const base::FilePath above = dir.GetPath().AppendASCII("above");
    Check(Put(above.AppendASCII("Crashpad").AppendASCII(kParts.front()).AppendASCII("a.dmp"), kNoon) && base::SetPosixFilePermissions(above, 0), "a folder above that cannot be searched");
    Check(!ListTimes(above.AppendASCII("Crashpad")), "the crash folder is not known");
    Check(base::SetPosixFilePermissions(above, 0700), "the folder above is put back");
  }

  // A link is not followed: neither the crash folder nor a part of it.
  const base::FilePath link = dir.GetPath().AppendASCII("link");
  Check(base::CreateSymbolicLink(folder, link) && !ListTimes(link), "a crash folder that is a link is not known");
  const base::FilePath linked = dir.GetPath().AppendASCII("linked");
  Check(base::CreateDirectory(linked) && base::CreateSymbolicLink(part, linked.AppendASCII(kParts.front())) && !ListTimes(linked), "a part that is a link is not known");
  // A link higher up is an ordinary setup.
  const base::FilePath home = dir.GetPath().AppendASCII("home");
  Check(base::CreateSymbolicLink(dir.GetPath(), home) && ListTimes(home.AppendASCII("Crashpad")) == want && g_complete, "a crash folder below a link is read");
  // Only regular files count.
  Check(base::CreateSymbolicLink(one, part.AppendASCII("link.dmp")) &&
            base::CreateSymbolicLink(dir.GetPath().AppendASCII("nowhere"), part.AppendASCII("nowhere.dmp")) && ListTimes(folder) == want && g_complete,
        "links with the name of a crash file are not counted");
#endif
  const base::FilePath odd = dir.GetPath().AppendASCII("odd");
  Check(base::CreateDirectory(odd) && base::WriteFile(odd.AppendASCII(kParts.front()), "x"), "a file where a part should be");
  Check(!ListTimes(odd) || !g_complete, "a part that is there and cannot be looked into is not \"no crash file\"");

  Check(!ListTimes(one), "a file where the crash folder should be is not known");

  // The entries that are read are counted, not only the crash files among them, and over all parts. The scan stops at the last one it may read.
  const base::FilePath many = dir.GetPath().AppendASCII("many");
  const size_t most = crescent::kMostCrashEntries - 1;
  bool made = true;
  for (size_t i = 0; i < most; ++i) made = made && Put(many.AppendASCII(kParts.front()).AppendASCII(std::to_string(i) + (i % 2 == 0 ? ".dmp" : ".txt")), kNoon);
  std::optional<std::vector<base::Time>> times = ListTimes(many);
  Check(made && times && times->size() == (most + 1) / 2 && g_complete, "as many entries as are listed whole");
  Check(Put(many.AppendASCII(kParts.back()).AppendASCII("one more.txt"), kNoon), "one more, and no crash file");
  times = ListTimes(many);
  Check(times && !times->empty() && times->size() <= (most + 1) / 2 && !g_complete, "one entry more: the list is not complete");
#if !BUILDFLAG(IS_WIN)
  // With the last entry read, no further part is looked at: a link there would make the times unknown.
  Check(Put(many.AppendASCII("new").AppendASCII("one more.txt"), kNoon) && base::CreateSymbolicLink(part, many.AppendASCII("pending")), "the first part is full");
  times = ListTimes(many);
  Check(times && !times->empty() && !g_complete, "the scan stops there");
#endif
}

}  // namespace

int main() {
  base::AtExitManager exit_manager;
  Times();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
