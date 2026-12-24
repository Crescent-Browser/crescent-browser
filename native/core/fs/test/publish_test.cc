// Copyright 2026 Crescent Authors. MIT License.
// publish.h: the way a file that another program may touch is written. Run from a temporary folder of its own.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/xattr.h>
#endif

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/fs/fs.h"
#include "native/core/fs/publish.h"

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
std::string Read(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream all;
  all << in.rdbuf();
  return all.str();
}
bool Exists(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}
unsigned ModeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? static_cast<unsigned>(info.st_mode & 07777) : 0;
}
unsigned long long InodeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? static_cast<unsigned long long>(info.st_ino) : 0;
}
unsigned long LinksOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? static_cast<unsigned long>(info.st_nlink) : 0;
}
// The names in a folder.
std::vector<std::string> Names(const std::string& path) {
  OpenResult result;
  Folder folder = Folder::Open(path, &result);
  int error = 0;
  return folder.ok() ? folder.Names(&error) : std::vector<std::string>();
}

PublishRequest Replace(const std::string& name, const std::string& text, const std::string& expected) {
  PublishRequest request;
  request.name = name;
  request.text = text;
  request.expects = [expected](const std::string& bytes) { return bytes == expected; };
  return request;
}
PublishRequest Create(const std::string& name, const std::string& text) {
  PublishRequest request;
  request.name = name;
  request.text = text;
  request.expect_absent = true;
  return request;
}

Folder OpenOrDie(const std::string& path) {
  OpenResult result;
  Folder folder = Folder::Open(path, &result);
  if (!folder.ok()) {
    std::fprintf(stderr, "cannot open %s\n", path.c_str());
    std::exit(2);
  }
  return folder;
}

void TestWrites(const std::string& root) {
  const std::string dir = root + "/writes";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);

  PublishResult result = PublishFile(folder, Create("new.css", "one\n"));
  Check(result.verdict == PublishVerdict::kWritten, "a file that was not there is written");
  Check(Read(dir + "/new.css") == "one\n" && ModeOf(dir + "/new.css") == 0644, "with its bytes and the new mode (0644, whatever the umask)");
  Check(Names(dir) == std::vector<std::string>{"new.css"}, "and no temporary file is left");

  PublishRequest private_file = Create("private.css", "x\n");
  private_file.new_mode = 0600;
  Check(PublishFile(folder, private_file).verdict == PublishVerdict::kWritten && ModeOf(dir + "/private.css") == 0600, "a new file gets the mode asked for");

  chmod((dir + "/new.css").c_str(), 0640);
  result = PublishFile(folder, Replace("new.css", "two\n", "one\n"));
  Check(result.verdict == PublishVerdict::kWritten && Read(dir + "/new.css") == "two\n", "an old file that is as judged is replaced");
  Check(ModeOf(dir + "/new.css") == 0640, "and keeps its ordinary mode (0640 stays 0640)");
  Check(Names(dir).size() == 2, "no temporary file after a replace");
  PublishRequest strict = Replace("new.css", "three\n", "two\n");
  strict.keep_mode = false;
  strict.new_mode = 0600;
  Check(PublishFile(folder, strict).verdict == PublishVerdict::kWritten && ModeOf(dir + "/new.css") == 0600, "keep_mode = false gives the new mode");

  // What is there is not what was judged.
  result = PublishFile(folder, Replace("new.css", "x\n", "not these bytes\n"));
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/new.css") == "three\n", "bytes that are not the judged ones: changed, and nothing is written");
  result = PublishFile(folder, Create("new.css", "x\n"));
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/new.css") == "three\n", "a file where none was judged to be: changed");
  result = PublishFile(folder, Replace("gone.css", "x\n", "y\n"));
  Check(result.verdict == PublishVerdict::kChanged && !Exists(dir + "/gone.css"), "a file that went: changed, and not made");
  Check(Names(dir).size() == 2, "no temporary file after these");

  Write(dir + "/big.css", std::string(100, 'x'));
  PublishRequest big = Replace("big.css", "y\n", std::string(100, 'x'));
  big.max_old_bytes = 50;
  Check(PublishFile(folder, big).verdict == PublishVerdict::kChanged && Read(dir + "/big.css") == std::string(100, 'x'), "an old file over the limit is not what was judged");
}

