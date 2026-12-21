// Copyright 2026 Crescent Authors. MIT License.
// What the file layer gained when the browser's sync files began to share it (the rest of it is tested through the command-line tool, ctest `crescent_cli`): the read of a file
// that is ours (a link at the end is an error, a file with two names is not a regular file, absent is only ENOENT or ENOTDIR), the number of names a look at a file reports,
// and the fault hook on both. Run from a temporary folder of its own.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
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

  const std::string command = "rm -rf '" + root + "'";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "the test folder %s was not removed\n", root.c_str());
  // The last line is the one tools/chromium-sync-core-smoke.py reads, as the other suites' are.
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
