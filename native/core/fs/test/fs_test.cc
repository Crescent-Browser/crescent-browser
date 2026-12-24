// Copyright 2026 Crescent Authors. MIT License.
// What the file layer gained when the browser's sync files began to share it (the rest of it is tested through the command-line tool, ctest `crescent_cli`): the read of a file
// that is ours (a link at the end is an error, a file with two names is not a regular file, absent is only ENOENT or ENOTDIR), the number of names a look at a file reports,
// and the fault hook on both. Run from a temporary folder of its own.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/fs/fs.h"

namespace {

using namespace crescent::fs;

int g_checks = 0;
int g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

void Write(const std::string& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary);
  out << text;
}

}  // namespace

int main() {
  const char* tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/crescent-fs-test-XXXXXX";
  const char* made = mkdtemp(pattern.data());
  if (!made) return 2;
  const std::string root(made);
  // The tests of faults mean nothing without the hook: fail at once, not by passing for want of any fault.
#ifdef CRESCENT_FS_EXPECT_NO_FAULTS
  // An official build has no hook: say so, and stop, since every check below makes a call fail.
  Check(!FaultsAvailable(), "an official build has no fault hook");
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
#endif
  Check(FaultsAvailable(), "the fault hook is compiled in (CRESCENT_FS_FAULTS)");
  const std::string file = root + "/marker", link = root + "/link", hard = root + "/hard", folder = root + "/folder";
  Write(file, "abc\n");
  Check(symlink("marker", link.c_str()) == 0 && ::link(file.c_str(), hard.c_str()) == 0 && mkdir(folder.c_str(), 0755) == 0, "the test's folder was made");

  std::string text;
  int error = -1;
  // The reader that follows links is unchanged, and the one for a file of ours is told apart from it.
  Check(ReadRegularFile(link, 128, &text, &error) == ReadOutcome::kOk && text == "abc\n", "a link is followed by ReadRegularFile");

  // `hard` and `file` are one file with two names, so the file of ours is refused by either name; a file with one name is read.
  error = -1;
  Check(ReadOwnRegularFile(file, 128, &text, &error) == ReadOutcome::kNotRegular && text.empty(), "own: a file with two names is not a regular file");
  Check(ReadOwnRegularFile(hard, 128, &text, &error) == ReadOutcome::kNotRegular, "own: and so is the other name");
  Check(unlink(hard.c_str()) == 0, "one name is removed");
  error = -1;
  Check(ReadOwnRegularFile(file, 128, &text, &error) == ReadOutcome::kOk && text == "abc\n" && error == 0, "own: a file with one name is read");
  Check(ReadOwnRegularFile(file, 3, &text, &error) == ReadOutcome::kTooLarge, "own: a file over the limit is too large");

  error = 0;
  Check(ReadOwnRegularFile(link, 128, &text, &error) == ReadOutcome::kFailed && error != 0 && text.empty(), "own: a link is an error, never read through and never absent");
  const std::string nowhere = root + "/dangling";
  Check(symlink("nowhere", nowhere.c_str()) == 0, "a link to nowhere was made");
  error = 0;
  Check(ReadOwnRegularFile(nowhere, 128, &text, &error) == ReadOutcome::kFailed && error != 0, "own: a link to nowhere is an error, not absent");
  Check(ReadOwnRegularFile(folder, 128, &text, &error) == ReadOutcome::kNotRegular, "own: a folder is not a regular file");
  error = 0;
  Check(ReadOwnRegularFile(root + "/none", 128, &text, &error) == ReadOutcome::kAbsent && error == 0, "own: ENOENT is absent");
  Check(ReadOwnRegularFile(file + "/below", 128, &text, &error) == ReadOutcome::kAbsent, "own: ENOTDIR is absent");

  // Faults reach it, and an error is an error, not absent.
  for (const int code : {EACCES, EIO}) {
    const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "open" && path == file ? code : 0; };
    const ScopedFaults faults(&hook);
    error = 0;
    Check(ReadOwnRegularFile(file, 128, &text, &error) == ReadOutcome::kFailed && error == code, "own: a fault on open is an error");
  }
  {
    const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "read" && path == file ? EIO : 0; };
    const ScopedFaults faults(&hook);
    error = 0;
    Check(ReadOwnRegularFile(file, 128, &text, &error) == ReadOutcome::kFailed && error == EIO && text.empty(), "own: a fault on read is an error with nothing read");
  }

  // The number of names.
  unsigned long names = 99;
  Check(KindOf(file, &error, &names) == PathKind::kFile && names == 1, "KindOf: a file with one name");
  Check(::link(file.c_str(), hard.c_str()) == 0 && KindOf(file, &error, &names) == PathKind::kFile && names == 2, "KindOf: a file with two names");
  Check(KindOf(link, &error, &names) == PathKind::kLink, "KindOf: a link is a link");
  Check(KindOf(root + "/none", &error, &names) == PathKind::kAbsent && names == 0, "KindOf: absent, no names");
  Check(KindOf(file, &error) == PathKind::kFile, "KindOf: the names are optional");

  // Comparing two files: every read is checked, and a failed one is an error, never the end of the file.
  {
    const std::string one = root + "/one", two = root + "/two", same = root + "/same", longer = root + "/longer", other = root + "/other";
    const std::string big(20000, 'x');  // more than one chunk
    std::string big_other = big;
    big_other[19999] = 'y';
    Write(one, big);
    Write(same, big);
    Write(other, big_other);
    Write(longer, big + "x");
    Write(two, "abc\n");
    error = -1;
    Check(CompareRegularFiles(one, same, 1 << 20, &error) == Comparison::kSame && error == 0, "compare: the same bytes");
    Check(CompareRegularFiles(one, other, 1 << 20, &error) == Comparison::kDifferent, "compare: a byte that differs, in the second chunk");
    Check(CompareRegularFiles(one, longer, 1 << 20, &error) == Comparison::kDifferent, "compare: another size");
    Check(CompareRegularFiles(one, root + "/none", 1 << 20, &error) == Comparison::kError && error == ENOENT, "compare: a file that is not there is an error, not different");
    Check(CompareRegularFiles(one, folder, 1 << 20, &error) == Comparison::kError, "compare: a folder is an error");
    Check(CompareRegularFiles(one, same, 100, &error) == Comparison::kError && error == 0, "compare: over the limit is an error");
    Check(CompareRegularFiles(link, file, 128, &error) == Comparison::kSame, "compare: a link is followed");
    // A read that fails on the second file, after the first chunk of both matched, and at the first read of the first file: an error each time. A comparison that took a
    // failed read for the end of the file would call `one` and `other` the same when they differ only past the point where the read fails.
    for (const std::string& failing : {one, other}) {
      int reads = 0;
      const FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (op != "read" || path != failing) return 0;
        return ++reads >= 2 ? EIO : 0;  // the first chunk is read, the second fails
      };
      const ScopedFaults faults(&hook);
      error = 0;
      Check(CompareRegularFiles(one, other, 1 << 20, &error) == Comparison::kError && error == EIO, "compare: a read that fails is an error (" + failing + ")");
    }
    {
      const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "open" && path == same ? EACCES : 0; };
      const ScopedFaults faults(&hook);
      error = 0;
      Check(CompareRegularFiles(one, same, 1 << 20, &error) == Comparison::kError && error == EACCES, "compare: a file that cannot be opened is an error");
    }
    // Both files grow the same way after their size was taken, past the limit, and what they gained ends in a short chunk: the limit is looked at on that last chunk too,
    // or the two are "the same" though neither was read within the limit it was given.
    {
      const std::string grown_a = root + "/grown-a", grown_b = root + "/grown-b";
      Write(grown_a, std::string(8192, 'g'));  // exactly one chunk, and under the limit below
      Write(grown_b, std::string(8192, 'g'));
      bool grew = false;
      const FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (op != "read" || path != grown_a || grew) return 0;
        grew = true;
        for (const std::string& file : {grown_a, grown_b}) {
          std::ofstream out(file, std::ios::binary | std::ios::app);
          out << std::string(5000, 'h');  // 13,192 bytes in all, the last chunk 5,000
        }
        return 0;
      };
      const ScopedFaults faults(&hook);
      error = -1;
      Check(CompareRegularFiles(grown_a, grown_b, 10000, &error) == Comparison::kError && grew && error == 0, "compare: two files that grow past the limit, ending in a short chunk, are an error");
    }
    // The same, with other bytes in what they gained: the limit is looked at before the bytes of a chunk are compared, so files that grew past it are an error, not "different".
    {
      const std::string grown_a = root + "/grown-c", grown_b = root + "/grown-d";
      Write(grown_a, std::string(8192, 'g'));
      Write(grown_b, std::string(8192, 'g'));
      bool grew = false;
      const FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (op != "read" || path != grown_a || grew) return 0;
        grew = true;
        std::ofstream(grown_a, std::ios::binary | std::ios::app) << std::string(5000, 'h');
        std::ofstream(grown_b, std::ios::binary | std::ios::app) << std::string(5000, 'i');  // other bytes: 13,192 in all, the last chunk differs
        return 0;
      };
      const ScopedFaults faults(&hook);
      error = -1;
      Check(CompareRegularFiles(grown_a, grown_b, 10000, &error) == Comparison::kError && grew && error == 0, "compare: files that grow past the limit with other bytes are an error, not different");
    }
    // Within the limit the same two files are different, as before.
    Check(CompareRegularFiles(root + "/grown-c", root + "/grown-d", 1 << 20, &error) == Comparison::kDifferent, "compare: the same grown files within the limit are different");
  }

  // Renaming: rename(2) and nothing else.
  {
    const std::string from = root + "/from", to = root + "/to", full = root + "/full";
    Check(mkdir(from.c_str(), 0755) == 0 && mkdir(full.c_str(), 0755) == 0, "rename: folders were made");
    Write(from + "/inside", "x");
    Write(full + "/there", "y");
    Check(Rename(from, full) == ENOTEMPTY || Rename(from, full) == EEXIST, "rename: a folder is not moved over one that holds something, and nothing is changed");
    Check(KindOf(from + "/inside") == PathKind::kFile && KindOf(full + "/there") == PathKind::kFile, "rename: both are as they were");
    Check(Rename(from, to) == 0 && KindOf(from) == PathKind::kAbsent && KindOf(to + "/inside") == PathKind::kFile, "rename: a folder moves whole");
    Check(Rename(root + "/none", root + "/nowhere") == ENOENT, "rename: a path that is not there gives its errno");
    {
      const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "rename" && path == to ? EXDEV : 0; };
      const ScopedFaults faults(&hook);
      Check(Rename(to, from) == EXDEV && KindOf(to + "/inside") == PathKind::kFile && KindOf(from) == PathKind::kAbsent, "rename: a fault is an errno, and nothing moved");
    }
  }

  // Writing a new file: whole, once, and never over something.
  {
    const std::string made_path = root + "/new", bytes(200000, 'q');
    bool made = true;
    std::string back;
    int error = 0;
    Check(WriteNewFile(made_path, 0600, bytes, &made) == 0 && made && ReadOwnRegularFile(made_path, 1 << 20, &back, &error) == ReadOutcome::kOk && back == bytes, "write: a new file holds every byte");
    Check(WriteNewFile(made_path, 0600, "other", &made) == EEXIST && !made, "write: a file that is there is not written over, and was not made by this call");
    Check(ReadOwnRegularFile(made_path, 1 << 20, &back, &error) == ReadOutcome::kOk && back == bytes, "write: and it is as it was");
    const std::string target = root + "/target", through = root + "/through";
    Check(symlink(target.c_str(), through.c_str()) == 0, "write: a link was made");
    Check(WriteNewFile(through, 0600, "x", &made) != 0 && !made && KindOf(target) == PathKind::kAbsent, "write: a link at the end is not followed");
    Check(WriteNewFile(root + "/none/below", 0600, "x", &made) == ENOENT && !made, "write: a folder that is not there is its errno");
    {
      const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "write" && path == root + "/cut" ? ENOSPC : 0; };
      const ScopedFaults faults(&hook);
      made = false;
      Check(WriteNewFile(root + "/cut", 0600, "abc", &made) == ENOSPC && made && KindOf(root + "/cut") == PathKind::kFile, "write: a failed write is its errno, and the file it made is left for the caller");
    }
    {
      const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "fsync" && path == root + "/flush" ? EIO : 0; };
      const ScopedFaults faults(&hook);
      Check(WriteNewFile(root + "/flush", 0600, "abc", &made) == EIO && made, "write: a failed flush is its errno");
    }
    {
      const FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "open" && path == root + "/denied" ? EACCES : 0; };
      const ScopedFaults faults(&hook);
      Check(WriteNewFile(root + "/denied", 0600, "abc", &made) == EACCES && !made && KindOf(root + "/denied") == PathKind::kAbsent, "write: a failed open makes nothing");
    }
  }

  // A listing that stops: NamesUpTo reads at most limit + 1 names of a folder, however many it holds.
  {
    const std::string many = root + "/many";
    Check(mkdir(many.c_str(), 0755) == 0, "names: a folder was made");
    for (int i = 0; i < 12; ++i) Write(many + "/f" + std::string(i < 10 ? "0" : "") + std::to_string(i), "x");
    OpenResult result = OpenResult::kFailed;
    Folder opened = Folder::OpenBelow(many, {}, false, &result, nullptr, 0755, &error);
    Check(result == OpenResult::kOk, "names: the folder opens");
    bool more = true;
    std::vector<std::string> names = opened.NamesUpTo(5, &more, &error);
    Check(error == 0 && more && names.size() == 5 && std::is_sorted(names.begin(), names.end()), "names: five of twelve, sorted, and more is said");
    names = opened.NamesUpTo(12, &more, &error);
    Check(error == 0 && !more && names.size() == 12, "names: exactly the number held is not more");
    names = opened.NamesUpTo(13, &more, &error);
    Check(!more && names.size() == 12, "names: a limit above the number held");
    names = opened.NamesUpTo(0, &more, &error);
    Check(more && names.empty(), "names: a limit of none");
    names = opened.NamesUpTo(11, nullptr, &error);
    Check(error == 0 && names.size() == 11, "names: more may be left out");
    Check(opened.Names(&error).size() == 12 && error == 0, "names: Names is every name");
    // The reads: with a limit of 5, the 5 names, the one more, "." and ".." (a system may give them anywhere), and no more.
    int reads = 0;
    const FaultHook count = [&](const std::string& op, const std::string& path) {
      if (op == "readdir" && path == many) ++reads;
      return 0;
    };
    {
      const ScopedFaults faults(&count);
      opened.NamesUpTo(5, &more, &error);
    }
    Check(reads > 0 && reads <= 5 + 1 + 2, "names: the reads stop after the limit: " + std::to_string(reads));
    reads = 0;
    {
      const ScopedFaults faults(&count);
      opened.Names(&error);
    }
    Check(reads >= 12, "names: and Names reads them all: " + std::to_string(reads));
  }

  // The calls of an open folder that a code folder is read and made with: nothing is looked up by path name again.
  {
    const std::string held = root + "/code-held", other = root + "/code-other", moved = root + "/code-moved";
    Check(mkdir(held.c_str(), 0755) == 0 && mkdir(other.c_str(), 0755) == 0, "held: two folders were made");
    for (int i = 0; i < 10; ++i) Write(held + "/f" + std::to_string(i), "x");
    OpenResult opened = OpenResult::kFailed;
    int error = 0;
    Folder folder = Folder::Open(held, &opened, &error);
    Check(folder.ok() && opened == OpenResult::kOk, "held: the folder is open");
    // A link at the end is refused by Open, and followed once when asked to: what is held is then the folder it led to, whatever the link leads to afterwards.
    {
      const std::string via = root + "/code-via";
      Check(symlink(held.c_str(), via.c_str()) == 0, "held: a link to the folder");
      OpenResult linked = OpenResult::kOk;
      Check(!Folder::Open(via, &linked, &error).ok() && linked == OpenResult::kLink, "Open: a link at the end is not followed");
      Folder followed = Folder::Open(via, &linked, &error, /*follow_link=*/true);
      Check(followed.PathNow() == Canonical(held), "PathNow: the folder itself, not the link it was opened by: " + followed.PathNow());
      Check(followed.ok() && linked == OpenResult::kOk && followed.Kind("f1") == PathKind::kFile, "Open: with follow_link it is, and the folder is the one it led to");
      Check(unlink(via.c_str()) == 0 && symlink(other.c_str(), via.c_str()) == 0, "held: the link now leads elsewhere");
      Check(followed.Kind("f1") == PathKind::kFile, "Open: what is held is still the first folder");
      Check(unlink(via.c_str()) == 0 && symlink((root + "/code-nowhere").c_str(), via.c_str()) == 0, "held: a link to nowhere");
      Check(!Folder::Open(via, &linked, &error, true).ok() && linked == OpenResult::kMissing, "Open: a link to nowhere is missing");
      unlink(via.c_str());
      const std::string gone = root + "/code-gone";
      Check(mkdir(gone.c_str(), 0755) == 0, "held: a folder to remove");
      const Folder removed = Folder::Open(gone, &linked, &error);
      Check(removed.PathNow() == Canonical(gone), "PathNow: it is there");
      Check(rmdir(gone.c_str()) == 0 && removed.PathNow().empty(), "PathNow: none for a folder that was removed: " + removed.PathNow());
      Check(mkdir(gone.c_str(), 0755) == 0 && removed.PathNow().empty(), "PathNow: and another folder of its name is not it: " + removed.PathNow());
      rmdir(gone.c_str());
    }
    bool cut = false;
    std::vector<std::string> some = folder.NamesUpTo(4, &cut, &error);
    Check(some.size() == 4 && cut && error == 0, "NamesUpTo: four of ten names, and it says there were more");
    std::vector<std::string> all = folder.NamesUpTo(10, &cut, &error);
    Check(all.size() == 10 && !cut && all.front() == "f0", "NamesUpTo: exactly the number there are is not cut short, and the names are in byte order");
    Check(folder.NamesUpTo(0, &cut, &error).empty() && cut, "NamesUpTo: a limit of none reads none");
    {
      int reads = 0;
      const FaultHook hook = [&](const std::string& op, const std::string&) {
        if (op == "readdir") ++reads;
        return 0;
      };
      const ScopedFaults faults(&hook);
      folder.NamesUpTo(3, &cut, &error);
      Check(reads <= 6, "NamesUpTo: the folder is read no further than the limit needs: " + std::to_string(reads) + " reads");
    }
    // Children are opened without following a link.
    Check(mkdir((held + "/sub").c_str(), 0755) == 0 && symlink(other.c_str(), (held + "/away").c_str()) == 0, "held: a folder and a link were made");
    Folder sub = folder.OpenChild("sub", &opened, &error);
    Check(sub.ok() && opened == OpenResult::kOk, "OpenChild: a folder opens");
    Folder away = folder.OpenChild("away", &opened, &error);
    Check(!away.ok() && opened == OpenResult::kLink, "OpenChild: a link is a link, and is not followed");
    Check(!folder.OpenChild("f1", &opened, &error).ok() && opened == OpenResult::kNotFolder, "OpenChild: a file is not a folder");
    Check(!folder.OpenChild("nothing", &opened, &error).ok() && opened == OpenResult::kMissing, "OpenChild: nothing is missing");
    // MakeFolder and WriteNewFile refuse what is there, a link included, and never write through one.
    Check(folder.MakeFolder("sub", 0755) == EEXIST && folder.MakeFolder("away", 0755) == EEXIST && folder.MakeFolder("f1", 0755) == EEXIST, "MakeFolder: anything there is EEXIST");
    Check(folder.MakeFolder("fresh", 0755) == 0 && KindOf(held + "/fresh") == PathKind::kFolder, "MakeFolder: a new folder is made");
    // RemoveFolder takes away an empty folder and nothing else: not a folder with something in it, not a file, not a link.
    Check(folder.RemoveFolder("fresh") == 0 && KindOf(held + "/fresh") == PathKind::kAbsent, "RemoveFolder: an empty folder goes");
    Check(folder.RemoveFolder("f1") == ENOTDIR && KindOf(held + "/f1") == PathKind::kFile, "RemoveFolder: a file is not removed");
    Check(folder.RemoveFolder("away") == ENOTDIR && KindOf(held + "/away") == PathKind::kLink, "RemoveFolder: a link is not removed");
    Check(folder.RemoveFolder("nothing-here") == ENOENT, "RemoveFolder: nothing there is ENOENT");
    {
      const FaultHook fail = [&](const std::string& op, const std::string& path) { return op == "rmdir" && path == held + "/sub" ? EIO : 0; };
      const ScopedFaults faults(&fail);
      Check(folder.RemoveFolder("sub") == EIO && KindOf(held + "/sub") == PathKind::kFolder, "RemoveFolder: the fault hook sees rmdir");
    }
    // SetEntryMode sets the bits of a file or a folder, never of a link or of what it leads to; the umask does not apply.
    {
      Write(held + "/mode-file", "x");
      Check(mkdir((held + "/mode-folder").c_str(), 0700) == 0 && symlink("mode-file", (held + "/mode-link").c_str()) == 0, "SetEntryMode: the test's entries are made");
      const mode_t old_mask = umask(0077);
      Check(folder.SetEntryMode("mode-file", 0444) == 0 && folder.SetEntryMode("mode-folder", 0555) == 0, "SetEntryMode: a file and a folder");
      umask(old_mask);
      struct stat info;
      Check(stat((held + "/mode-file").c_str(), &info) == 0 && (info.st_mode & 07777) == 0444, "SetEntryMode: the file is 0444 whatever the umask was");
      Check(stat((held + "/mode-folder").c_str(), &info) == 0 && (info.st_mode & 07777) == 0555, "SetEntryMode: the folder is 0555");
      Check(folder.SetEntryMode("mode-link", 0777) == ELOOP && stat((held + "/mode-file").c_str(), &info) == 0 && (info.st_mode & 07777) == 0444, "SetEntryMode: a link is refused and what it leads to is not changed");
      Check(folder.SetEntryMode("nothing-here", 0444) == ENOENT, "SetEntryMode: nothing there is ENOENT");
      Ownership own;
      Check(folder.OwnershipOfEntry("mode-folder", &own) == PathKind::kFolder && own.mode == 0555, "SetEntryMode: OwnershipOfEntry says so");
      OpenResult opened_mode = OpenResult::kFailed;
      const Folder mode_folder = folder.OpenChild("mode-folder", &opened_mode);
      Check(mode_folder.ok() && mode_folder.SetOwnMode(0700) == 0 && stat((held + "/mode-folder").c_str(), &info) == 0 && (info.st_mode & 07777) == 0700, "SetOwnMode: the very folder that is open");
      const FaultHook fail = [&](const std::string& op, const std::string& path) { return op == "chmod" && path == held + "/mode-file" ? EIO : 0; };
      const ScopedFaults faults(&fail);
      Check(folder.SetEntryMode("mode-file", 0600) == EIO, "SetEntryMode: the fault hook sees chmod");
    }
    // RenameEntry renames inside the open folder, with no path looked up.
    {
      Write(held + "/from-a", "a");
      Write(held + "/from-b", "b");
      Check(folder.RenameEntry("from-a", "to-a") == 0 && KindOf(held + "/from-a") == PathKind::kAbsent && KindOf(held + "/to-a") == PathKind::kFile, "RenameEntry: a file");
      Check(folder.RenameEntry("from-b", "to-a") == 0, "RenameEntry: a file replaces a file");
      Check(folder.RenameEntry("nothing-here", "x") == ENOENT, "RenameEntry: nothing there is ENOENT");
      Check(mkdir((held + "/dir-a").c_str(), 0755) == 0 && mkdir((held + "/dir-b").c_str(), 0755) == 0 && folder.RenameEntry("dir-a", "dir-b") == 0 && KindOf(held + "/dir-a") == PathKind::kAbsent, "RenameEntry: a folder over an empty one");
      Write(held + "/dir-b/inside", "x");
      Check(mkdir((held + "/dir-c").c_str(), 0755) == 0 && folder.RenameEntry("dir-c", "dir-b") != 0 && KindOf(held + "/dir-c") == PathKind::kFolder, "RenameEntry: a folder is not put over one that has something in it");
      const FaultHook fail = [&](const std::string& op, const std::string& path) { return op == "rename" && path == held + "/to-a" ? EXDEV : 0; };
      const ScopedFaults faults(&fail);
      Check(folder.RenameEntry("to-a", "to-b") == EXDEV && KindOf(held + "/to-a") == PathKind::kFile, "RenameEntry: the fault hook sees rename");
    }
    // Flush: the names of the folder that is open.
    {
      Check(folder.Flush() == 0, "Flush: a folder");
      std::string seen;
      int answer = EIO;
      const FaultHook fail = [&](const std::string& op, const std::string& path) {
        if (op != "fsync") return 0;
        seen = path;
        return answer;
      };
      const ScopedFaults faults(&fail);
      Check(folder.Flush() == EIO && seen == held, "Flush: a failure is an errno, and the fault hook sees fsync with the folder's path");
      for (const int cannot : {EINVAL, EOPNOTSUPP, ENOTSUP}) {
        answer = cannot;
        Check(folder.Flush() == ENOTSUP, "Flush: a file system that cannot is told apart, and is no success");
      }
      const FaultHook blind = [](const std::string& op, const std::string&) { return op == "fstat" ? EIO : 0; };
      std::vector<Identity> chain;
      Check(folder.Lineage(&chain) && folder.Id() == chain.front(), "Id: the folder's own");
      const ScopedFaults none(&blind);
      Check(!folder.Id(), "Id: not known is none");
    }
    // StatOfEntry: what a fingerprint is made of.
    {
      Write(held + "/stat-file", "abcd");
      EntryStat stat_a, stat_b;
      int stat_error = -1;
      Check(folder.StatOfEntry("stat-file", &stat_a, &stat_error) == PathKind::kFile && stat_error == 0 && stat_a.size == 4 && stat_a.inode != 0 && stat_a.modified_ns > 0 && stat_a.changed_ns > 0, "StatOfEntry: a file's size, inode and times");
      Check(folder.StatOfEntry("mode-link", &stat_b) == PathKind::kLink, "StatOfEntry: a link is a link, not what it leads to");
      Check(folder.StatOfEntry("mode-folder", &stat_b) == PathKind::kFolder, "StatOfEntry: a folder");
      Check(folder.StatOfEntry("nothing-here", &stat_b, &stat_error) == PathKind::kAbsent && stat_error == 0, "StatOfEntry: nothing there is absent");
      // One nanosecond is seen: the same file, the same size, the same inode.
      struct timespec times[2] = {{0, UTIME_OMIT}, {0, 0}};
      times[1].tv_sec = static_cast<time_t>(stat_a.modified_ns / 1000000000ll) - 100;
      times[1].tv_nsec = 5;
      Check(utimensat(AT_FDCWD, (held + "/stat-file").c_str(), times, 0) == 0, "StatOfEntry: the test sets a modification time");
      Check(folder.StatOfEntry("stat-file", &stat_a) == PathKind::kFile, "StatOfEntry: read");
      times[1].tv_nsec = 6;
      Check(utimensat(AT_FDCWD, (held + "/stat-file").c_str(), times, 0) == 0 && folder.StatOfEntry("stat-file", &stat_b) == PathKind::kFile, "StatOfEntry: the test sets another");
      Check(stat_a.size == stat_b.size && stat_a.inode == stat_b.inode && (stat_a.modified_ns != stat_b.modified_ns || stat_a.modified_ns % 1000 == 0), "StatOfEntry: a nanosecond of modification time is told");
    }
    bool made = true;
    Check(folder.WriteNewFile("away", 0644, "x", &made) == EEXIST && !made, "WriteNewFile: a link at the name is refused");
    Check(folder.WriteNewFile("f1", 0644, "y", &made) == EEXIST && !made, "WriteNewFile: a file at the name is refused");
    Check(symlink((other + "/target").c_str(), (held + "/dangling").c_str()) == 0 && folder.WriteNewFile("dangling", 0644, "x", &made) == EEXIST && KindOf(other + "/target") == PathKind::kAbsent,
          "WriteNewFile: a link to nowhere is not made into a file behind it");
    Check(folder.WriteNewFile("new.txt", 0644, "hello", &made) == 0 && made, "WriteNewFile: a new file is written");
    std::string text;
    Check(ReadRegularFile(held + "/new.txt", 20, &text) == ReadOutcome::kOk && text == "hello", "WriteNewFile: with what was given");
    // The folder that was opened is the folder written to, whatever is at its path now.
    Check(rename(held.c_str(), moved.c_str()) == 0 && symlink(other.c_str(), held.c_str()) == 0, "held: the path now leads to another folder");
    Check(folder.WriteNewFile("after.txt", 0644, "z", &made) == 0 && KindOf(moved + "/after.txt") == PathKind::kFile && KindOf(other + "/after.txt") == PathKind::kAbsent,
          "WriteNewFile: the write went to the folder that was opened, not to the one the path leads to");
    Folder swapped_sub = folder.OpenChild("sub", &opened, &error);
    Check(swapped_sub.ok() && swapped_sub.WriteNewFile("deep.txt", 0644, "z", &made) == 0 && KindOf(moved + "/sub/deep.txt") == PathKind::kFile, "OpenChild: nor does a child follow the path");
    // ReadEntry: names, size, and a link is an error.
    Write(moved + "/two", "abcdef");
    Check(::link((moved + "/two").c_str(), (moved + "/two-b").c_str()) == 0, "held: a file with two names");
    unsigned long links = 0;
    unsigned long long size = 0;
    int reads = 0;
    const FaultHook count_reads = [&](const std::string& op, const std::string&) {
      if (op == "read") ++reads;
      return 0;
    };
    {
      const ScopedFaults faults(&count_reads);
      text = "stale";
      Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kNotRegular && text.empty() && links == 2 && size == 6,
            "ReadEntry: a file with two names is refused, and says it has two and how large it is");
      Check(reads == 0, "ReadEntry: and not a byte of it was read");
    }
    Check(folder.ReadEntry("two", 3, &text, &error, &links, &size) == ReadOutcome::kNotRegular && links == 2, "ReadEntry: a file with two names is refused before its size is");
    Check(unlink((moved + "/two-b").c_str()) == 0, "held: one name is removed");
    Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kOk && text == "abcdef" && links == 1 && size == 6, "ReadEntry: with one name it is read");
    Check(folder.ReadEntry("two", 3, &text, &error, &links, &size) == ReadOutcome::kTooLarge && text.empty() && links == 1 && size == 6, "ReadEntry: a file that is too large still says how large");
    // A file that grows after its size was taken is too large, with what it was and no bytes.
    {
      const FaultHook grow = [&](const std::string& op, const std::string& path) {
        if (op == "read" && path == held + "/two") {
          Write(moved + "/two", std::string(300, 'x'));
        }
        return 0;
      };
      const ScopedFaults faults(&grow);
      text = "stale";
      links = 0;
      size = 0;
      Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kTooLarge && text.empty() && size == 6,
            "ReadEntry: a file that grew past the limit while it was read is too large, with the size it had and no bytes");
    }
    // A read that does not end as it began is no read: fewer bytes than fstat said (a short read, an early end), more, or the same count with another modification time.
    {
      Write(moved + "/two", "abcdef");
      const auto changes = [&](const std::string& what, const std::function<void()>& change) {
        Write(moved + "/two", "abcdef");
        const struct timespec old_time[2] = {{1000, 0}, {1000, 0}};
        Check(utimensat(AT_FDCWD, (moved + "/two").c_str(), old_time, 0) == 0, what + ": the file has an old modification time");
        bool done = false;
        const FaultHook hook = [&](const std::string& op, const std::string& path) {
          if (!done && op == "read" && path == held + "/two") {
            done = true;
            change();
          }
          return 0;
        };
        const ScopedFaults faults(&hook);
        text = "stale";
        error = 0;
        Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kFailed && error == kChangedWhileRead && text.empty() && done,
              what + ": the file changed while it was read, and nothing is given");
        Check(ErrnoText(kChangedWhileRead).find("changed while it was read") != std::string::npos, what + ": and the words say so");
      };
      changes("a short read (truncated)", [&] { Check(truncate((moved + "/two").c_str(), 2) == 0, "truncated"); });
      changes("an early end (emptied)", [&] { Check(truncate((moved + "/two").c_str(), 0) == 0, "emptied"); });
      // Only the size tells these from an unchanged file: the modification time is put back.
      changes("a short read that leaves the modification time alone", [&] {
        Check(truncate((moved + "/two").c_str(), 2) == 0, "truncated");
        const struct timespec old_again[2] = {{1000, 0}, {1000, 0}};
        Check(utimensat(AT_FDCWD, (moved + "/two").c_str(), old_again, 0) == 0, "and the time put back");
      });
      changes("more bytes than fstat said", [&] { Write(moved + "/two", "abcdefghi"); });
      changes("the same size and another modification time", [&] { Write(moved + "/two", "ghijkl"); });
      Write(moved + "/two", "abcdef");
      Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kOk && text == "abcdef" && error == 0, "ReadEntry: unchanged, it is read");
      // A failed second fstat is a failure.
      int fstats = 0;
      const FaultHook second = [&](const std::string& op, const std::string& path) {
        if (op == "fstat" && path == held + "/two" && ++fstats == 2) return EIO;
        return 0;
      };
      const ScopedFaults faults(&second);
      Check(folder.ReadEntry("two", 100, &text, &error, &links, &size) == ReadOutcome::kFailed && error == EIO && text.empty(), "ReadEntry: a second fstat that fails is a failure");
    }
    Check(folder.ReadEntry("f1", 100, &text, &error, &links, &size) == ReadOutcome::kOk && links == 1, "ReadEntry: one name");
    Check(folder.ReadEntry("away", 100, &text, &error, &links, &size) == ReadOutcome::kFailed && error != 0 && links == 0, "ReadEntry: a link is an error and never read through");
    Check(folder.ReadEntry("sub", 100, &text, &error, &links, &size) == ReadOutcome::kNotRegular && links == 0, "ReadEntry: a folder is not a regular file");
    Check(folder.ReadEntry("nothing", 100, &text, &error, &links, &size) == ReadOutcome::kAbsent, "ReadEntry: nothing is absent");
    unlink(held.c_str());
  }

  // Adding to the end of a file of ours, and cutting off what an earlier call left.
  {
    const std::string dir = root + "/append";
    Check(mkdir(dir.c_str(), 0755) == 0, "append: a folder was made");
    OpenResult opened = OpenResult::kFailed;
    const Folder folder = Folder::Open(dir, &opened);
    const auto bytes_of = [&](const std::string& name) {
      std::string read;
      return ReadRegularFile(dir + "/" + name, 1 << 20, &read) == ReadOutcome::kOk ? read : std::string("?");
    };
    bool started = false;
    Write(dir + "/log", "one\n");
    Check(folder.AppendToEntry("log", 4, "two\n", nullptr, nullptr, &started) == 0 && started && bytes_of("log") == "one\ntwo\n", "append: at the end");
    Write(dir + "/log", "one\ntw");
    Check(folder.AppendToEntry("log", 4, std::string(100000, 'x'), nullptr, nullptr, &started) == 0 && bytes_of("log") == "one\n" + std::string(100000, 'x'), "append: what is after the place goes, and all is written");
    Write(dir + "/log", "one\nlonger than what comes");
    Check(folder.AppendToEntry("log", 4, "", nullptr, nullptr, &started) == 0 && started && bytes_of("log") == "one\n", "append: nothing, and the rest is cut");
    Check(folder.AppendToEntry("log", 5, "x", nullptr, nullptr, &started) == EINVAL && !started && bytes_of("log") == "one\n", "append: a file that is shorter is left alone");
    Check(folder.AppendToEntry("none", 0, "x", nullptr, nullptr, &started) == ENOENT && !started && KindOf(dir + "/none") == PathKind::kAbsent, "append: a file that is not there is not made");
    Check(symlink("log", (dir + "/through").c_str()) == 0 && folder.AppendToEntry("through", 4, "x", nullptr, nullptr, &started) == ELOOP && !started, "append: a link is not followed");
    Check(::link((dir + "/log").c_str(), (dir + "/second").c_str()) == 0 && folder.AppendToEntry("log", 4, "x", nullptr, nullptr, &started) == EINVAL && !started && bytes_of("log") == "one\n", "append: a file with a second name is refused");
    unlink((dir + "/second").c_str());
    Write(dir + "/log", "one\n");
    EntryStat seen, after;
    Check(folder.StatOfEntry("log", &seen) == PathKind::kFile && folder.AppendToEntry("log", 4, "two\n", &seen, &after) == 0 && after.size == 8 && after.inode == seen.inode, "append: to the file that was looked at");
    Check(folder.AppendToEntry("log", 8, "x", &seen, nullptr, &started) == ESTALE && !started && bytes_of("log") == "one\ntwo\n", "append: not to one that changed since");
    Check(folder.AppendToEntry("log", 8, "three\n", &after) == 0, "append: what it says of the file is right for the next time");
    Write(dir + "/other", bytes_of("log"));
    folder.StatOfEntry("log", &seen);
    Check(rename((dir + "/other").c_str(), (dir + "/log").c_str()) == 0 && folder.AppendToEntry("log", 14, "x", &seen, nullptr, &started) == ESTALE && !started, "append: nor to another file with the same bytes");
    for (const auto& [op, begins] : std::vector<std::pair<std::string, bool>>{{"open", false}, {"fstat", false}, {"truncate", false}, {"write", true}, {"fsync", true}}) {
      Write(dir + "/log", "one\ntorn");
      const FaultHook hook = [&, op = op](const std::string& call, const std::string&) { return call == op ? EIO : 0; };
      int failed = 0;
      {
        const ScopedFaults faults(&hook);
        failed = folder.AppendToEntry("log", 4, "two\n", nullptr, nullptr, &started);
      }
      Check(failed == EIO && started == begins, "append: a failure is its errno, and it says whether the file changed: " + op);
      Check(bytes_of("log") == (op == "write" ? "one\n" : op == "fsync" ? "one\ntwo\n" : "one\ntorn"), "append: and the file is as far as it came: " + op);
    }
  }

  // The lock of a folder: one at a time, and gone with the object that has it.
  {
    const std::string dir = root + "/locked";
    Check(mkdir(dir.c_str(), 0755) == 0, "lock: a folder");
    OpenResult result = OpenResult::kFailed;
    const Folder other = Folder::Open(dir, &result);
    {
      const Folder first = Folder::Open(dir, &result);
      Check(first.TryLock() == 0 && first.TryLock() == 0, "lock: taken, and again by who has it");
      Check(other.TryLock() == EWOULDBLOCK, "lock: not by a second one");
    }
    Check(other.TryLock() == 0, "lock: free when the first is gone");
    Check(other.Names(&error).empty() && error == 0, "lock: nothing is written");
    const FaultHook hook = [](const std::string& call, const std::string&) { return call == "flock" ? ENOTSUP : 0; };
    const ScopedFaults faults(&hook);
    Check(other.TryLock() == ENOTSUP, "lock: a failure is its errno");
  }

  const std::string command = "rm -rf '" + root + "'";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "the test folder %s was not removed\n", root.c_str());
  // The last line is the one tools/chromium-sync-core-smoke.py reads, as the other suites' are.
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