void TestRaces(const std::string& root) {
  const std::string dir = root + "/races";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);

  // A file appears between the write of the temporary file and the rename.
  PublishRequest create = Create("t.css", "ours\n");
  create.before_rename = [&](const std::string&) {
    Write(dir + "/t.css", "theirs\n");
    return true;
  };
  PublishResult result = PublishFile(folder, create);
  Check(result.verdict == PublishVerdict::kChanged, "a file that appeared meanwhile: changed");
  Check(Read(dir + "/t.css") == "theirs\n", "and it is kept (never clobbered)");
  Check(Names(dir) == std::vector<std::string>{"t.css"}, "with no temporary file left");

  // The file changes in the same moment.
  Write(dir + "/e.css", "old\n");
  PublishRequest edit = Replace("e.css", "ours\n", "old\n");
  edit.before_rename = [&](const std::string&) {
    Write(dir + "/e.css", "edited meanwhile\n");
    return true;
  };
  result = PublishFile(folder, edit);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/e.css") == "edited meanwhile\n", "a file edited between the write and the rename: changed, the edit stays");
  Check(Names(dir).size() == 2, "no temporary file");

  // The file is swapped for a link, a folder, a pipe.
  Write(dir + "/s.css", "old\n");
  PublishRequest swap = Replace("s.css", "ours\n", "old\n");
  swap.before_rename = [&](const std::string&) {
    unlink((dir + "/s.css").c_str());
    return symlink("e.css", (dir + "/s.css").c_str()) == 0;
  };
  result = PublishFile(folder, swap);
  Check(result.verdict == PublishVerdict::kRefused && result.why == PublishWhy::kNotRegular, "a file swapped for a link at the last look: refused");
  Check(Read(dir + "/e.css") == "edited meanwhile\n", "and what the link leads to is untouched");
  unlink((dir + "/s.css").c_str());

  Write(dir + "/h.css", "old\n");
  PublishRequest hard = Replace("h.css", "ours\n", "old\n");
  hard.before_rename = [&](const std::string&) { return ::link((dir + "/h.css").c_str(), (dir + "/other-name").c_str()) == 0; };
  result = PublishFile(folder, hard);
  Check(result.verdict == PublishVerdict::kRefused && result.why == PublishWhy::kNotRegular && Read(dir + "/h.css") == "old\n", "a second name that appeared at the last look: refused");

  // A failure at the hook: the old file stays, nothing is left.
  Write(dir + "/f.css", "old\n");
  PublishRequest stop = Replace("f.css", "ours\n", "old\n");
  stop.before_rename = [](const std::string&) { return false; };
  result = PublishFile(folder, stop);
  Check(result.verdict == PublishVerdict::kFailed && Read(dir + "/f.css") == "old\n", "a failure before the rename leaves the old file");
  std::vector<std::string> names = Names(dir);
  bool temp_left = false;
  for (const std::string& name : names) temp_left = temp_left || name.rfind(".crescent-tmp-", 0) == 0;
  Check(!temp_left, "and no temporary file");
}

void TestRefusals(const std::string& root) {
  const std::string dir = root + "/refusals";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/real", "real\n");
  symlink("real", (dir + "/link").c_str());
  symlink("nowhere", (dir + "/dangling").c_str());
  mkdir((dir + "/folder").c_str(), 0755);
  mkfifo((dir + "/fifo").c_str(), 0644);
  Write(dir + "/hard", "h\n");
  ::link((dir + "/hard").c_str(), (dir + "/hard2").c_str());
  Write(dir + "/setuid", "s\n");
  chmod((dir + "/setuid").c_str(), 04644);
  Write(dir + "/setgid", "s\n");
  chmod((dir + "/setgid").c_str(), 02644);
  Write(dir + "/sticky", "s\n");
  chmod((dir + "/sticky").c_str(), 01644);

  struct Case {
    const char* name;
    PublishWhy why;
  };
  const Case cases[] = {{"link", PublishWhy::kNotRegular}, {"dangling", PublishWhy::kNotRegular}, {"folder", PublishWhy::kNotRegular}, {"fifo", PublishWhy::kNotRegular},
                        {"hard", PublishWhy::kNotRegular}, {"setuid", PublishWhy::kSpecialBits}, {"setgid", PublishWhy::kSpecialBits}, {"sticky", PublishWhy::kSpecialBits}};
  for (const Case& item : cases) {
    if (item.why == PublishWhy::kSpecialBits && (ModeOf(dir + "/" + item.name) & 07000) == 0) {
      std::fprintf(stderr, "note: this file system or this user cannot set the bit of %s, which is not tested\n", item.name);
      continue;
    }
    PublishRequest request;
    request.name = item.name;
    request.text = "new\n";
    request.expects = [](const std::string&) { return true; };  // even a caller that accepts anything cannot make these writable
    const PublishResult result = PublishFile(folder, request);
    Check(result.verdict == PublishVerdict::kRefused && result.why == item.why, std::string("refused: ") + item.name);
  }
  Check(Read(dir + "/real") == "real\n" && Read(dir + "/hard") == "h\n" && Read(dir + "/hard2") == "h\n", "the file a link leads to and the hard-linked file are untouched");
  Check(ModeOf(dir + "/setuid") == 04644, "a setuid file keeps its bits");
  Check(Names(dir).size() == 10, "nothing was made in the folder");

  // A file of another user: /etc/hosts, where this user is not root.
  if (geteuid() != 0) {
    OpenResult result;
    Folder etc = Folder::Open("/etc", &result, nullptr, /*follow_link=*/true);
    const Existing hosts = etc.ok() ? LookAtEntry(etc, "hosts", 1024 * 1024) : Existing();
    if (hosts.present && hosts.why != PublishWhy::kNotRegular) Check(hosts.why == PublishWhy::kOtherOwner, "a file of another user is refused");
  }
}

