// Copyright 2026 Crescent Authors. MIT License.
// The files of config sync (config_sync_files.h; docs/plans/v0.2/sync-phase-1.md 3.2 and 3.3, PR 5), on a real file system in a temporary folder, with the file layer's faults
// (fs::ScopedFaults, native/core/fs): the root marker (a round trip, its four answers, a write that fails) and the copies in config-backups/ (ten of each item kept, a person's
// own folder left alone, no second copy of the same bytes, folder items, nothing copied through a link, a listing that fails half-way removes nothing, a copy that cannot be
// written changes nothing; a file that lost its place is moved there whole). Synthetic data only; no network, browser or Profile.
#include <stdio.h>

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_sync_files.h"
#include "crescent/sync_backups.h"
#include <native/core/sync/record_host.h>

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <native/core/fs/fs.h>
#endif

namespace {

namespace sync = crescent::sync;
using crescent::ConfigCopy;
using crescent::FolderMarkerRead;
using Kind = crescent::ConfigCopy::Kind;

int g_checks = 0;
int g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

#if BUILDFLAG(IS_POSIX)

// 2027-01-15 08:00 UTC. (A function, not a global: no constructor or destructor runs before main.)
base::Time Start() { return base::Time::UnixEpoch() + base::Milliseconds(1'800'000'000'000); }

// ---- Files ----
bool Write(const base::FilePath& path, const std::string& text) {
  return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text);
}
std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
// A fresh config folder (made) in `root`.
base::FilePath Fresh(const base::FilePath& root, const std::string& name) {
  const base::FilePath config = root.AppendASCII(name).AppendASCII("config");
  CHECK(base::CreateDirectory(config));
  return config;
}
base::FilePath BackupsOf(const base::FilePath& config, const std::string& item) { return config.AppendASCII("config-backups").Append(item); }
// Every file and folder below `dir`, with what it is and what it holds; a link is its target's name and a pipe is "<special>", neither is read through.
std::string Snapshot(const base::FilePath& dir) {
  std::map<std::string, std::string> all;
  base::FileEnumerator entries(dir, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    struct stat info;
    std::string what = "<special>";
    if (lstat(path.value().c_str(), &info) != 0) {
      what = "<gone>";
    } else if (S_ISLNK(info.st_mode)) {
      base::FilePath target;
      base::ReadSymbolicLink(path, &target);
      what = "<link " + target.value() + ">";
    } else if (S_ISDIR(info.st_mode)) {
      what = "<folder>";
    } else if (S_ISREG(info.st_mode)) {
      what = Read(path);
    }
    all[path.value().substr(dir.value().size())] = what;
  }
  std::string out;
  for (const auto& [name, what] : all) out += name + "\n" + what + "\n--\n";
  return out;
}
// A date and time that exist, checked here on its own (not with the code's): the year from 1601, months 1 to 12, a day the month has, hour below 24, minute and second below 60.
bool RealStamp(const std::string& name) {
  auto digits = [&](size_t from, size_t count) {
    int value = 0;
    for (size_t i = from; i < from + count; ++i) value = value * 10 + (name[i] - '0');
    return value;
  };
  const int year = digits(0, 4), month = digits(4, 2), day = digits(6, 2);
  const std::array<int, 12> days = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (year < 1601 || month < 1 || month > 12 || day < 1) return false;
  const bool leap = year % 400 == 0 || (year % 4 == 0 && year % 100 != 0);
  return day <= days[static_cast<size_t>(month - 1)] + (month == 2 && leap ? 1 : 0) && digits(9, 2) < 24 && digits(11, 2) < 60 && digits(13, 2) < 60;
}
// The number after the time ("-2", "-12"): 1 for a name with none, 0 for a name that is not written as a copy is: eight digits, a dash, six digits, a dash, three digits (all a
// real date and time), and for more of one time a dash and a number from 2 with no leading zero.
long CopyNumber(const std::string& name) {
  if (name.size() < 19) return 0;
  for (size_t i = 0; i < 19; ++i) {
    const bool dash = i == 8 || i == 15;
    if (dash ? name[i] != '-' : (name[i] < '0' || name[i] > '9')) return 0;
  }
  if (!RealStamp(name)) return 0;
  if (name.size() == 19) return 1;
  if (name[19] != '-' || name.size() < 21 || name[20] < '1' || name[20] > '9' || name.size() > 30) return 0;
  if (name.find_first_not_of("0123456789", 20) != std::string::npos) return 0;
  const long long number = std::stoll(name.substr(20));  // ten digits at most: fits a long long everywhere
  return number >= 2 && number <= std::numeric_limits<int>::max() ? static_cast<long>(number) : 0;
}
bool IsCopyName(const std::string& name) { return CopyNumber(name) != 0; }
// The copies of an item, oldest first: its folders named by a time (a person's own folder, a leftover of ours and a file are not), by the time and then the number as a number.
std::vector<std::string> Copies(const base::FilePath& config, const std::string& item) {
  std::vector<std::string> names;
  base::FileEnumerator entries(BackupsOf(config, item), false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (IsCopyName(path.BaseName().value())) names.push_back(path.BaseName().value());
  }
  std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return std::make_pair(a.substr(0, 19), CopyNumber(a)) < std::make_pair(b.substr(0, 19), CopyNumber(b)); });
  return names;
}
// What a marker write left beside the marker: the names that start as its staging files do.
std::vector<std::string> Temps(const base::FilePath& config) {
  std::vector<std::string> names;
  base::FileEnumerator entries(config, false, base::FileEnumerator::FILES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    if (path.BaseName().value().compare(0, 12, ".sync-marker") == 0 && path.BaseName().value() != ".sync-marker") names.push_back(path.BaseName().value());
  }
  std::sort(names.begin(), names.end());
  return names;
}
bool Exists(const base::FilePath& path) {
  struct stat info;
  return lstat(path.value().c_str(), &info) == 0;
}
int Mode(const base::FilePath& path) {
  struct stat info;
  return lstat(path.value().c_str(), &info) == 0 ? (info.st_mode & 0777) : -1;
}
// A copy made directly, as an earlier run (or another build) would have: `copy_name` holds `text` as the item `last`.
void MakeCopy(const base::FilePath& config, const std::string& item, const std::string& copy_name, const std::string& last, const std::string& text) {
  CHECK(Write(BackupsOf(config, item).AppendASCII(copy_name).AppendASCII(last), text));
}

// ---- Faults ----
// The `first`-th call of `op` on a path `path_is` says yes to, and every one after it (unless `once`), fails with `code`.
struct Fault {
  std::string op;
  std::function<bool(const std::string&)> path_is;
  int code = EIO;
  int first = 1;
  bool once = false;
  int calls = 0;
  int fired = 0;
  int operator()(const std::string& what, const std::string& at) {
    if (what != op || !path_is(at)) return 0;
    if (++calls < first) return 0;
    if (once && calls > first) return 0;
    ++fired;
    return code;
  }
};
std::function<bool(const std::string&)> PathIs(const base::FilePath& path) {
  return [text = path.value()](const std::string& at) { return at == text; };
}
std::function<bool(const std::string&)> PathStartsWith(const std::string& prefix) {
  return [prefix](const std::string& at) { return at.compare(0, prefix.size(), prefix) == 0; };
}
// Fails the `read_in_listing`-th readdir of the `listing`-th listing of `folder` (with its opendir counted as the start of one).
struct ListingFault {
  std::string folder;
  int listing = 0;
  int read_in_listing = 14;  // after "." and ".." and 11 or more names of copies of the 12 (13 or 14 entries in all) were read: what was seen is no list
  int opens = 0;
  int reads = 0;
  int fired = 0;
  int operator()(const std::string& what, const std::string& at) {
    if (at != folder) return 0;
    if (what == "opendir") {
      ++opens;
      reads = 0;
      return 0;
    }
    if (what == "readdir" && opens == listing && ++reads == read_in_listing) {
      ++fired;
      return EIO;
    }
    return 0;
  }
};

// ---- The marker ----
sync::RecordMarker MarkerA() { return sync::RecordMarker{std::string(32, 'a'), 1}; }

