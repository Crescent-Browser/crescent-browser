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
  TestIdentity(root);
  TestAttributes(root);
  std::printf("publish_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