void TestBackup(const std::string& root) {
  const std::string dir = root + "/backup";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/t.css", "mine\n");
  chmod((dir + "/t.css").c_str(), 0640);
  const unsigned long long old_inode = InodeOf(dir + "/t.css");

  PublishRequest request = Replace("t.css", "ours\n", "mine\n");
  request.back_up = true;
  request.backup_name = "t.css.crescent-bak";
  PublishResult result = PublishFile(folder, request);
  Check(result.verdict == PublishVerdict::kWritten && result.backed_up, "Replace with a backup writes and says it kept the old file");
  Check(Read(dir + "/t.css.crescent-bak") == "mine\n" && ModeOf(dir + "/t.css.crescent-bak") == 0640, "the backup holds the old bytes with the old mode");
  Check(InodeOf(dir + "/t.css.crescent-bak") == old_inode, "it is the old file itself, renamed, so its owner, ACL and attributes are the old ones");
  Check(LinksOf(dir + "/t.css.crescent-bak") == 1 && LinksOf(dir + "/t.css") == 1, "and it is not a hard link: each file has one name");
  Check(Read(dir + "/t.css") == "ours\n" && ModeOf(dir + "/t.css") == 0640, "the target has the new bytes and the old mode");
  Check(Names(dir).size() == 2, "no temporary file");

  // A second Replace: the backup is not overwritten, and nothing is written for it.
  request.expects = [](const std::string& bytes) { return bytes == "ours\n"; };
  request.text = "again\n";
  const unsigned long long ours_inode = InodeOf(dir + "/t.css");
  result = PublishFile(folder, request);
  Check(result.verdict == PublishVerdict::kBackupExists, "an existing backup is never overwritten: BACKUP_EXISTS");
  Check(Read(dir + "/t.css") == "ours\n" && Read(dir + "/t.css.crescent-bak") == "mine\n" && InodeOf(dir + "/t.css") == ours_inode, "and nothing was changed");
  Check(Names(dir).size() == 2, "no temporary file");

  // A backup that is a link, or a folder, or anything: taken.
  Write(dir + "/u.css", "u\n");
  symlink("nowhere", (dir + "/u.css.crescent-bak").c_str());
  PublishRequest other = Replace("u.css", "new\n", "u\n");
  other.back_up = true;
  other.backup_name = "u.css.crescent-bak";
  Check(PublishFile(folder, other).verdict == PublishVerdict::kBackupExists && Read(dir + "/u.css") == "u\n", "a link where the backup goes is a backup that exists");

  // A backup name that is taken after the first look: everything is put back.
  Write(dir + "/w.css", "w\n");
  const unsigned long long w_inode = InodeOf(dir + "/w.css");
  PublishRequest late = Replace("w.css", "new\n", "w\n");
  late.back_up = true;
  late.backup_name = "w.css.crescent-bak";
  late.before_publish = [&](const std::string&) {
    Write(dir + "/w.css.crescent-bak", "theirs\n");
    return true;
  };
  result = PublishFile(folder, late);
  Check(result.verdict == PublishVerdict::kBackupExists && Read(dir + "/w.css") == "w\n" && InodeOf(dir + "/w.css") == w_inode, "a backup that appeared at the last moment: refused, the old file is back where it was");
  Check(Read(dir + "/w.css.crescent-bak") == "theirs\n", "and the file that appeared is kept");
  Check(Names(dir).size() == 6, "with no temporary file");
}