void MarkerRoundTrip(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "marker-round-trip");
  const base::FilePath marker = config.AppendASCII(sync::kConfigMarkerName);
  Check(std::string(sync::kConfigMarkerName) == ".sync-marker", "round trip: the marker's name");
  Check(crescent::WriteFolderMarker(config, MarkerA()), "round trip: the marker is written");
  Check(Read(marker) == std::string(32, 'a') + " 1\n", "round trip: in the format of themes/.sync-marker: id, a space, the generation, a newline");
  crescent::FolderMarkerRead read = crescent::ReadFolderMarker(config);
  Check(read.kind == FolderMarkerRead::Kind::kPresent && read.marker == MarkerA() && read.error == 0 && read.Found() == MarkerA(), "round trip: it reads back as it was");
  Check(Temps(config).empty(), "round trip: no half-written file is left");
  // Again with the next generation: replaced whole.
  const sync::RecordMarker next{MarkerA().folder, 2};
  Check(crescent::WriteFolderMarker(config, next) && crescent::ReadFolderMarker(config).marker == next, "round trip: a second write replaces it");
  // What a write that was cut short (or another writer) left beside it is not this write's: it stays as it is, and is never renamed into place.
  CHECK(Write(config.AppendASCII(".sync-marker.new"), "cut short"));
  CHECK(Write(config.AppendASCII(".sync-marker.new-LEFTOVER00"), std::string(32, 'e') + " 99\n"));
  Check(crescent::WriteFolderMarker(config, MarkerA()) && Read(marker) == std::string(32, 'a') + " 1\n" && Read(config.AppendASCII(".sync-marker.new")) == "cut short" &&
            Read(config.AppendASCII(".sync-marker.new-LEFTOVER00")) == std::string(32, 'e') + " 99\n" && Temps(config).size() == 2,
        "round trip: a leftover of another write is not removed, and not used");
  // Each write has a name of its own: `.sync-marker.new-` and 16 hex digits, made new.
  {
    std::vector<std::string> opened;
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) {
      if (what == "open" && at.find("/.sync-marker.new-") != std::string::npos) opened.push_back(at.substr(at.rfind('/') + 1));
      return 0;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    CHECK(crescent::WriteFolderMarker(config, next));
    CHECK(crescent::WriteFolderMarker(config, MarkerA()));
    Check(opened.size() == 2 && opened[0] != opened[1] && opened[0].size() == std::string(sync::kConfigMarkerTempPrefix).size() + 16 && opened[0].compare(0, 17, sync::kConfigMarkerTempPrefix) == 0 &&
              opened[0].find_first_not_of("0123456789ABCDEF", 17) == std::string::npos,
          "round trip: each write stages in a name of its own, with 16 random digits");
  }
  // The name was taken by another writer after all: that file is theirs, so it is not written into, renamed into place or removed, and this write fails.
  {
    int met = 0;
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) {
      if (what != "open" || at.find("/.sync-marker.new-") == std::string::npos || met++ > 0) return 0;
      CHECK(Write(base::FilePath(at), "another writer's bytes"));
      return EEXIST;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(!crescent::WriteFolderMarker(config, next) && met == 1 && Read(marker) == std::string(32, 'a') + " 1\n", "round trip: a staging name that is already taken fails the write and leaves the marker");
  }
  {
    std::string theirs;
    for (const std::string& name : Temps(config)) {
      if (Read(config.AppendASCII(name)) == "another writer's bytes") theirs = name;
    }
    Check(!theirs.empty() && Temps(config).size() == 3, "round trip: the file the other writer made is still there with its bytes, and this write removed nothing of theirs");
  }
  // A marker that would not be read back as itself is not written (a generation of 16 digits or more reads as no marker at all).
  {
    const base::FilePath bounds = Fresh(root, "marker-bounds");
    const sync::RecordMarker biggest{std::string(32, 'a'), 999'999'999'999'999};
    Check(crescent::WriteFolderMarker(bounds, biggest) && crescent::ReadFolderMarker(bounds).marker == biggest, "bounds: a generation of 15 digits is written and read back");
    const std::string before = Read(bounds.AppendASCII(".sync-marker"));
    Check(!crescent::WriteFolderMarker(bounds, sync::RecordMarker{std::string(32, 'a'), 1'000'000'000'000'000}) && Read(bounds.AppendASCII(".sync-marker")) == before && Temps(bounds).empty(),
          "bounds: a generation of 16 digits is refused, and the file is as it was");
    Check(!crescent::WriteFolderMarker(bounds, sync::RecordMarker{std::string(32, 'a'), -1}) && !crescent::WriteFolderMarker(bounds, sync::RecordMarker{"not an id", 1}) && Read(bounds.AppendASCII(".sync-marker")) == before,
          "bounds: neither is a negative generation or a folder that is no id");
  }
  // Where it cannot be written: nothing is made.
  Check(!crescent::WriteFolderMarker(config, sync::RecordMarker()), "round trip: an empty marker is not written");
  const base::FilePath missing = root.AppendASCII("marker-round-trip").AppendASCII("not-there");
  Check(!crescent::WriteFolderMarker(missing, MarkerA()) && !Exists(missing), "round trip: no folder, no marker, and no folder is made");
  Check(!crescent::WriteFolderMarker(base::FilePath(), MarkerA()), "round trip: no folder named");
  const base::FilePath target = root.AppendASCII("marker-round-trip").AppendASCII("real-config");
  CHECK(base::CreateDirectory(target));
  const base::FilePath linked = root.AppendASCII("marker-round-trip").AppendASCII("linked-config");
  CHECK(symlink(target.value().c_str(), linked.value().c_str()) == 0);
  Check(!crescent::WriteFolderMarker(linked, MarkerA()) && !Exists(target.AppendASCII(".sync-marker")), "round trip: a config folder that is a link is not written through");
  // A marker that is a link is not written over (it is an error to read: it may answer for another folder).
  const base::FilePath other = root.AppendASCII("marker-round-trip").AppendASCII("other-marker");
  CHECK(Write(other, std::string(32, 'b') + " 9\n"));
  const base::FilePath config2 = Fresh(root, "marker-round-trip-2");
  CHECK(symlink(other.value().c_str(), config2.AppendASCII(".sync-marker").value().c_str()) == 0);
  Check(!crescent::WriteFolderMarker(config2, MarkerA()) && Read(other) == std::string(32, 'b') + " 9\n" && Mode(config2.AppendASCII(".sync-marker")) >= 0,
        "round trip: a marker that is a link is not written over");
  // Nor one with a second name.
  const base::FilePath config3 = Fresh(root, "marker-round-trip-3");
  CHECK(Write(config3.AppendASCII(".sync-marker"), std::string(32, 'c') + " 4\n"));
  CHECK(link(config3.AppendASCII(".sync-marker").value().c_str(), config3.AppendASCII("elsewhere").value().c_str()) == 0);
  Check(!crescent::WriteFolderMarker(config3, MarkerA()) && Read(config3.AppendASCII("elsewhere")) == std::string(32, 'c') + " 4\n", "round trip: a marker with two names is not written over");
}

void FourAnswers(const base::FilePath& root) {
  using Answer = FolderMarkerRead::Kind;
  const std::string good = std::string(32, 'd') + " 7\n";
  // present
  const base::FilePath present = Fresh(root, "answers-present");
  CHECK(Write(present.AppendASCII(".sync-marker"), good));
  FolderMarkerRead read = crescent::ReadFolderMarker(present);
  Check(read.kind == Answer::kPresent && read.marker == (sync::RecordMarker{std::string(32, 'd'), 7}), "present: a marker");
  // absent: ENOENT (a folder with no marker, and one that is not there) and ENOTDIR (a file where the folder should be), nothing else
  const base::FilePath none = Fresh(root, "answers-none");
  read = crescent::ReadFolderMarker(none);
  Check(read.kind == Answer::kAbsent && !read.Found() && read.error == 0, "absent: no file (ENOENT)");
  read = crescent::ReadFolderMarker(none.AppendASCII("not-there"));
  Check(read.kind == Answer::kAbsent, "absent: no folder (ENOENT)");
  const base::FilePath a_file = none.AppendASCII("a-file");
  CHECK(Write(a_file, "x"));
  read = crescent::ReadFolderMarker(a_file);
  Check(read.kind == Answer::kAbsent, "absent: a file where the folder should be (ENOTDIR)");
  // not a marker: a regular file that does not parse (also an empty one, and one of exactly 128 bytes)
  const std::vector<std::string> not_markers = {"hello\n", std::string(), std::string(128, 'x'), std::string(32, 'D') + " 7\n", std::string(32, 'd') + " x\n"};
  for (size_t i = 0; i < not_markers.size(); ++i) {
    const std::string& text = not_markers[i];
    const base::FilePath folder = Fresh(root, "answers-not-a-marker-" + std::to_string(i));
    CHECK(Write(folder.AppendASCII(".sync-marker"), text));
    read = crescent::ReadFolderMarker(folder);
    Check(read.kind == Answer::kNotAMarker && !read.Found(), "not a marker: fixture " + std::to_string(i) + " (" + std::to_string(text.size()) + " bytes)");
  }
  // error: a link, a file with two names, not a regular file, over 128 bytes, a config folder that is a link or is not named
  const base::FilePath elsewhere = Fresh(root, "answers-elsewhere");
  CHECK(Write(elsewhere.AppendASCII("their-marker"), good));
  const base::FilePath linked_marker = Fresh(root, "answers-link");
  CHECK(symlink(elsewhere.AppendASCII("their-marker").value().c_str(), linked_marker.AppendASCII(".sync-marker").value().c_str()) == 0);
  read = crescent::ReadFolderMarker(linked_marker);
  Check(read.kind == Answer::kError && !read.Found(), "error: a link to a marker");
  const base::FilePath dangling = Fresh(root, "answers-dangling");
  CHECK(symlink(root.AppendASCII("nowhere").value().c_str(), dangling.AppendASCII(".sync-marker").value().c_str()) == 0);
  Check(crescent::ReadFolderMarker(dangling).kind == Answer::kError, "error: a link that leads nowhere is not absent");
  const base::FilePath two_names = Fresh(root, "answers-two-names");
  CHECK(Write(two_names.AppendASCII(".sync-marker"), good));
  CHECK(link(two_names.AppendASCII(".sync-marker").value().c_str(), two_names.AppendASCII("copy").value().c_str()) == 0);
  Check(crescent::ReadFolderMarker(two_names).kind == Answer::kError, "error: a file with two names");
  const base::FilePath folder_marker = Fresh(root, "answers-folder");
  CHECK(base::CreateDirectory(folder_marker.AppendASCII(".sync-marker")));
  Check(crescent::ReadFolderMarker(folder_marker).kind == Answer::kError, "error: a folder is not a marker");
  const base::FilePath big = Fresh(root, "answers-big");
  CHECK(Write(big.AppendASCII(".sync-marker"), std::string(129, 'x')));
  Check(crescent::ReadFolderMarker(big).kind == Answer::kError, "error: over 128 bytes");
  const base::FilePath config_link = root.AppendASCII("answers-config-link");
  CHECK(symlink(present.value().c_str(), config_link.value().c_str()) == 0);
  Check(crescent::ReadFolderMarker(config_link).kind == Answer::kError, "error: a config folder that is a link says nothing of which folder this is");
  Check(crescent::ReadFolderMarker(base::FilePath()).kind == Answer::kError, "error: no folder named");
  // error: the file system fails at anything but "not there"
  const base::FilePath marker = present.AppendASCII(".sync-marker");
  for (const char* op : {"open", "read", "fstat"}) {
    for (const int code : {EACCES, EIO}) {
      Fault fault{op, PathIs(marker), code};
      const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
      const crescent::fs::ScopedFaults faults(&hook);
      read = crescent::ReadFolderMarker(present);
      Check(fault.fired > 0 && read.kind == Answer::kError && !read.Found(), std::string("error: ") + (code == EACCES ? "EACCES" : "EIO") + " on " + op + " is not absent and not present");
      if (std::string(op) == "open") Check(read.error == code, std::string("error: the errno is told for ") + op);
    }
  }
  {
    // The marker could not be looked at because the folder above it could not be searched.
    Fault fault{"open", PathIs(marker), ENOTDIR};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::ReadFolderMarker(present).kind == Answer::kAbsent, "absent: ENOTDIR from the open is absent (it is one of the two)");
  }
  if (geteuid() != 0) {
    const base::FilePath unreadable = Fresh(root, "answers-unreadable");
    CHECK(Write(unreadable.AppendASCII(".sync-marker"), good));
    CHECK(chmod(unreadable.AppendASCII(".sync-marker").value().c_str(), 0) == 0);
    Check(crescent::ReadFolderMarker(unreadable).kind == Answer::kError, "error: a marker this user cannot open is not absent");
    chmod(unreadable.AppendASCII(".sync-marker").value().c_str(), 0600);
  }
}