// The last moment: a change after the last look and before the exchange keeps the person's file as it was.
void TestExchange(const std::string& root) {
  const std::string dir = root + "/exchange";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);

  Write(dir + "/e.css", "old\n");
  const unsigned long long inode = InodeOf(dir + "/e.css");
  PublishRequest edit = Replace("e.css", "ours\n", "old\n");
  edit.before_publish = [&](const std::string&) {
    Write(dir + "/e.css", "edited just now\n");
    return true;
  };
  PublishResult result = PublishFile(folder, edit);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/e.css") == "edited just now\n" && InodeOf(dir + "/e.css") == inode, "an edit after the last look: changed, the person's bytes and file are back");
  Check(Names(dir) == std::vector<std::string>{"e.css"}, "with no temporary file");

  Write(dir + "/m.css", "old\n");
  chmod((dir + "/m.css").c_str(), 0644);
  PublishRequest mode = Replace("m.css", "ours\n", "old\n");
  mode.before_publish = [&](const std::string&) { return chmod((dir + "/m.css").c_str(), 0600) == 0; };
  result = PublishFile(folder, mode);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/m.css") == "old\n" && ModeOf(dir + "/m.css") == 0600, "a chmod 0644 to 0600 after the last look: changed, and the person's mode is kept");

  Write(dir + "/l.css", "old\n");
  PublishRequest swap = Replace("l.css", "ours\n", "old\n");
  swap.before_publish = [&](const std::string&) {
    unlink((dir + "/l.css").c_str());
    return symlink("e.css", (dir + "/l.css").c_str()) == 0;
  };
  result = PublishFile(folder, swap);
  struct stat info;
  Check(result.verdict == PublishVerdict::kChanged && lstat((dir + "/l.css").c_str(), &info) == 0 && S_ISLNK(info.st_mode), "a swap for a link after the last look: changed, the link is back");
  Check(Read(dir + "/e.css") == "edited just now\n", "and what it leads to is untouched");

  Write(dir + "/r.css", "old\n");
  const unsigned long long r_inode = InodeOf(dir + "/r.css");
  PublishRequest editor = Replace("r.css", "ours\n", "old\n");
  editor.before_publish = [&](const std::string&) {
    Write(dir + "/r.tmp", "old\n");  // an editor that saves by renaming a new file over it, with the same bytes
    return rename((dir + "/r.tmp").c_str(), (dir + "/r.css").c_str()) == 0;
  };
  result = PublishFile(folder, editor);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/r.css") == "old\n" && InodeOf(dir + "/r.css") != r_inode, "a file renamed over it after the last look is not the one judged: put back");
  Check(Names(dir).size() == 4, "with no temporary file in the folder");

  // A hard link made after the last look: the displaced file has a second name.
  Write(dir + "/h.css", "old\n");
  PublishRequest hard = Replace("h.css", "ours\n", "old\n");
  hard.before_publish = [&](const std::string&) { return ::link((dir + "/h.css").c_str(), (dir + "/h-other").c_str()) == 0; };
  result = PublishFile(folder, hard);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/h.css") == "old\n" && Read(dir + "/h-other") == "old\n", "a second name made after the last look: put back");

  // The permission bits changed between the first look and the second one.
  Write(dir + "/p.css", "old\n");
  chmod((dir + "/p.css").c_str(), 0644);
  PublishRequest bits = Replace("p.css", "ours\n", "old\n");
  bits.before_rename = [&](const std::string&) { return chmod((dir + "/p.css").c_str(), 0600) == 0; };
  result = PublishFile(folder, bits);
  Check(result.verdict == PublishVerdict::kChanged && ModeOf(dir + "/p.css") == 0600 && Read(dir + "/p.css") == "old\n", "a chmod before the second look is a change too");

  // A file that was not there: a hook that creates it just before the publish.
  PublishRequest fresh = Create("n.css", "ours\n");
  fresh.before_publish = [&](const std::string&) {
    Write(dir + "/n.css", "theirs\n");
    return true;
  };
  result = PublishFile(folder, fresh);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/n.css") == "theirs\n", "a file that appears just before the publish of a new one is kept");

  // Crescent's own file: a plain rename, no exchange.
  Write(dir + "/o.css", "old\n");
  PublishRequest own = Replace("o.css", "ours\n", "old\n");
  own.exchange = false;
  result = PublishFile(folder, own);
  Check(result.verdict == PublishVerdict::kWritten && Read(dir + "/o.css") == "ours\n", "a file of Crescent's own is replaced by a rename");

  if (!FaultsAvailable()) return;
  // Where the file system cannot exchange: refused, and nothing is tried instead.
  Write(dir + "/x.css", "old\n");
  const unsigned long long x_inode = InodeOf(dir + "/x.css");
  FaultHook none = [](const std::string& op, const std::string&) { return op == "exchange" ? ENOTSUP : 0; };
  {
    ScopedFaults faults(&none);
    result = PublishFile(folder, Replace("x.css", "ours\n", "old\n"));
  }
  Check(result.verdict == PublishVerdict::kNoExchange && Read(dir + "/x.css") == "old\n" && InodeOf(dir + "/x.css") == x_inode, "a file system that cannot exchange: refused, the old file untouched");
  Check(Names(dir).size() == 10, "with no temporary file");

  // Putting the file back fails: the person's file is kept under the temporary name, and the call says so.
  Write(dir + "/y.css", "old\n");
  int swaps = 0;
  FaultHook second = [&swaps](const std::string& op, const std::string&) { return op == "exchange" && ++swaps == 2 ? EIO : 0; };
  PublishRequest stuck = Replace("y.css", "ours\n", "old\n");
  stuck.before_publish = [&](const std::string&) {
    Write(dir + "/y.css", "edited\n");
    return true;
  };
  {
    ScopedFaults faults(&second);
    result = PublishFile(folder, stuck);
  }
  Check(result.verdict == PublishVerdict::kFailed && result.cleanup_failed && !result.leftover.empty() && Read(dir + "/" + result.leftover) == "edited\n", "if the file cannot be put back it stays under the temporary name, and the result names it");

  // One save right before the exchange and another right before it is taken back: neither is lost, whichever way the second is made.
  for (const char* way : {"written over", "renamed over", "a longer text", "a link"}) {
    const std::string name = std::string("two ") + way;
    Write(dir + "/z.css", "old\n");
    int exchanges = 0;
    FaultHook saves = [&](const std::string& op, const std::string&) {
      if (op != "exchange") return 0;
      ++exchanges;
      if (exchanges == 1) Write(dir + "/z.css", "first\n");
      if (exchanges != 2) return 0;
      if (way == std::string("written over")) Write(dir + "/z.css", "later\n");
      if (way == std::string("a longer text")) Write(dir + "/z.css", std::string(500, 'x'));
      if (way == std::string("renamed over") || way == std::string("a link")) {
        if (way == std::string("a link")) {
          symlink("elsewhere", (dir + "/z.new").c_str());
        } else {
          Write(dir + "/z.new", "ours\n");  // even the bytes the new file has: it is another file
        }
        rename((dir + "/z.new").c_str(), (dir + "/z.css").c_str());
      }
      return 0;
    };
    {
      ScopedFaults faults(&saves);
      result = PublishFile(folder, Replace("z.css", "ours\n", "old\n"));
    }
    const std::string kept = dir + "/" + result.leftover;
    struct stat other;
    Check(result.verdict == PublishVerdict::kChanged && result.cleanup_failed && !result.leftover.empty() && !result.detail.empty(), name + ": changed, and the other one is named");
    if (way == std::string("a link")) {
      Check(Read(dir + "/z.css") == "first\n" && lstat(kept.c_str(), &other) == 0 && S_ISLNK(other.st_mode), name + ": both are there");
    } else {
      const std::string later = way == std::string("written over") ? "later\n" : way == std::string("renamed over") ? "ours\n" : std::string(500, 'x');
      Check(Read(dir + "/z.css") == later && Read(kept) == "first\n", name + ": the later one has the name, the first is kept");
    }
    unlink(kept.c_str());
  }
  // A look at the new file that fails when it comes back removes nothing.
  Write(dir + "/z.css", "old\n");
  int swapped = 0;
  FaultHook blind = [&](const std::string& op, const std::string& path) {
    if (op == "exchange" && ++swapped == 1) Write(dir + "/z.css", "first\n");
    return op == "lstat" && swapped == 2 && path.find(".crescent-tmp-") != std::string::npos ? EIO : 0;
  };
  {
    ScopedFaults faults(&blind);
    result = PublishFile(folder, Replace("z.css", "ours\n", "old\n"));
  }
  Check(result.verdict == PublishVerdict::kChanged && result.cleanup_failed && Read(dir + "/z.css") == "first\n" && Read(dir + "/" + result.leftover) == "ours\n" && swapped == 2, "a file that cannot be looked at is not removed, and nothing is swapped again");
}

// A file system without a rename that does not replace: a link, and then the first name goes.
void TestByLink(const std::string& root) {
  if (!FaultsAvailable()) return;
  const std::string dir = root + "/by-link";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  int stuck = 0;
  FaultHook hook = [&](const std::string& op, const std::string&) { return op == "rename" ? ENOTSUP : op == "unlink" && stuck > 0 ? EIO : 0; };
  ScopedFaults faults(&hook);
  PublishResult result = PublishFile(folder, Create("a", "new\n"));
  Check(result.verdict == PublishVerdict::kWritten && !result.second_name && LinksOf(dir + "/a") == 1 && Names(dir) == std::vector<std::string>{"a"}, "by a link: one name in the end");
  Check(PublishFile(folder, Create("a", "x\n")).verdict == PublishVerdict::kChanged && Read(dir + "/a") == "new\n", "and never over a file");
  stuck = 1;
  result = PublishFile(folder, Create("b", "new\n"));
  Check(result.verdict == PublishVerdict::kWritten && result.second_name && result.cleanup_failed && InodeOf(dir + "/" + result.leftover) == InodeOf(dir + "/b") && Read(dir + "/b") == "new\n",
        "the first name cannot be removed: the file is there, and its other name is told");
  Write(dir + "/c", "old\n");
  PublishRequest kept = Replace("c", "new\n", "old\n");
  kept.back_up = true;
  kept.backup_name = "c.bak";
  result = PublishFile(folder, kept);
  Check(result.verdict == PublishVerdict::kWritten && result.backed_up && result.cleanup_failed && !result.second_name && Read(dir + "/c") == "new\n" && Read(dir + "/c.bak") == "old\n", "the same for a backup");
  Write(dir + "/d", "d\n");
  bool both = false;
  Check(folder.RenameEntryNoReplace("d", "e") == EIO && folder.RenameEntryNoReplace("d", "f", &both) == 0 && both, "RenameEntryNoReplace says so");

  // The second name goes later, and nothing else does.
  const std::string beside = result.leftover;
  Check(!DropSecondName(folder, "c.bak", beside) && Read(dir + "/" + beside) == "old\n", "while it cannot be removed it is still there");
  stuck = 0;
  Check(DropSecondName(folder, "c", beside) && DropSecondName(folder, "gone", beside) && Read(dir + "/" + beside) == "old\n", "another file's name is left alone");
  Check(DropSecondName(folder, "d", "f") && LinksOf(dir + "/d") == 3, "and a name that PublishFile does not give");
  Check(IsPublishTempName(".crescent-tmp-0123456789abcdef") && !IsPublishTempName(".crescent-tmp-0123456789abcde") && !IsPublishTempName(".crescent-tmp-0123456789abcdeF") &&
            !IsPublishTempName("crescent-tmp-0123456789abcdef0") && !IsPublishTempName(""),
        "a name is one that PublishFile gives, or not");
  Check(DropSecondName(folder, "c.bak", beside) && LinksOf(dir + "/c.bak") == 1 && Read(dir + "/c.bak") == "old\n" && DropSecondName(folder, "c.bak", beside), "its own second name goes, once");

  PublishRequest strict = Create("s", "new\n");
  strict.may_link = false;
  const size_t before = Names(dir).size();
  result = PublishFile(folder, strict);
  Check(result.verdict == PublishVerdict::kNoExchange && result.error == ENOTSUP && Names(dir).size() == before, "without a link nothing is written there");
}

// The file that was there is the caller's, and so is the new one after it had the name.
void TestKeepDisplaced(const std::string& root) {
  const std::string dir = root + "/keep";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/k", "old\n");
  const unsigned long long inode = InodeOf(dir + "/k");
  PublishRequest request = Replace("k", "new\n", "old\n");
  request.keep_displaced = true;
  PublishResult result = PublishFile(folder, request);
  Check(result.verdict == PublishVerdict::kWritten && result.displaced && !result.cleanup_failed && InodeOf(dir + "/" + result.leftover) == inode && Read(dir + "/k") == "new\n", "the old file is left, the very one");
  Write(dir + "/m", "old\n");
  request.name = "m";
  request.before_publish = [&](const std::string&) {
    Write(dir + "/m", "saved\n");
    return true;
  };
  result = PublishFile(folder, request);
  Check(result.verdict == PublishVerdict::kChanged && result.displaced && Read(dir + "/m") == "saved\n" && Read(dir + "/" + result.leftover) == "new\n", "put back, and the new file is left too");
  request.before_publish = [](const std::string&) { return false; };
  const size_t before = Names(dir).size();
  request.expects = [](const std::string&) { return true; };
  result = PublishFile(folder, request);
  Check(result.verdict == PublishVerdict::kFailed && !result.displaced && Names(dir).size() == before, "what never had the name is removed");
}

void TestReadOnly(const std::string& root) {
  const std::string dir = root + "/read-only";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/t", "old\n");
  PublishRequest request = Replace("t", "new\n", "old\n");
  request.refuse_read_only = true;
  request.before_rename = [&](const std::string&) { return chmod((dir + "/t").c_str(), 0400) == 0; };
  for (int time = 0; time < 2; ++time) {  // between the two looks, and before the first
    const PublishResult result = PublishFile(folder, request);
    Check(result.verdict == PublishVerdict::kRefused && result.why == PublishWhy::kReadOnly && Read(dir + "/t") == "old\n" && ModeOf(dir + "/t") == 0400 && Names(dir).size() == 1, "a file its owner may not write to is left alone");
  }
  request.refuse_read_only = false;
  Check(PublishFile(folder, request).verdict == PublishVerdict::kWritten && ModeOf(dir + "/t") == 0400, "it is replaced where that was not asked for");
}