void MarkerWriteFails(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "marker-fails");
  const base::FilePath marker = config.AppendASCII(".sync-marker");
  sync::RecordMemory memory;
  memory.on = true;
  memory.marker = sync::RecordMarker{std::string(32, 'a'), 3};
  memory.base["x"] = sync::RecordBaseEntry{"h", false};
  CHECK(crescent::WriteFolderMarker(config, memory.marker));
  const std::string fresh(32, '0');
  const std::optional<sync::RecordMarker> found = crescent::ReadFolderMarker(config).Found();
  const std::string temp_prefix = config.value() + "/.sync-marker.new-";
  // The write fails, at the rename or part-way (the data write, or the flush): the memory keeps its generation, the file its bytes, and no half-written file is left.
  for (const char* op : {"rename", "write", "fsync", "open"}) {
    Fault fault{op, PathStartsWith(temp_prefix), op == std::string("write") ? ENOSPC : EIO};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    const sync::RecordMemory before = memory;
    Check(!crescent::RenewFolderMarker(config, found, fresh, &memory) && fault.fired == 1, std::string("marker write fails at ") + op + ": the caller is told");
    Check(memory == before && memory.marker.generation == 3, std::string("marker write fails at ") + op + ": the memory keeps its old generation");
    Check(Read(marker) == std::string(32, 'a') + " 3\n" && Temps(config).empty(), std::string("marker write fails at ") + op + ": the file keeps its bytes and nothing is left beside it");
    Check(!crescent::WriteFolderMarker(config, sync::RecordMarker{std::string(32, 'a'), 4}) && Read(marker) == std::string(32, 'a') + " 3\n", std::string("marker write fails at ") + op + ": also directly");
  }
  // The folder is not what `found` says: nothing is written and the memory is as it was.
  {
    const sync::RecordMemory before = memory;
    const std::string kept = Read(marker);
    auto refused = [&](const std::optional<sync::RecordMarker>& said, const std::string& why) {
      const sync::RecordMemory then = memory;
      Check(!crescent::RenewFolderMarker(config, said, fresh, &memory) && memory == then && Read(marker) == kept && Temps(config).empty(), "renew refused: " + why);
    };
    refused(std::nullopt, "the folder has a marker now, and the read said it had none");
    refused(sync::RecordMarker{std::string(32, 'b'), 3}, "the folder is another one (another id)");
    refused(sync::RecordMarker{std::string(32, 'a'), 2}, "the marker has another generation than the read said");
    refused(sync::RecordMarker{std::string(32, 'a'), 4}, "the marker is lower than the read said");
    Check(memory == before, "renew refused: the memory is as it was");
    // The other way: the read said there is a marker, and the folder has none now (it was replaced by an empty one).
    const base::FilePath replaced = Fresh(root, "marker-fails-replaced");
    sync::RecordMemory then = memory;
    Check(!crescent::RenewFolderMarker(replaced, found, fresh, &memory) && memory == then && !Exists(replaced.AppendASCII(".sync-marker")), "renew refused: a folder with no marker is not stamped with another folder's next generation");
    // A marker that cannot be told is never written over: too large, a link, a second name, or a read that fails.
    const base::FilePath big = Fresh(root, "marker-fails-big");
    CHECK(Write(big.AppendASCII(".sync-marker"), std::string(129, 'x')));
    Check(!crescent::RenewFolderMarker(big, std::nullopt, fresh, &memory) && Read(big.AppendASCII(".sync-marker")) == std::string(129, 'x') && Temps(big).empty(), "renew refused: a marker over 128 bytes is not written over");
    const base::FilePath linked = Fresh(root, "marker-fails-linked");
    const base::FilePath theirs = root.AppendASCII("marker-fails-theirs");
    CHECK(Write(theirs, std::string(32, 'c') + " 5\n"));
    CHECK(symlink(theirs.value().c_str(), linked.AppendASCII(".sync-marker").value().c_str()) == 0);
    Check(!crescent::RenewFolderMarker(linked, std::nullopt, fresh, &memory) && Read(theirs) == std::string(32, 'c') + " 5\n" && Mode(linked.AppendASCII(".sync-marker")) >= 0, "renew refused: a marker that is a link is not written over");
    Fault fault{"open", PathIs(marker), EACCES};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(!crescent::RenewFolderMarker(config, found, fresh, &memory) && fault.fired > 0 && memory == then && Read(marker) == kept, "renew refused: a marker that cannot be read is not written over");
  }
  // A folder whose marker is a file that is no marker is renewed as one with none (the read called it so).
  {
    const base::FilePath broken = Fresh(root, "marker-fails-broken");
    CHECK(Write(broken.AppendASCII(".sync-marker"), "hello\n"));
    sync::RecordMemory fresh_memory;
    Check(crescent::RenewFolderMarker(broken, std::nullopt, fresh, &fresh_memory) && crescent::ReadFolderMarker(broken).marker == (sync::RecordMarker{fresh, 1}), "renew: a file that is no marker is replaced as no marker");
  }
  // The count has no next one: nothing is written, whatever the memory or the folder holds.
  {
    const base::FilePath last = Fresh(root, "marker-fails-last");
    const sync::RecordMarker top{std::string(32, 'a'), 999'999'999'999'999};
    CHECK(crescent::WriteFolderMarker(last, top));
    sync::RecordMemory full;
    full.marker = top;
    Check(!crescent::RenewFolderMarker(last, top, fresh, &full) && full.marker == top && Read(last.AppendASCII(".sync-marker")) == std::string(32, 'a') + " 999999999999999\n" && Temps(last).empty(),
          "generation 999999999999999 has no next: nothing written, the memory keeps its marker");
    full.marker.generation = std::numeric_limits<int64_t>::max();
    Check(!crescent::RenewFolderMarker(last, top, fresh, &full) && full.marker.generation == std::numeric_limits<int64_t>::max(), "the largest memory generation has no next either");
  }
  // It works again: the next marker is one higher than the folder's and the memory's, and the memory takes it only now.
  Check(crescent::RenewFolderMarker(config, found, fresh, &memory) && memory.marker == (sync::RecordMarker{std::string(32, 'a'), 4}), "marker write: the memory takes the marker it wrote");
  Check(crescent::ReadFolderMarker(config).marker == memory.marker, "marker write: the file holds it");
  // A folder with no marker gets a new id.
  const base::FilePath bare = Fresh(root, "marker-fails-bare");
  sync::RecordMemory empty;
  Check(crescent::RenewFolderMarker(bare, std::nullopt, fresh, &empty) && empty.marker == (sync::RecordMarker{fresh, 1}) && crescent::ReadFolderMarker(bare).marker == empty.marker,
        "marker write: a folder with none gets the new id, generation 1");
}

// ---- The copies ----
void Retention(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "retention");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath backups = BackupsOf(config, "settings.toml");
  Check(std::string(sync::kConfigBackupsFolderName) == "config-backups" && sync::kConfigBackupsKept == 10, "retention: the names and the number kept");
  // What a person put in the item's folder, and what is not named as a copy, stays: the retention counts and removes only folders named exactly as it names them.
  CHECK(Write(backups.AppendASCII("my notes").AppendASCII("keep.txt"), "mine"));
  // Newer than every copy that will be made, and written as no copy is ("-02"): if it were counted it would take the place of one.
  CHECK(Write(backups.AppendASCII("99990101-000000-000-02").AppendASCII("settings.toml"), "a name that is nearly one"));
  CHECK(Write(backups.AppendASCII("20000101-000000-000.bak").AppendASCII("settings.toml"), "a name with more"));
  CHECK(Write(backups.AppendASCII("20000101-000000-001"), "a file named like a copy"));
  CHECK(Write(backups.AppendASCII(".keep-LEFT00").AppendASCII("settings.toml"), "what a copy cut short left"));
  // Written like a copy's name, and older than every copy that will be made, but not a time: a person's own folder with personal content, never counted and never removed as the oldest.
  const std::vector<std::string> impossible = {"20000231-256199-000", "20001301-000000-000", "20000100-000000-000", "20000101-240000-000", "20000101-006000-000", "20000101-000060-000", "19000229-000000-000"};
  for (const std::string& name : impossible) CHECK(Write(backups.AppendASCII(name).AppendASCII("settings.toml"), "personal: " + name));
  std::vector<std::string> made;
  for (int i = 0; i < 12; ++i) {
    CHECK(Write(settings, "version " + std::to_string(i) + "\n"));
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(i));
    Check(copy.kind == Kind::kMade && copy.Ok() && !copy.name.empty(), "retention: copy " + std::to_string(i) + " is made");
    made.push_back(copy.name);
    Check(Read(backups.AppendASCII(copy.name).AppendASCII("settings.toml")) == "version " + std::to_string(i) + "\n", "retention: copy " + std::to_string(i) + " holds the item as it was");
    Check(Copies(config, "settings.toml").size() == std::min<size_t>(i + 1, 10), "retention: " + std::to_string(Copies(config, "settings.toml").size()) + " copies after " + std::to_string(i + 1));
  }
  Check(Copies(config, "settings.toml") == std::vector<std::string>(made.begin() + 2, made.end()), "retention: 12 copies keep the newest 10, in order");
  Check(!Exists(backups.AppendASCII(made[0])) && !Exists(backups.AppendASCII(made[1])), "retention: the two oldest are gone");
  Check(Exists(backups.AppendASCII("my notes").AppendASCII("keep.txt")) && Read(backups.AppendASCII("my notes").AppendASCII("keep.txt")) == "mine", "retention: a person's own folder survives");
  Check(Exists(backups.AppendASCII("99990101-000000-000-02")) && Exists(backups.AppendASCII("20000101-000000-000.bak")) && Exists(backups.AppendASCII("20000101-000000-001")) &&
            Exists(backups.AppendASCII(".keep-LEFT00")),
        "retention: so do names that are not written as a copy is, a file and a leftover");
  for (const std::string& name : impossible) {
    Check(Read(backups.AppendASCII(name).AppendASCII("settings.toml")) == "personal: " + name, "retention: a folder named with a time that does not exist survives, with its content: " + name);
  }
  // The name of a copy: the time in UTC, as the design's example has it.
  const base::FilePath named = Fresh(root, "retention-name");
  CHECK(Write(named.AppendASCII("settings.toml"), "x"));
  const ConfigCopy at = crescent::KeepConfigCopy(named, "settings.toml", base::Time::UnixEpoch() + base::Seconds(1'000'000'000) + base::Milliseconds(123));
  Check(at.kind == Kind::kMade && at.name == "20010909-014640-123" && Read(BackupsOf(named, "settings.toml").AppendASCII("20010909-014640-123").AppendASCII("settings.toml")) == "x",
        "retention: config-backups/settings.toml/20010909-014640-123/settings.toml");
  // The same bytes as the newest copy: no second copy.
  const std::vector<std::string> before = Copies(config, "settings.toml");
  const std::string snapshot = Snapshot(config);
  const ConfigCopy same = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(100));
  Check(same.kind == Kind::kAlreadyKept && same.Ok() && same.name == made.back(), "same bytes: the newest copy is the answer");
  Check(Copies(config, "settings.toml") == before && Snapshot(config) == snapshot, "same bytes: no second copy, and nothing else changed");
  // The bytes of an older copy, not of the newest: a new copy (only the newest is compared).
  CHECK(Write(settings, "version 5\n"));
  const ConfigCopy older = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(101));
  Check(older.kind == Kind::kMade && Copies(config, "settings.toml").size() == 10, "same bytes as an older copy: made, and ten are kept");
  // The same millisecond: the next number; a clock set back: still named above every copy there.
  CHECK(Write(settings, "same moment\n"));
  const ConfigCopy first = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(200));
  CHECK(Write(settings, "same moment, other bytes\n"));
  const ConfigCopy second = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(200));
  Check(first.kind == Kind::kMade && second.kind == Kind::kMade && second.name == first.name + "-2", "same time: the second copy is -2 (" + first.name + ", " + second.name + ")");
  CHECK(Write(settings, "the clock went back\n"));
  const ConfigCopy back = crescent::KeepConfigCopy(config, "settings.toml", Start() - base::Hours(5));
  Check(back.kind == Kind::kMade && back.name > second.name && Copies(config, "settings.toml").back() == back.name, "a clock set back: the copy is still the newest (" + back.name + ")");
  // Folders 0700, files 0600.
  Check(Mode(BackupsOf(config, "settings.toml").AppendASCII(back.name)) == 0700 && Mode(BackupsOf(config, "settings.toml").AppendASCII(back.name).AppendASCII("settings.toml")) == 0600 &&
            Mode(backups) == 0700 && Mode(config.AppendASCII("config-backups")) == 0700,
        "modes: folders 0700, files 0600");
  // Nothing to keep: the item is not there, and nothing is made.
  const ConfigCopy absent = crescent::KeepConfigCopy(config, "rules.toml", Start());
  Check(absent.kind == Kind::kNothingToKeep && absent.Ok() && !Exists(BackupsOf(config, "rules.toml")) && !Exists(config.AppendASCII("config-backups").AppendASCII("rules.toml")),
        "nothing to keep: an item that is not there makes no folder");
  const ConfigCopy no_folder = crescent::KeepConfigCopy(config, "mods/reader", Start());
  Check(no_folder.kind == Kind::kNothingToKeep && !Exists(config.AppendASCII("config-backups").AppendASCII("mods")), "nothing to keep: its folder is not there either");
}

void FolderItems(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "folder-items");
  const base::FilePath reader = config.AppendASCII("mods").AppendASCII("reader");
  CHECK(Write(reader.AppendASCII("crescent-theme.js"), "// reader\n"));
  CHECK(Write(reader.AppendASCII("lib").AppendASCII("deep").AppendASCII("x.txt"), "deep"));
  CHECK(base::CreateDirectory(reader.AppendASCII("empty")));
  const ConfigCopy one = crescent::KeepConfigCopy(config, "mods/reader", Start());
  const base::FilePath copy = BackupsOf(config, "mods/reader").AppendASCII(one.name).AppendASCII("reader");
  Check(one.kind == Kind::kMade && Read(copy.AppendASCII("crescent-theme.js")) == "// reader\n" && Read(copy.AppendASCII("lib").AppendASCII("deep").AppendASCII("x.txt")) == "deep" &&
            base::DirectoryExists(copy.AppendASCII("empty")),
        "folder item: config-backups/mods/reader/<time>/reader holds the whole folder");
  Check(Mode(copy) == 0700 && Mode(copy.AppendASCII("lib")) == 0700 && Mode(copy.AppendASCII("crescent-theme.js")) == 0600, "folder item: folders 0700, files 0600");
  Check(crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(1)).kind == Kind::kAlreadyKept && Copies(config, "mods/reader").size() == 1, "folder item: the same bytes make no second copy");
  CHECK(Write(reader.AppendASCII("lib").AppendASCII("deep").AppendASCII("x.txt"), "deeP"));
  const ConfigCopy two = crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(2));
  Check(two.kind == Kind::kMade && two.name > one.name && Copies(config, "mods/reader").size() == 2, "folder item: one byte of a file below is a different item");
  CHECK(Write(reader.AppendASCII("new.txt"), "a file more"));
  Check(crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(3)).kind == Kind::kMade, "folder item: a file more is a different item");
  CHECK(base::DeleteFile(reader.AppendASCII("new.txt")));
  Check(crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(4)).kind == Kind::kMade, "folder item: a file less is a different item");
  // Ten of each item, and another item's copies are not counted.
  CHECK(Write(config.AppendASCII("mods").AppendASCII("other").AppendASCII("a.js"), "a"));
  for (int i = 0; i < 12; ++i) {
    CHECK(Write(reader.AppendASCII("n.txt"), std::to_string(i)));
    CHECK(crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(10 + i)).kind == Kind::kMade);
  }
  CHECK(crescent::KeepConfigCopy(config, "mods/other", Start() + base::Seconds(30)).kind == Kind::kMade);
  Check(Copies(config, "mods/reader").size() == 10 && Copies(config, "mods/other").size() == 1, "folder item: ten of each item");
  // What cannot be copied whole is not copied.
  const base::FilePath big = Fresh(root, "folder-items-big");
  for (int i = 0; i < 2001; ++i) CHECK(Write(big.AppendASCII("mods").AppendASCII("many").AppendASCII(std::to_string(i)), ""));
  const std::string before = Snapshot(big);
  Check(crescent::KeepConfigCopy(big, "mods/many", Start()).kind == Kind::kFailed && Snapshot(big) == before, "folder item: more than 2000 entries is not copied, and nothing is made");
  const base::FilePath deep = Fresh(root, "folder-items-deep");
  CHECK(Write(deep.AppendASCII("mods").AppendASCII("deep").AppendASCII("1").AppendASCII("2").AppendASCII("3").AppendASCII("4").AppendASCII("5").AppendASCII("6").AppendASCII("7").AppendASCII("8").AppendASCII("9").AppendASCII("f"), ""));
  Check(crescent::KeepConfigCopy(deep, "mods/deep", Start()).kind == Kind::kFailed && !Exists(deep.AppendASCII("config-backups")), "folder item: more than 8 deep is not copied");
}

void Refusals(const base::FilePath& root) {
  // A link is never copied through, and the change that wanted the copy is told so.
  const base::FilePath elsewhere = root.AppendASCII("refusals-elsewhere");
  CHECK(base::CreateDirectory(elsewhere));
  auto refused = [&](const base::FilePath& config, const std::string& item, const std::string& what) {
    const std::string before = Snapshot(config);
    const ConfigCopy copy = crescent::KeepConfigCopy(config, item, Start());
    Check(copy.kind == Kind::kFailed && !copy.Ok() && copy.name.empty(), "refused: " + what + ": the caller is told");
    Check(Snapshot(config) == before, "refused: " + what + ": nothing changed");
    Check(Snapshot(elsewhere).empty(), "refused: " + what + ": nothing was written through a link");
  };
  {  // config-backups is a link
    const base::FilePath config = Fresh(root, "refusals-backups-link");
    CHECK(Write(config.AppendASCII("settings.toml"), "x"));
    CHECK(symlink(elsewhere.value().c_str(), config.AppendASCII("config-backups").value().c_str()) == 0);
    refused(config, "settings.toml", "a linked config-backups");
  }
  {  // the item's folder in config-backups is a link
    const base::FilePath config = Fresh(root, "refusals-item-link");
    CHECK(Write(config.AppendASCII("settings.toml"), "x"));
    CHECK(base::CreateDirectory(config.AppendASCII("config-backups")));
    CHECK(symlink(elsewhere.value().c_str(), config.AppendASCII("config-backups").AppendASCII("settings.toml").value().c_str()) == 0);
    refused(config, "settings.toml", "a linked item folder");
  }
  {  // a folder of a two-name item is a link
    const base::FilePath config = Fresh(root, "refusals-kind-link");
    CHECK(Write(config.AppendASCII("mods").AppendASCII("reader").AppendASCII("a.js"), "x"));
    CHECK(base::CreateDirectory(config.AppendASCII("config-backups")));
    CHECK(symlink(elsewhere.value().c_str(), config.AppendASCII("config-backups").AppendASCII("mods").value().c_str()) == 0);
    refused(config, "mods/reader", "a linked folder kind in config-backups");
  }
  {  // config-backups is a file
    const base::FilePath config = Fresh(root, "refusals-backups-file");
    CHECK(Write(config.AppendASCII("settings.toml"), "x"));
    CHECK(Write(config.AppendASCII("config-backups"), "a file"));
    refused(config, "settings.toml", "a file in place of config-backups");
  }
  {  // the item is a link
    const base::FilePath config = Fresh(root, "refusals-source-link");
    CHECK(Write(root.AppendASCII("refusals-real.toml"), "x"));
    CHECK(symlink(root.AppendASCII("refusals-real.toml").value().c_str(), config.AppendASCII("settings.toml").value().c_str()) == 0);
    refused(config, "settings.toml", "an item that is a link");
    Check(!Exists(config.AppendASCII("config-backups")), "refused: an item that is a link: no config-backups is made");
  }
  {  // a link inside a folder item
    const base::FilePath config = Fresh(root, "refusals-inner-link");
    CHECK(Write(config.AppendASCII("mods").AppendASCII("reader").AppendASCII("a.js"), "x"));
    CHECK(symlink(root.AppendASCII("refusals-real.toml").value().c_str(), config.AppendASCII("mods").AppendASCII("reader").AppendASCII("b.js").value().c_str()) == 0);
    refused(config, "mods/reader", "a link inside a folder item");
  }
  {  // the folder above a two-name item is a link
    const base::FilePath config = Fresh(root, "refusals-parent-link");
    const base::FilePath real = root.AppendASCII("refusals-real-mods");
    CHECK(Write(real.AppendASCII("reader").AppendASCII("a.js"), "x"));
    CHECK(symlink(real.value().c_str(), config.AppendASCII("mods").value().c_str()) == 0);
    refused(config, "mods/reader", "a linked folder above the item");
    Check(!Exists(config.AppendASCII("config-backups")), "refused: a linked folder above the item: no config-backups is made");
  }
  {  // a file with two names
    const base::FilePath config = Fresh(root, "refusals-two-names");
    CHECK(Write(config.AppendASCII("settings.toml"), "x"));
    CHECK(link(config.AppendASCII("settings.toml").value().c_str(), config.AppendASCII("settings.toml.copy").value().c_str()) == 0);
    refused(config, "settings.toml", "a file with two names");
  }
  {  // not a regular file
    const base::FilePath config = Fresh(root, "refusals-pipe");
    CHECK(mkfifo(config.AppendASCII("settings.toml").value().c_str(), 0600) == 0);
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start());
    Check(copy.kind == Kind::kFailed && !Exists(config.AppendASCII("config-backups")), "refused: a pipe is never opened, and nothing is made");
  }
  {  // a config folder that is a link
    const base::FilePath real = Fresh(root, "refusals-real-config");
    CHECK(Write(real.AppendASCII("settings.toml"), "x"));
    const base::FilePath linked = root.AppendASCII("refusals-linked-config");
    CHECK(symlink(real.value().c_str(), linked.value().c_str()) == 0);
    const ConfigCopy copy = crescent::KeepConfigCopy(linked, "settings.toml", Start());
    Check(copy.kind == Kind::kFailed && !Exists(real.AppendASCII("config-backups")), "refused: a config folder that is a link");
    Check(crescent::KeepConfigCopy(base::FilePath(), "settings.toml", Start()).kind == Kind::kFailed, "refused: no config folder named");
  }
  {  // an item that is not an item
    const base::FilePath config = Fresh(root, "refusals-names");
    CHECK(Write(config.AppendASCII("settings.toml"), "x"));
    CHECK(Write(config.AppendASCII(".hidden"), "x"));
    CHECK(Write(config.AppendASCII("a b"), "x"));
    CHECK(Write(config.AppendASCII("a").AppendASCII("b").AppendASCII("c"), "x"));
    CHECK(Write(root.AppendASCII("refusals-names").AppendASCII("outside.toml"), "x"));
    for (const char* item : {"", "/", "settings.toml/", "/settings.toml", "a/b/c", "../outside.toml", "a/../settings.toml", "..", ".", ".hidden", "a/.hidden", "a b", "config-backups/x", "config-backups",
                             "sub\\name", "caf\xc3\xa9", "settings.toml\n"}) {
      refused(config, item, std::string("the name \"") + item + "\"");
    }
    Check(!Exists(config.AppendASCII("config-backups")) && !Exists(root.AppendASCII("refusals-names").AppendASCII("config-backups")), "refused: no name made a folder");
  }
  // A leftover of ours (a folder that is no copy) is not a copy, and does not stop one.
  {
    const base::FilePath config = Fresh(root, "refusals-too-big");
    CHECK(Write(config.AppendASCII("settings.toml"), std::string(16 * 1024 * 1024 + 1, 'x')));
    Check(crescent::KeepConfigCopy(config, "settings.toml", Start()).kind == Kind::kFailed && !Exists(config.AppendASCII("config-backups")), "refused: a file over 16 MiB is not copied");
  }
}