// The temporary file and what was replaced are in another folder: nothing of it is ever beside the file.
void TestSide(const std::string& root) {
  const std::string dir = root + "/apart", away = root + "/side";
  mkdir(dir.c_str(), 0755);
  mkdir(away.c_str(), 0700);
  Folder folder = OpenOrDie(dir), side = OpenOrDie(away);
  const auto clean = [&] {
    for (const std::string& name : Names(dir)) unlink((dir + "/" + name).c_str());
    for (const std::string& name : Names(away)) unlink((away + "/" + name).c_str());
  };
  const auto request = [&] {
    clean();
    Write(dir + "/t", "old\n");
    chmod((dir + "/t").c_str(), 0640);
    PublishRequest made = Replace("t", "new\n", "old\n");
    made.back_up = true;
    made.backup_name = "t";
    return made;
  };
  using List = std::vector<std::string>;
  PublishRequest one = request();
  const unsigned long long inode = InodeOf(dir + "/t");
#if defined(__APPLE__)
  setxattr((dir + "/t").c_str(), "user.note", "n", 1, 0, 0);
#endif
  one.before_publish = [&](const std::string& temp) {
    Check(Names(dir) == List({"t"}) && Names(away) == List({temp}), "side: the new file is made there");
    return true;
  };
  PublishResult result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kWritten && result.backed_up && Read(dir + "/t") == "new\n" && ModeOf(dir + "/t") == 0640 && Names(dir) == List({"t"}), "side: written, with the old mode");
  Check(InodeOf(away + "/t") == inode && Read(away + "/t") == "old\n" && Names(away) == List({"t"}), "side: the old file is there, the very one");
#if defined(__APPLE__)
  char note = 0;
  Check(result.attributes_copied && getxattr((dir + "/t").c_str(), "user.note", &note, 1, 0, 0) == 1 && note == 'n', "side: with its attributes");
#endif
  one = request();
  one.before_publish = [&](const std::string&) {
    Write(dir + "/t", "saved\n");
    return true;
  };
  result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/t") == "saved\n" && Names(dir) == List({"t"}) && Names(away).empty(), "side: a save at the last moment is put back");
  // The same for a caller that wants the new file kept, for it had the name for a moment.
  one = request();
  one.keep_withdrawn = true;
  unsigned long long made = 0;
  one.before_publish = [&](const std::string& temp) {
    made = InodeOf(away + "/" + temp);
    Write(dir + "/t", "saved\n");
    return true;
  };
  result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && result.withdrawn && !result.done_anyway && Read(dir + "/t") == "saved\n" && Names(away) == List({result.leftover}) && InodeOf(away + "/" + result.leftover) == made,
        "side: the new file is kept when the exchange is taken back");
  one.before_publish = [](const std::string&) { return false; };
  unlink((away + "/" + result.leftover).c_str());
  Write(dir + "/t", "old\n");
  result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kFailed && !result.withdrawn && Names(away).empty(), "side: one that never had the name goes");
  one = request();
  one.expect_absent = true;
  one.expects = nullptr;
  result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/t") == "old\n" && Names(away).empty(), "side: a file that is there is not replaced by a new one");
  one.before_rename = [&](const std::string&) { return unlink((dir + "/t").c_str()) == 0 || true; };
  unlink((dir + "/t").c_str());
  one.before_publish = [&](const std::string&) {
    Write(dir + "/t", "appeared\n");
    return true;
  };
  result = PublishFile(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && Read(dir + "/t") == "appeared\n" && Names(away).empty(), "side: nor one that appears at the last moment");
  one = request();
  one.exchange = false;
  Check(PublishFile(folder, one, side).verdict == PublishVerdict::kFailed && Read(dir + "/t") == "old\n" && Names(away).empty(), "side: only with an exchange");

  // Taking a file away.
  one = request();
  const unsigned long long gone = InodeOf(dir + "/t");
  result = TakeFileAway(folder, one, side);
  Check(result.verdict == PublishVerdict::kWritten && Names(dir).empty() && InodeOf(away + "/t") == gone, "away: the very file");
  result = TakeFileAway(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && InodeOf(away + "/t") == gone, "away: one that is gone already");
  one = request();
  Write(away + "/t", "older\n");
  result = TakeFileAway(folder, one, side);
  Check(result.verdict == PublishVerdict::kBackupExists && Read(dir + "/t") == "old\n" && Read(away + "/t") == "older\n", "away: never over another");
  one = request();
  one.refuse_read_only = true;
  chmod((dir + "/t").c_str(), 0444);
  Check(TakeFileAway(folder, one, side).why == PublishWhy::kReadOnly && Names(dir) == List({"t"}), "away: a read-only file stays");
  one = request();
  one.before_publish = [&](const std::string&) {
    Write(dir + "/t", "saved\n");
    return true;
  };
  result = TakeFileAway(folder, one, side);
  Check(result.verdict == PublishVerdict::kChanged && !result.done_anyway && Read(dir + "/t") == "saved\n" && Names(away).empty(), "away: a save at the last moment is put back");
  one = request();
  one.before_publish = [&](const std::string&) {
    unlink((dir + "/t").c_str());
    return symlink("elsewhere", (dir + "/t").c_str()) == 0;
  };
  result = TakeFileAway(folder, one, side);
  struct stat info;
  Check(result.verdict == PublishVerdict::kChanged && lstat((dir + "/t").c_str(), &info) == 0 && S_ISLNK(info.st_mode) && Names(away).empty(), "away: and a link that took its place");

  if (!FaultsAvailable()) return;
  // The folder of the old file cannot be flushed: everything is as it was.
  for (const bool remove : {false, true}) {
    one = request();
    const unsigned long long before = InodeOf(dir + "/t");
    const FaultHook hook = [&](const std::string& what, const std::string& path) { return what == "fsync" && path == away ? EIO : 0; };
    const ScopedFaults faults(&hook);
    result = remove ? TakeFileAway(folder, one, side) : PublishFile(folder, one, side);
    Check(result.verdict == PublishVerdict::kFailed && result.error == EIO && !result.done_anyway && InodeOf(dir + "/t") == before && Read(dir + "/t") == "old\n" && Names(dir) == List({"t"}) && Names(away).empty(),
          std::string("side: a backup that is not certain is no backup, and all is put back") + (remove ? ", away" : ""));
  }
  // It changed at the last moment, was moved, and somebody saved a new one before it came back: the new one has the name, and the other is named.
  one = request();
  one.before_publish = [&](const std::string&) {
    Write(dir + "/t", "saved\n");
    return true;
  };
  bool once = false;
  const FaultHook hook = [&](const std::string& what, const std::string& path) {
    if (what == "read" && path == away + "/t" && !once) {
      once = true;
      Write(dir + "/t", "newest\n");
    }
    return 0;
  };
  const ScopedFaults faults(&hook);
  result = TakeFileAway(folder, one, side);
  Check(once && result.verdict == PublishVerdict::kChanged && !result.done_anyway && result.leftover == "t" && Read(dir + "/t") == "newest\n" && Read(away + "/t") == "saved\n", "away: it is never put back over another");
}