// ---- Faults ----
// 12 copies made directly: the newest ten are what is kept.
std::vector<std::string> TwelveCopies(const base::FilePath& config, const std::string& item, const std::string& last) {
  std::vector<std::string> names;
  for (int i = 0; i < 12; ++i) {
    const std::string name = crescent::sync_files::Stamp(Start() + base::Seconds(i));
    MakeCopy(config, item, name, last, "old " + std::to_string(i) + "\n");
    names.push_back(name);
  }
  return names;
}

void ListingFailsHalfWay(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "listing-fails");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath backups = BackupsOf(config, "settings.toml");
  const std::vector<std::string> twelve = TwelveCopies(config, "settings.toml", "settings.toml");
  CHECK(Write(settings, "new bytes\n"));
  // A copy makes three listings of the item's folder: what is kept (to compare and to number), the name of the new one, and the retention. Each fails at its 14th read: 12 copies are
  // there (13 with the new one), so at least 11 names of copies were seen, and a list made of what was seen would hold all but one or two of them.
  for (const int listing : {1, 2}) {
    ListingFault fault{backups.value(), listing};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    const std::string before = Snapshot(config);
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
    Check(fault.fired == 1, "listing " + std::to_string(listing) + " fails half-way: the fault was met");
    Check(copy.kind == Kind::kFailed && !copy.Ok(), "listing " + std::to_string(listing) + " fails half-way: no copy is made over what could not be told, and the caller is told");
    Check(Snapshot(config) == before && Copies(config, "settings.toml").size() == 12, "listing " + std::to_string(listing) + " fails half-way: nothing removed, nothing made, nothing left");
  }
  {
    ListingFault fault{backups.value(), 3};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
    Check(fault.fired == 1 && copy.kind == Kind::kMade, "listing 3 fails half-way: the copy is made");
    Check(Copies(config, "settings.toml").size() == 13 && Exists(backups.AppendASCII(twelve[0])) && Exists(backups.AppendASCII(twelve[1])), "listing 3 fails half-way: nothing is removed");
    Check(!Exists(backups.AppendASCII(".keep-LEFT00")) && Snapshot(backups).find(".keep-") == std::string::npos, "listing 3 fails half-way: no staging folder is left");
  }
  // The disk works again: the next copy brings it to ten.
  CHECK(Write(settings, "newer bytes\n"));
  Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(51)).kind == Kind::kMade && Copies(config, "settings.toml").size() == 10, "listing: when it works again, ten are kept");
  // A folder that cannot be opened at all.
  {
    Fault fault{"opendir", PathIs(backups), EACCES};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    CHECK(Write(settings, "again\n"));
    const std::string before = Snapshot(config);
    Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(60)).kind == Kind::kFailed && Snapshot(config) == before, "listing: a folder that cannot be opened is no list: nothing is made");
  }
}

void CopyCannotBeWritten(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "copy-fails");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath backups = BackupsOf(config, "settings.toml");
  TwelveCopies(config, "settings.toml", "settings.toml");
  CHECK(Write(settings, "new bytes\n"));
  {
    // The copy is made whole in a folder of its own and given its name with a rename: the rename fails.
    Fault fault{"rename", PathStartsWith(backups.value() + "/.keep-"), EIO};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    const std::string before = Snapshot(config);
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
    Check(fault.fired == 1 && copy.kind == Kind::kFailed && !copy.Ok(), "copy fails: the caller is told");
    Check(Snapshot(config) == before, "copy fails: nothing else changes: no copy, no leftover, nothing removed, the item as it was");
  }
  {
    // The copy of an item that cannot be read is not made either.
    Fault fault{"read", PathIs(settings), EIO};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    const std::string before = Snapshot(config);
    Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50)).kind == Kind::kFailed && fault.fired > 0 && Snapshot(config) == before,
          "copy fails: an item that cannot be read is not copied, and is not 'nothing to keep'");
  }
  {
    // The item cannot even be looked at: neither is that "not there".
    Fault fault{"lstat", PathIs(settings), EACCES};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50)).kind == Kind::kFailed, "copy fails: an item that cannot be looked at is not 'nothing to keep'");
  }
  if (geteuid() != 0) {
    CHECK(chmod(backups.value().c_str(), 0500) == 0);
    const std::string before = Snapshot(config);
    Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50)).kind == Kind::kFailed && Snapshot(config) == before, "copy fails: a folder that cannot be written changes nothing");
    chmod(backups.value().c_str(), 0700);
  }
  // It works again, and the retention brings it to ten.
  Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50)).kind == Kind::kMade && Copies(config, "settings.toml").size() == 10, "copy: when it works again, ten are kept");
}

void NewestCopyCannotBeCompared(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "compare-fails");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath backups = BackupsOf(config, "settings.toml");
  const std::vector<std::string> names = TwelveCopies(config, "settings.toml", "settings.toml");
  // Ten distinct copies and one more: the newest could not be read, so it is not known that the new copy is not a repeat of it. The copy is made and none is dropped for it.
  {
    const base::FilePath newest = backups.AppendASCII(names.back()).AppendASCII("settings.toml");
    Fault fault{"open", PathIs(newest), EIO};
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
    const crescent::fs::ScopedFaults faults(&hook);
    CHECK(Write(settings, "old 11\n"));  // the same bytes as the newest copy, which cannot be read to tell
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
    Check(fault.fired > 0 && copy.kind == Kind::kMade, "compare fails: the copy is made");
    Check(Copies(config, "settings.toml").size() == 13 && Exists(backups.AppendASCII(names[0])), "compare fails: and no older one is dropped for it");
  }
  CHECK(Write(settings, "something else\n"));
  Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(51)).kind == Kind::kMade && Copies(config, "settings.toml").size() == 10, "compare: when it can be read again, ten are kept");
}

// What somebody put beside an old copy stays, in the folder of the copy, and that folder is no copy any more: of a copy that is dropped only what was copied goes.
void RetentionLeavesWhatIsNotACopy(const base::FilePath& root) {
  using crescent::ConfigMoved;
  for (const std::string item : {"settings.toml", "mods/reader", "replaced/settings.toml"}) {
    const std::string last = item.substr(item.rfind('/') + 1);
    const base::FilePath config = Fresh(root, "retention-beside-" + last + (item.starts_with("replaced/") ? "-replaced" : ""));
    const base::FilePath backups = BackupsOf(config, item);
    const std::vector<std::string> twelve = TwelveCopies(config, item, last == "reader" ? "reader/a.js" : last);
    const base::FilePath oldest = backups.AppendASCII(twelve[0]);
    CHECK(Write(oldest.AppendASCII("notes.txt"), "mine"));
    CHECK(Write(oldest.AppendASCII("more").AppendASCII("x"), "mine too"));
    if (item.starts_with("replaced/")) {
      CHECK(Write(config.AppendASCII("aside"), "a file"));
      Check(!crescent::MoveToConfigBackups(config, "aside", last, ConfigMoved::kReplaced, Start() + base::Days(40)).empty(), "retention beside: moved");
    } else {
      CHECK(Write(last == "reader" ? config.AppendASCII("mods").AppendASCII("reader").AppendASCII("a.js") : config.AppendASCII(last), "new bytes\n"));
      Check(crescent::KeepConfigCopy(config, item, Start() + base::Seconds(50)).kind == Kind::kMade, "retention beside: a copy is made");
    }
    Check(!Exists(oldest.AppendASCII(last)) && Read(oldest.AppendASCII("notes.txt")) == "mine" && Read(oldest.AppendASCII("more").AppendASCII("x")) == "mine too",
          "retention beside: of the oldest the copy went, and what somebody put there stays: " + item);
    Check(!Exists(backups.AppendASCII(twelve[1])) && !Exists(backups.AppendASCII(twelve[2])) && Exists(backups.AppendASCII(twelve[3]).AppendASCII(last)),
          "retention beside: the others that are too many are gone with their folders, and ten are left: " + item);
  }
  // A theme's copy has its files in it, and no folder of its own.
  const base::FilePath themes = Fresh(root, "retention-beside-theme");
  for (const char* const name : {"20270101-000000-000", "20270102-000000-000", "20270103-000000-000"}) CHECK(Write(themes.AppendASCII(name).AppendASCII("crescent.toml"), name));
  CHECK(Write(themes.AppendASCII("20270101-000000-000").AppendASCII("light.mode"), ""));
  CHECK(Write(themes.AppendASCII("20270102-000000-000").AppendASCII("notes.txt"), "mine"));
  crescent::sync_files::DropOldBackups(themes, themes.AppendASCII("20270103-000000-000"), 1, crescent::sync_files::Is::kFile, {"colors.toml", "crescent.toml", "light.mode"});
  Check(!Exists(themes.AppendASCII("20270101-000000-000")) && Exists(themes.AppendASCII("20270103-000000-000").AppendASCII("crescent.toml")), "retention beside: a theme's files go with their folder");
  Check(!Exists(themes.AppendASCII("20270102-000000-000").AppendASCII("crescent.toml")) && Read(themes.AppendASCII("20270102-000000-000").AppendASCII("notes.txt")) == "mine",
        "retention beside: and a file that is none of them stays");
}

// What has the name of the copy but is something else (a folder called settings.toml, a link) is no copy: it stays with all that is in it, and pushes none out.
void RetentionCountsItsOwnKind(const base::FilePath& root) {
  for (const std::string item : {"settings.toml", "mods/reader"}) {
    const bool folder = item == "mods/reader";
    const std::string last = folder ? "reader" : "settings.toml";
    const base::FilePath config = Fresh(root, "retention-kind-" + last);
    const base::FilePath backups = BackupsOf(config, item);
    const std::vector<std::string> twelve = TwelveCopies(config, item, folder ? "reader/a.js" : last);
    CHECK(Write(root.AppendASCII("retention-kind-elsewhere").AppendASCII("a.js"), "elsewhere"));
    // One of each before all the copies, and one between them.
    std::vector<base::FilePath> others, links;
    for (const base::Time when : {Start() - base::Days(1), Start() + base::Milliseconds(10500)}) {
      others.push_back(backups.AppendASCII(crescent::sync_files::Stamp(when)).AppendASCII(last));
      CHECK(Write(folder ? others.back() : others.back().AppendASCII("notes").AppendASCII("mine.txt"), "mine"));
      links.push_back(backups.AppendASCII(crescent::sync_files::Stamp(when + base::Milliseconds(1))).AppendASCII(last));
      CHECK(base::CreateDirectory(links.back().DirName()));
      CHECK(base::CreateSymbolicLink(root.AppendASCII("retention-kind-elsewhere"), links.back()));
    }
    if (folder) CHECK(chmod(backups.AppendASCII(twelve[0]).AppendASCII(last).value().c_str(), 0500) == 0);
    CHECK(Write(folder ? config.AppendASCII("mods").AppendASCII("reader").AppendASCII("a.js") : config.AppendASCII(last), "new bytes\n"));
    Check(crescent::KeepConfigCopy(config, item, Start() + base::Seconds(50)).kind == Kind::kMade, "retention kind: a copy is made: " + item);
    for (const base::FilePath& other : others) {
      Check(Read(folder ? other : other.AppendASCII("notes").AppendASCII("mine.txt")) == "mine", "retention kind: what is no copy stays with all that is in it: " + item);
    }
    for (const base::FilePath& link : links) Check(base::IsLink(link), "retention kind: and so does a link: " + item);
    Check(Read(root.AppendASCII("retention-kind-elsewhere").AppendASCII("a.js")) == "elsewhere", "retention kind: and what it leads to: " + item);
    Check(Exists(backups.AppendASCII(twelve[3]).AppendASCII(last)), "retention kind: they are not counted, so they push no copy out: " + item);
    Check(!Exists(backups.AppendASCII(twelve[2])) && !Exists(backups.AppendASCII(twelve[1])), "retention kind: and ten copies are left: " + item);
    Check(!Exists(backups.AppendASCII(twelve[0])), "retention kind: also a folder that may not be written to goes, from the open folder: " + item);
  }
  // Of a theme's copy that goes, a folder with the name of one of its files stays.
  const base::FilePath themes = Fresh(root, "retention-kind-theme");
  for (const char* const name : {"20270101-000000-000", "20270102-000000-000"}) CHECK(Write(themes.AppendASCII(name).AppendASCII("crescent.toml"), name));
  const base::FilePath odd = themes.AppendASCII("20270101-000000-000").AppendASCII("colors.toml").AppendASCII("mine.txt");
  CHECK(Write(odd, "mine"));
  crescent::sync_files::DropOldBackups(themes, themes.AppendASCII("20270102-000000-000"), 1, crescent::sync_files::Is::kFile, {"colors.toml", "crescent.toml", "light.mode"});
  Check(Read(odd) == "mine" && !Exists(themes.AppendASCII("20270101-000000-000").AppendASCII("crescent.toml")), "retention kind: of a theme's copy the files go, and a folder called colors.toml stays");
}

// A copy that cannot be looked at when the retention lists: the list is not made, so no copy is removed for a count that is one short.
void RetentionCannotLookAtACopy(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "retention-lstat");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath backups = BackupsOf(config, "settings.toml");
  const std::vector<std::string> twelve = TwelveCopies(config, "settings.toml", "settings.toml");
  CHECK(Write(settings, "new bytes\n"));
  // The folder is looked at three times (what is kept, the new name, the retention); the same copy fails to be looked at the third time, which is the retention's.
  Fault fault{"lstat", PathIs(backups.AppendASCII(twelve[5])), EACCES, 3, true};
  const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
  const crescent::fs::ScopedFaults faults(&hook);
  const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
  Check(fault.calls == 3 && fault.fired == 1 && copy.kind == Kind::kMade, "retention lstat fails: the copy is made, and the fault was met in the retention");
  bool all = Copies(config, "settings.toml").size() == 13;
  for (const std::string& name : twelve) all = all && Exists(backups.AppendASCII(name));
  Check(all, "retention lstat fails: all 13 copies survive");
}

// What fails while the copy's data is written or flushed: the caller is told, nothing is left, nothing is removed, the item is as it was.
void CopyDataCannotBeWritten(const base::FilePath& root) {
  const base::FilePath config = Fresh(root, "copy-data-fails");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const base::FilePath reader = config.AppendASCII("mods").AppendASCII("reader");
  const base::FilePath settings_backups = BackupsOf(config, "settings.toml");
  const base::FilePath reader_backups = BackupsOf(config, "mods/reader");
  TwelveCopies(config, "settings.toml", "settings.toml");
  TwelveCopies(config, "mods/reader", "reader/a.txt");
  CHECK(Write(settings, "new bytes\n"));
  CHECK(Write(reader.AppendASCII("a.txt"), "first file"));
  CHECK(Write(reader.AppendASCII("b.txt"), "second file"));
  const std::string before = Snapshot(config);
  for (const char* op : {"write", "fsync"}) {
    {
      // A file item: its only write.
      Fault fault{op, PathStartsWith(settings_backups.value() + "/.keep-"), op == std::string("write") ? ENOSPC : EIO};
      const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) { return fault(what, at); };
      const crescent::fs::ScopedFaults faults(&hook);
      const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(50));
      Check(fault.fired == 1 && copy.kind == Kind::kFailed && !copy.Ok(), std::string("a file's ") + op + " fails: the caller is told");
      Check(Snapshot(config) == before && Read(settings) == "new bytes\n", std::string("a file's ") + op + " fails: the item is as it was, no copy and no staging folder are left, and none of the 12 copies is removed");
    }
    {
      // A folder item: the first file is written, the second fails.
      std::vector<std::string> written;
      Fault fault{op, [&](const std::string& at) { return at.find("/reader/b.txt") != std::string::npos && at.find("/.keep-") != std::string::npos; }, op == std::string("write") ? ENOSPC : EIO};
      const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) {
        if (what == "fsync" && at.find("/.keep-") != std::string::npos) written.push_back(at.substr(at.rfind('/') + 1));
        return fault(what, at);
      };
      const crescent::fs::ScopedFaults faults(&hook);
      const ConfigCopy copy = crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(50));
      Check(fault.fired == 1 && copy.kind == Kind::kFailed && !copy.Ok(), std::string("the second file's ") + op + " fails: the caller is told");
      Check(std::count(written.begin(), written.end(), "a.txt") == 1, std::string("the second file's ") + op + " fails: the first file was written and flushed before");
      Check(Snapshot(config) == before && Read(reader.AppendASCII("a.txt")) == "first file" && Read(reader.AppendASCII("b.txt")) == "second file",
            std::string("the second file's ") + op + " fails: the folder is as it was, the half copy and its staging folder are gone, and none of the 12 copies is removed");
    }
  }
  // The disk works again: both are copied, and each is brought to ten.
  Check(crescent::KeepConfigCopy(config, "settings.toml", Start() + base::Seconds(51)).kind == Kind::kMade && Copies(config, "settings.toml").size() == 10, "data writes: when it works again, ten are kept");
  const ConfigCopy again = crescent::KeepConfigCopy(config, "mods/reader", Start() + base::Seconds(51));
  Check(again.kind == Kind::kMade && Copies(config, "mods/reader").size() == 10 && Read(reader_backups.AppendASCII(again.name).AppendASCII("reader").AppendASCII("b.txt")) == "second file",
        "data writes: and the folder is copied whole");
}