void TestFailures(const std::string& root) {
  if (!FaultsAvailable()) return;
  const std::string dir = root + "/failures";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/t.css", "old\n");

  for (const char* op : {"open", "write", "chmod", "fsync", "exchange"}) {
    FaultHook hook = [op](const std::string& what, const std::string& path) { return (what == op && path.find(".crescent-tmp-") != std::string::npos) || 0 ? EIO : 0; };
    ScopedFaults faults(&hook);
    PublishResult result = PublishFile(folder, Replace("t.css", "new\n", "old\n"));
    Check(result.verdict == PublishVerdict::kFailed && result.error == EIO, std::string("a failed ") + op + " is a failure");
    Check(Read(dir + "/t.css") == "old\n", std::string("the old file is as it was after a failed ") + op);
    Check(Names(dir) == std::vector<std::string>{"t.css"}, std::string("and no temporary file after a failed ") + op);
  }

  // An exchange that is said to have failed and was made (a file system over a network can say so), with a save just before it: the save is under the temporary name, and stays.
  for (const bool gone : {false, true}) {
    Write(dir + "/m.css", "old\n");
    std::string temp;
    FaultHook hook = [&](const std::string& what, const std::string& path) {
      if (what != "exchange") return 0;
      temp = path;
      Write(dir + "/m.css", "saved\n");
      rename((dir + "/m.css").c_str(), (dir + "/m.away").c_str());
      rename(path.c_str(), (dir + "/m.css").c_str());
      rename((dir + "/m.away").c_str(), path.c_str());
      return gone ? ENOENT : EIO;
    };
    PublishResult result;
    {
      ScopedFaults faults(&hook);
      result = PublishFile(folder, Replace("m.css", "new\n", "old\n"));
    }
    Check(result.verdict == (gone ? PublishVerdict::kChanged : PublishVerdict::kFailed) && Read(temp) == "saved\n", "what is under the temporary name after a failed exchange is not removed when it is not the new file");
    Check(result.cleanup_failed && !result.leftover.empty() && dir + "/" + result.leftover == temp && result.detail.find(result.leftover) != std::string::npos, "and it is named");
    unlink(temp.c_str());
    unlink((dir + "/m.css").c_str());
  }
  // The same where the second look says that the file changed.
  {
    std::string temp;
    PublishRequest request = Replace("t.css", "new\n", "old\n");
    request.before_rename = [&](const std::string& name) {
      temp = name;
      Write(dir + "/other", "somebody's\n");
      rename((dir + "/other").c_str(), (dir + "/" + name).c_str());
      Write(dir + "/t.css", "edited\n");
      return true;
    };
    const PublishResult result = PublishFile(folder, request);
    Check(result.verdict == PublishVerdict::kChanged && result.leftover == temp && Read(dir + "/" + temp) == "somebody's\n", "another file that took the temporary name is not removed");
    unlink((dir + "/" + temp).c_str());
    Write(dir + "/t.css", "old\n");
  }

  // How far the flush of the new file goes is the caller's to say.
  for (const bool to_drive : {false, true}) {
    int full = 0, usual = 0;
    FaultHook hook = [&](const std::string& what, const std::string&) {
      full += what == "fullfsync";
      usual += what == "fsync";
      return what == "fullfsync" ? ENOTSUP : 0;  // a file system that does not know it: a usual flush does
    };
    ScopedFaults faults(&hook);
    PublishRequest request = Replace("t.css", "old\n", "old\n");
    request.flush_to_drive = to_drive;
    Check(PublishFile(folder, request).verdict == PublishVerdict::kWritten && usual == 1, "the new file is flushed");
#if defined(__APPLE__)
    Check(full == (to_drive ? 1 : 0), "past the drive's own cache only where that is asked for");
    Check(folder.Flush() == 0 && full == (to_drive ? 2 : 1), "and a folder always");
#endif
  }
#if defined(__APPLE__)
  {
    FaultHook hook = [](const std::string& what, const std::string&) { return what == "fullfsync" ? EIO : 0; };
    ScopedFaults faults(&hook);
    PublishRequest request = Replace("t.css", "new\n", "old\n");
    request.flush_to_drive = true;
    Check(PublishFile(folder, request).error == EIO && Read(dir + "/t.css") == "old\n" && folder.Flush() == EIO, "an error of it is an error");
  }
#endif

  // A failed exchange with a backup asked for: nothing is left, nothing is kept.
  {
    FaultHook hook = [](const std::string& what, const std::string&) { return what == "exchange" ? EIO : 0; };
    ScopedFaults faults(&hook);
    PublishRequest request = Replace("t.css", "new\n", "old\n");
    request.back_up = true;
    request.backup_name = "t.css.crescent-bak";
    const PublishResult result = PublishFile(folder, request);
    Check(result.verdict == PublishVerdict::kFailed && Names(dir) == std::vector<std::string>{"t.css"}, "an exchange that fails with a backup asked for leaves no backup");
  }
  // Crescent's own file: a failed rename.
  {
    FaultHook hook = [](const std::string& what, const std::string&) { return what == "rename" ? EIO : 0; };
    ScopedFaults faults(&hook);
    PublishRequest request = Replace("t.css", "new\n", "old\n");
    request.exchange = false;
    const PublishResult result = PublishFile(folder, request);
    Check(result.verdict == PublishVerdict::kFailed && Read(dir + "/t.css") == "old\n" && Names(dir) == std::vector<std::string>{"t.css"}, "a failed rename of a file of Crescent's own leaves it as it was, with no temporary file");
  }
  // The old file cannot be removed after the exchange: the write stands, and the leftover is named.
  {
    FaultHook hook = [](const std::string& what, const std::string& path) { return what == "unlink" && path.find(".crescent-tmp-") != std::string::npos ? EIO : 0; };
    ScopedFaults faults(&hook);
    const PublishResult result = PublishFile(folder, Replace("t.css", "new\n", "old\n"));
    Check(result.verdict == PublishVerdict::kWritten && result.cleanup_failed && Read(dir + "/t.css") == "new\n", "an old file that cannot be removed is a clean-up failure: the new file stands");
    Check(!result.leftover.empty() && Read(dir + "/" + result.leftover) == "old\n", "and the result names the leftover, which holds the old bytes");
    folder.Unlink(result.leftover);
  }
}