// The names a copy has: only times that exist; and the number after the time, written as a number.
void NamesAndNumbers(const base::FilePath& root) {
  using crescent::sync_files::ParseBackupName;
  for (const char* real : {"20261208-153012-123", "20000229-000000-000", "20240229-235959-999", "16010101-000000-000", "20261231-235959-000", "20270115-080000-000-2", "20270115-080000-000-12", "20270115-080000-000-2147483647"}) {
    Check(ParseBackupName(real).has_value() && ParseBackupName(real)->text() == real && IsCopyName(real), std::string("a real time is a copy's name: ") + real);
  }
  for (const char* no : {"20000231-256199-000", "20001301-000000-000", "20000001-000000-000", "20000100-000000-000", "20000132-000000-000", "20000431-000000-000", "19000229-000000-000", "21000229-000000-000",
                         "20000101-240000-000", "20000101-006000-000", "20000101-000060-000", "15990101-000000-000", "20270115-080000-000-1", "20270115-080000-000-02", "20270115-080000-000-2147483648",
                         "20270115-080000-000-", "20270115-080000-000.bak", "20270115-080000-00", "2027011-5080000-000"}) {
    Check(!ParseBackupName(no).has_value() && !IsCopyName(no), std::string("not a copy's name: ") + no);
  }
  // Twelve copies in one millisecond: -2 to -12, the newest ten kept by the number as a number ("-10" is above "-9", and "-2").
  const base::FilePath config = Fresh(root, "same-moment");
  const base::FilePath settings = config.AppendASCII("settings.toml");
  const std::string stamp = crescent::sync_files::Stamp(Start());
  std::vector<std::string> names;
  for (int i = 0; i < 12; ++i) {
    CHECK(Write(settings, "bytes " + std::to_string(i) + "\n"));
    const ConfigCopy copy = crescent::KeepConfigCopy(config, "settings.toml", Start());
    Check(copy.kind == Kind::kMade, "one moment: copy " + std::to_string(i) + " is made");
    names.push_back(copy.name);
  }
  Check(names[0] == stamp && names[1] == stamp + "-2" && names[9] == stamp + "-10" && names[11] == stamp + "-12", "one moment: the names count up, past -9");
  std::vector<std::string> kept(names.begin() + 2, names.end());
  Check(Copies(config, "settings.toml") == kept && Copies(config, "settings.toml").back() == stamp + "-12", "one moment: twelve copies keep the newest ten, in numeric order");
  Check(!Exists(BackupsOf(config, "settings.toml").AppendASCII(stamp)) && !Exists(BackupsOf(config, "settings.toml").AppendASCII(stamp + "-2")) && Exists(BackupsOf(config, "settings.toml").AppendASCII(stamp + "-3")),
        "one moment: the first two are the ones removed");
  // The end of the numbers: no name above the newest copy, so no copy (and no overflow).
  const std::string last = stamp + "-2147483647";
  {
    const base::FilePath end = Fresh(root, "counter-end");
    MakeCopy(end, "settings.toml", last, "settings.toml", "the last name");
    CHECK(Write(end.AppendASCII("settings.toml"), "x"));
    const std::string before = Snapshot(end);
    Check(crescent::KeepConfigCopy(end, "settings.toml", Start()).kind == Kind::kFailed && Snapshot(end) == before, "counter end: nothing above -2147483647, so no copy");
    Check(crescent::KeepConfigCopy(end, "settings.toml", Start() - base::Hours(5)).kind == Kind::kFailed && Snapshot(end) == before, "counter end: nor with the clock set back");
  }
  {
    const base::FilePath near = Fresh(root, "counter-near");
    MakeCopy(near, "settings.toml", stamp + "-2147483645", "settings.toml", "old");
    CHECK(Write(BackupsOf(near, "settings.toml").AppendASCII(stamp + "-2147483646"), "a file in the way"));
    CHECK(Write(near.AppendASCII("settings.toml"), "x"));
    const ConfigCopy copy = crescent::KeepConfigCopy(near, "settings.toml", Start());
    Check(copy.kind == Kind::kMade && copy.name == last, "counter near the end: the next free name is -2147483647");
    CHECK(Write(near.AppendASCII("settings.toml"), "y"));
    Check(crescent::KeepConfigCopy(near, "settings.toml", Start()).kind == Kind::kFailed, "counter near the end: and then there is no name above it");
  }
  {
    // Names taken by files (which are no copies, but hold the names): the search for a free one runs out at the end of the numbers.
    const base::FilePath taken = Fresh(root, "counter-taken");
    MakeCopy(taken, "settings.toml", stamp + "-2147483645", "settings.toml", "old");
    CHECK(Write(BackupsOf(taken, "settings.toml").AppendASCII(stamp + "-2147483646"), "a file in the way"));
    CHECK(Write(BackupsOf(taken, "settings.toml").AppendASCII(last), "another file in the way"));
    CHECK(Write(taken.AppendASCII("settings.toml"), "x"));
    const std::string before = Snapshot(taken);
    Check(crescent::KeepConfigCopy(taken, "settings.toml", Start()).kind == Kind::kFailed && Snapshot(taken) == before, "counter taken: no free name before the end of the numbers: no copy");
  }
}

// A file of the person's that lost its place, or one that was replaced, is moved out of the config folder by one rename.
void MovedAside(const base::FilePath& root) {
  using crescent::ConfigMoved;
  const base::FilePath config = Fresh(root, "aside");
  const std::string beside = ".crescent-tmp-0123456789abcdef";
  const std::string item = "settings.toml";
  const base::FilePath source = config.AppendASCII(beside);
  MakeCopy(config, item, crescent::sync_files::Stamp(Start()), item, "a copy");
  for (const auto& [what, place] : {std::make_pair(ConfigMoved::kReplaced, std::string("replaced/settings.toml")), std::make_pair(ConfigMoved::kSave, std::string("saves/settings.toml"))}) {
    // Twelve that are forty days old, and two that are ten.
    const base::Time now = Start() + base::Days(40);
    for (int i = 0; i < 12; ++i) MakeCopy(config, place, crescent::sync_files::Stamp(Start() + base::Seconds(i)), item, "old " + std::to_string(i));
    for (int i = 0; i < 2; ++i) MakeCopy(config, place, crescent::sync_files::Stamp(Start() + base::Days(30) + base::Seconds(i)), item, "young " + std::to_string(i));
    CHECK(Write(source, "a file"));
    {
      Fault rename{"rename", PathIs(source)};
      crescent::fs::FaultHook hook = std::ref(rename);
      const crescent::fs::ScopedFaults faults(&hook);
      Check(crescent::MoveToConfigBackups(config, beside, item, what, now).empty() && rename.fired == 1, "aside: a rename that fails is not a move: " + place);
    }
    Check(Read(source) == "a file" && Copies(config, place).size() == 14, "aside: the file is where it was, no folder is left, and nothing went for it: " + place);
    {
      // The folder it was moved into cannot be flushed: it comes back, and the write is not over.
      Fault flush{"fsync", PathIs(BackupsOf(config, place).AppendASCII(crescent::sync_files::Stamp(now)))};
      crescent::fs::FaultHook hook = std::ref(flush);
      const crescent::fs::ScopedFaults faults(&hook);
      Check(crescent::MoveToConfigBackups(config, beside, item, what, now).empty() && flush.fired == 1, "aside: a new name that may not be on the disk is not a move: " + place);
    }
    Check(Read(source) == "a file" && Copies(config, place).size() == 14, "aside: the file was renamed back, no folder is left, and nothing went for it: " + place);
    base::File open(source, base::File::FLAG_OPEN | base::File::FLAG_APPEND);
    const std::string moved = crescent::MoveToConfigBackups(config, beside, item, what, now);
    Check(moved == "config-backups/" + place + "/" + crescent::sync_files::Stamp(now) + "/settings.toml" && !Exists(source), "aside: moved, and the path is said: " + moved);
    Check(open.IsValid() && open.WriteAtCurrentPosAndCheck(base::as_byte_span(std::string_view(", and more"))) && Read(config.Append(moved)) == "a file, and more",
          "aside: it is the same file: what a program that had it open writes is in it");
    Check(Copies(config, place).size() == (what == ConfigMoved::kReplaced ? 10u : 15u), "aside: of the replaced files the newest ten stay, of the saves every one: " + place);
    CHECK(Write(source, "a file"));
    const std::string back = crescent::MoveToConfigBackups(config, beside, item, what, Start());  // a clock that was set back
    Check(!back.empty() && Read(config.Append(back)) == "a file" && back.ends_with("/" + Copies(config, place).back() + "/settings.toml"), "aside: with a clock that was set back it is the newest still: " + place);
    CHECK(base::CreateSymbolicLink(base::FilePath("nowhere"), source));
    const std::string link = crescent::MoveToConfigBackups(config, beside, item, what, now + base::Minutes(2));
    Check(!link.empty() && !Exists(source) && base::IsLink(config.Append(link)), "aside: a link is moved as a link: " + place);
    Check(crescent::MoveToConfigBackups(config, beside, item, what, now).empty(), "aside: nothing there is nothing moved: " + place);
  }
  Check(Copies(config, item).size() == 1, "aside: the copies a change keeps are not counted with them");
  // Younger than thirty days, all stay, whatever their number.
  const base::Time later = Start() + base::Days(100);
  for (int i = 0; i < 15; ++i) {
    CHECK(Write(source, "a file"));
    Check(!crescent::MoveToConfigBackups(config, beside, item, ConfigMoved::kReplaced, later + base::Seconds(i)).empty(), "aside: moved: " + std::to_string(i));
  }
  Check(Copies(config, "replaced/settings.toml").size() == 16, "aside: fifteen of one day all stay, and of the old ones only the link, which is no copy of a file");
  {
    // A stop between the new folder and the rename leaves it empty. Twelve of those push nothing out.
    const base::FilePath stopped = Fresh(root, "aside-stopped");
    const std::string place = "replaced/settings.toml";
    for (int i = 0; i < 3; ++i) MakeCopy(stopped, place, crescent::sync_files::Stamp(Start() + base::Seconds(i)), item, "old " + std::to_string(i));
    for (int i = 0; i < 12; ++i) CHECK(base::CreateDirectory(BackupsOf(stopped, place).AppendASCII(crescent::sync_files::Stamp(Start() + base::Days(1) + base::Seconds(i)))));
    CHECK(Write(stopped.AppendASCII(beside), "a file"));
    Check(!crescent::MoveToConfigBackups(stopped, beside, item, ConfigMoved::kReplaced, later).empty() && Copies(stopped, place).size() == 16, "aside: an empty folder is no copy, and three old ones stay");
    for (int i = 0; i < 7; ++i) {
      CHECK(Write(stopped.AppendASCII(beside), "a file"));
      Check(!crescent::MoveToConfigBackups(stopped, beside, item, ConfigMoved::kReplaced, later + base::Seconds(i + 1)).empty(), "aside: moved after a stop: " + std::to_string(i));
    }
    Check(!Exists(BackupsOf(stopped, place).AppendASCII(crescent::sync_files::Stamp(Start()))) && Exists(BackupsOf(stopped, place).AppendASCII(crescent::sync_files::Stamp(Start() + base::Seconds(1)))),
          "aside: with eleven that hold the file the oldest of them goes");
  }
  CHECK(Write(source, "a file"));
  for (const char* name : {"", ".", "..", "../x", "config-backups/settings.toml"}) {
    Check(crescent::MoveToConfigBackups(config, name, item, ConfigMoved::kSave, Start()).empty(), std::string("aside: not a name: ") + name);
  }
  for (const char* name : {"../settings.toml", "replaced/x", "saves/x", "saves"}) {
    Check(crescent::MoveToConfigBackups(config, beside, name, ConfigMoved::kSave, Start()).empty() && Read(source) == "a file", std::string("aside: not an item: ") + name);
    Check(crescent::KeepConfigCopy(config, name, Start()).kind == Kind::kFailed, std::string("aside: and no copy is kept of it: ") + name);
  }
  const base::FilePath linked = root.AppendASCII("aside-link");
  CHECK(base::CreateSymbolicLink(config, linked));
  Check(crescent::MoveToConfigBackups(linked, beside, item, ConfigMoved::kSave, Start()).empty() && Read(source) == "a file", "aside: not through a linked folder");
}