void TestIdentity(const std::string& root) {
  const std::string dir = root + "/identity";
  mkdir(dir.c_str(), 0755);
  mkdir((dir + "/real").c_str(), 0755);
  mkdir((dir + "/real/deep").c_str(), 0755);
  symlink("real", (dir + "/alias").c_str());
  OpenResult result;
  Folder by_name = Folder::Open(dir + "/real/deep", &result);
  Folder by_link = Folder::Open(dir + "/alias/deep", &result);
  std::vector<Identity> first, second;
  Check(by_name.ok() && by_link.ok() && by_name.Lineage(&first) && by_link.Lineage(&second), "the lineage of a folder is read");
  Check(first == second && first.size() >= 3, "a folder reached through a link has the lineage of the real one");
  Identity self, parent, real_dir;
  Check(IdentityOf(dir + "/real/deep", &self) && first.front() == self, "it starts with the folder itself");
  Check(IdentityOf(dir + "/real", &real_dir) && first.size() > 1 && first[1] == real_dir, "then its parent");
  Check(IdentityOf(dir + "/alias", &parent) && parent == real_dir, "a link and what it leads to have one identity");
  Check(!IdentityOf(dir + "/nope", &parent), "a path that is not there has none");
  // The root of the volume.
  OpenResult open_result;
  Folder root_folder = Folder::Open("/", &open_result);
  std::vector<Identity> top;
  Check(root_folder.ok() && root_folder.Lineage(&top) && top.size() == 1, "the root is its own parent and ends the chain");
}

void TestAttributes(const std::string& root) {
#if defined(__APPLE__)
  const std::string dir = root + "/attributes";
  mkdir(dir.c_str(), 0755);
  Folder folder = OpenOrDie(dir);
  Write(dir + "/t.css", "old\n");
  Check(setxattr((dir + "/t.css").c_str(), "com.crescent.test", "tag", 3, 0, 0) == 0, "an attribute is set on the old file");
  const PublishResult result = PublishFile(folder, Replace("t.css", "new\n", "old\n"));
  char value[8] = {};
  const ssize_t got = getxattr((dir + "/t.css").c_str(), "com.crescent.test", value, sizeof(value), 0, 0);
  Check(result.verdict == PublishVerdict::kWritten && result.attributes_copied && got == 3, "the new file has the old file's extended attributes");
#else
  (void)root;
#endif
}

}  // namespace

int main() {
  const char* tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/crescent-publish-test-XXXXXX";
  const char* made = mkdtemp(pattern.data());
  if (!made) return 2;
  const std::string root(made);
  // On macOS and the BSDs a new file has the group of its folder. In a folder of a group that is not this user's (/tmp is wheel's) nobody but root can set a file's setgid bit.
  if (chown(root.c_str(), static_cast<uid_t>(-1), getegid()) != 0) std::fprintf(stderr, "note: the test folder keeps its group\n");
  {
    // A file system that cannot exchange two files (some overlay and network ones) cannot run these tests; say so rather than pass without checking.
    mkdir((root + "/probe").c_str(), 0755);
    Folder probe = OpenOrDie(root + "/probe");
    Write(root + "/probe/p", "a\n");
    if (PublishFile(probe, Replace("p", "b\n", "a\n")).verdict == PublishVerdict::kNoExchange) {
      std::printf("publish_test: skipped, this file system cannot exchange two files\n");
      return 0;
    }
  }
  TestWrites(root);
  TestRaces(root);
  TestRefusals(root);
  TestBackup(root);
  TestExchange(root);
  TestFailures(root);
  TestByLink(root);
  TestKeepDisplaced(root);
  TestReadOnly(root);
  TestSide(root);
  TestIdentity(root);
  TestAttributes(root);
  if (std::system(("rm -rf '" + root + "'").c_str()) != 0) std::fprintf(stderr, "the test folder %s was not removed\n", root.c_str());
  std::printf("publish_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