// The caller has opened the config folder, and at some moment another one gets its place. Nothing of that one is copied, moved or removed, and nothing is put into it.
// What a write of a mode leaves beside it is in modes/, and goes to the place of that mode.
void MovedAsideFromAFolder(const base::FilePath& root) {
  using crescent::ConfigMoved;
  const base::FilePath config = Fresh(root, "aside-modes");
  const base::FilePath modes = config.AppendASCII("modes");
  const std::string beside = ".crescent-tmp-0123456789abcdef";
  const std::string item = "modes/focus.toml";
  CHECK(Write(modes.AppendASCII(beside), "a mode") && Write(config.AppendASCII(beside), "another file"));
  crescent::fs::OpenResult opened = crescent::fs::OpenResult::kFailed;
  const crescent::fs::Folder open = crescent::fs::Folder::Open(config.value(), &opened);
  const crescent::fs::Folder from = crescent::fs::Folder::Open(modes.value(), &opened);
  Check(open.ok() && from.ok(), "aside from modes/: both are open");
  Check(crescent::MoveToConfigBackups(config, beside, "settings.toml", ConfigMoved::kSave, Start(), &open, &from).empty() && Read(modes.AppendASCII(beside)) == "a mode", "aside from modes/: not to the place of another file");
  const std::string moved = crescent::MoveToConfigBackups(config, beside, item, ConfigMoved::kSave, Start(), &open, &from);
  Check(moved == "config-backups/saves/modes/focus.toml/" + crescent::sync_files::Stamp(Start()) + "/focus.toml" && !Exists(modes.AppendASCII(beside)), "aside from modes/: moved, and the path is said: " + moved);
  Check(Read(config.Append(moved)) == "a mode" && Read(config.AppendASCII(beside)) == "another file", "aside from modes/: the one in modes/, and not one of that name above it");
  // Another modes/ is there by now.
  CHECK(Write(modes.AppendASCII(beside), "a mode") && base::Move(modes, config.AppendASCII("away")) && Write(modes.AppendASCII(beside), "theirs"));
  Check(crescent::MoveToConfigBackups(config, beside, item, ConfigMoved::kReplaced, Start(), &open, &from).empty() && Read(modes.AppendASCII(beside)) == "theirs" &&
            Read(config.AppendASCII("away").AppendASCII(beside)) == "a mode",
        "aside from modes/: nothing is moved in either");

  // The saves of all modes, in one list.
  MakeCopy(config, "saves/modes/deep.toml", crescent::sync_files::Stamp(Start() + base::Minutes(1)), "deep.toml", "a later one");
  MakeCopy(config, "saves/modes/deep.toml", crescent::sync_files::Stamp(Start() - base::Minutes(1)), "deep.toml", "an earlier one");
  crescent::ConfigSaves saves;
  const std::vector<std::string> all = saves.ListOfFolder(config, "modes");
  Check(all.size() == 3 && all[1] == moved && Read(config.Append(all[0])) == "a later one" && Read(config.Append(all[2])) == "an earlier one", "aside from modes/: listed together, the newest first");
  const int reads = saves.reads();
  Check(saves.ListOfFolder(config, "modes") == all && saves.reads() == reads, "aside from modes/: and not read again while nothing changes");
  Check(saves.List(config, "settings.toml").empty() && saves.ListOfFolder(config, "themes").empty() && saves.ListOfFolder(config, "modes/deep.toml").empty(), "aside from modes/: and no other file's");
}

void AnotherFolderTakesThePlace(const base::FilePath& root) {
  using crescent::ConfigMoved;
  if (!crescent::fs::FaultsAvailable()) return;
  const std::string beside = ".crescent-tmp-0123456789abcdef";
  const std::string item = "settings.toml";
  int number = 0;
  struct Two {
    base::FilePath config, other, away;
    crescent::fs::Folder open;
    std::string before;  // of the other folder
    bool swapped = false;
    void Swap() {
      if (std::exchange(swapped, true)) return;
      CHECK(base::Move(config, away) && base::Move(other, config));
    }
    base::FilePath First() const { return swapped ? away : config; }
    std::string Other() const { return Snapshot(swapped ? config : other); }
  };
  auto two = [&] {
    Two made;
    made.config = Fresh(root, "place-" + std::to_string(++number));
    made.other = made.config.DirName().AppendASCII("other");
    made.away = made.config.DirName().AppendASCII("away");
    CHECK(Write(made.config.AppendASCII(item), "mine") && Write(made.config.AppendASCII(beside), "a file"));
    CHECK(Write(made.other.AppendASCII(item), "of another") && Write(made.other.AppendASCII(beside), "another file"));
    // The other one has more old copies than are kept, so a copy or a move there would remove some.
    TwelveCopies(made.other, item, item);
    TwelveCopies(made.other, "replaced/" + item, item);
    crescent::fs::OpenResult opened = crescent::fs::OpenResult::kFailed;
    made.open = crescent::fs::Folder::Open(made.config.value(), &opened);
    CHECK(made.open.ok());
    made.before = Snapshot(made.other);
    return made;
  };
  const base::Time now = Start() + base::Days(100);

  for (const ConfigMoved what : {ConfigMoved::kReplaced, ConfigMoved::kSave}) {
    const std::string name = what == ConfigMoved::kReplaced ? "place: replaced" : "place: a save";
    {
      Two w = two();
      Check(!crescent::MoveToConfigBackups(w.config, beside, item, what, now, &w.open).empty() && !Exists(w.config.AppendASCII(beside)), name + ": the very folder: moved");
      w = two();
      w.Swap();
      const std::string first = Snapshot(w.away);
      Check(crescent::MoveToConfigBackups(w.config, beside, item, what, now, &w.open).empty() && w.Other() == w.before && Snapshot(w.away) == first, name + ": another folder is there: nothing is moved in either");
    }
    // At each question to the file system in turn; where the system has no such rename, too.
    for (const bool by_path : {false, true}) {
      bool ended = false;
      for (int at = 0; !ended && at < 400; ++at) {
        Two w = two();
        int asked = 0;
        bool refused = false;
        const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string&) {
          if (asked++ == at) w.Swap();
          return by_path && op == "rename" && !std::exchange(refused, true) ? ENOTSUP : 0;
        };
        std::string moved;
        {
          const crescent::fs::ScopedFaults faults(&hook);
          moved = crescent::MoveToConfigBackups(w.config, beside, item, what, now, &w.open);
        }
        ended = !w.swapped;
        const std::string when = name + (by_path ? ", by the path" : "") + ", at " + std::to_string(at);
        Check(w.Other() == w.before, when + ": the other folder is as it was");
        Check(moved.empty() ? Read(w.First().AppendASCII(beside)) == "a file" : Read(w.First().Append(moved)) == "a file", when + ": the file is where the answer says, in the folder that was opened");
      }
      Check(ended, name + ": every question was one to stop at");
    }
  }
  bool ended = false;
  for (int at = 0; !ended && at < 2000; ++at) {
    Two w = two();
    int asked = 0;
    const crescent::fs::FaultHook hook = [&](const std::string&, const std::string&) {
      if (asked++ == at) w.Swap();
      return 0;
    };
    ConfigCopy copy;
    {
      const crescent::fs::ScopedFaults faults(&hook);
      copy = crescent::KeepConfigCopy(w.config, item, now, &w.open);
    }
    ended = !w.swapped;
    if (ended) Check(copy.kind == Kind::kMade, "place: a copy of the very folder is made");
    const base::FilePath theirs = w.swapped ? w.config : w.other;
    Check(Copies(theirs, item).size() >= 12 && Read(theirs.AppendASCII(item)) == "of another", "place: a copy at " + std::to_string(at) + ": nothing of the other folder goes");
  }
  Check(ended, "place: every question of a copy was one to stop at");
  {
    Two w = two();
    w.Swap();
    Check(crescent::KeepConfigCopy(w.config, item, now, &w.open).kind == Kind::kFailed && w.Other() == w.before, "place: no copy is made of another folder's file");
    w = two();
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op == "read" && at == w.config.AppendASCII(item).value()) w.Swap();
      return 0;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::KeepConfigCopy(w.config, item, now, &w.open).kind == Kind::kFailed && w.swapped && w.Other() == w.before, "place: nor one into it, when it came while the file was read");
  }
  {
    Two w = two();
    bool renamed = false;
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (renamed && op == "open" && at == w.config.value()) w.Swap();
      renamed = renamed || op == "rename";
      return 0;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::KeepConfigCopy(w.config, item, now, &w.open).kind == Kind::kFailed && w.swapped && w.Other() == w.before, "place: and no old copy of it goes");
  }
}

#endif  // BUILDFLAG(IS_POSIX)

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
#if BUILDFLAG(IS_POSIX)
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = base::MakeAbsoluteFilePath(temp.GetPath());
  MarkerRoundTrip(root);
  FourAnswers(root);
  MarkerWriteFails(root);
  Retention(root);
  FolderItems(root);
  Refusals(root);
  ListingFailsHalfWay(root);
  CopyCannotBeWritten(root);
  NewestCopyCannotBeCompared(root);
  RetentionLeavesWhatIsNotACopy(root);
  RetentionCountsItsOwnKind(root);
  RetentionCannotLookAtACopy(root);
  CopyDataCannotBeWritten(root);
  NamesAndNumbers(root);
  MovedAside(root);
  MovedAsideFromAFolder(root);
  AnotherFolderTakesThePlace(root);
#endif
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
