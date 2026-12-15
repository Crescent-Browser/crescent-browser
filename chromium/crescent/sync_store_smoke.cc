// Copyright 2026 Crescent Authors. MIT License.
// SyncSqliteStore against what crescent_store promises (native/core/sync/crescent_sync.h) and what the in-memory store does: transactions, binary keys, empty
// values, ordered prefix scans, a stopped scan, durability across a crash, one process at a time, owner-only files. Synthetic data in a temporary directory.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/compiler_specific.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "crescent/sync_sqlite_store.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

const uint8_t* B(const std::string& s) {
  return reinterpret_cast<const uint8_t*>(s.data());
}

int Put(const crescent_store* t, const char* space, const std::string& key, const std::string& value) {
  return t->put(t->user, space, B(key), key.size(), B(value), value.size());
}

// "" when absent; ok is false when the call itself failed.
std::string Get(const crescent_store* t, const char* space, const std::string& key, bool* present = nullptr, int* rv = nullptr) {
  crescent_buffer out = {};
  const int r = t->get(t->user, space, B(key), key.size(), &out);
  if (rv) {
    *rv = r;
  }
  if (present) {
    *present = out.data != nullptr;
  }
  std::string text = out.data ? std::string(reinterpret_cast<const char*>(out.data), out.size) : std::string();
  if (out.data) {
    Check(UNSAFE_BUFFERS(out.data[out.size]) == 0, "get: the copy ends with a NUL");  // the one byte past the size is part of the allocation
    free(out.data);
  }
  return text;
}

struct Seen {
  std::vector<std::pair<std::string, std::string>> rows;
  size_t stop_after = SIZE_MAX;
};
int Collect(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
  Seen* seen = static_cast<Seen*>(ctx);
  seen->rows.emplace_back(std::string(reinterpret_cast<const char*>(key), key_len), std::string(reinterpret_cast<const char*>(value), value_len));
  return seen->rows.size() >= seen->stop_after ? 1 : 0;
}
std::vector<std::pair<std::string, std::string>> Scan(const crescent_store* t, const char* space, const std::string& prefix, int* rv = nullptr) {
  Seen seen;
  const int r = t->scan(t->user, space, B(prefix), prefix.size(), &Collect, &seen);
  if (rv) {
    *rv = r;
  }
  return seen.rows;
}

bool InTx(const crescent_store* t, const std::vector<std::pair<std::string, std::string>>& rows, const char* space = "s") {
  if (t->begin(t->user) != 0) {
    return false;
  }
  for (const auto& row : rows) {
    if (Put(t, space, row.first, row.second) != 0) {
      t->rollback(t->user);
      return false;
    }
  }
  return t->commit(t->user) == 0;
}

void Transactions() {
  crescent::SyncSqliteStore store;
  Check(store.Open(base::FilePath()), "an in-memory store opens");
  const crescent_store* t = store.table();
  Check(t->struct_size == sizeof(crescent_store) && t->begin && t->commit && t->rollback && t->put && t->get && t->del && t->scan, "the table is complete");

  Check(Put(t, "s", "a", "1") != 0, "a put outside a transaction is refused");
  Check(t->del(t->user, "s", B("a"), 1) != 0, "a delete outside a transaction is refused");
  Check(t->commit(t->user) != 0, "a commit without a begin is refused");
  Check(t->rollback(t->user) == 0, "a rollback without a begin is harmless");
  Check(t->begin(t->user) == 0 && t->begin(t->user) != 0, "a second begin inside a transaction is refused");
  Check(Put(t, "s", "a", "1") == 0, "put in a transaction");
  Check(Get(t, "s", "a") == "1", "a transaction reads its own write");
  Check(t->rollback(t->user) == 0, "rollback");
  bool present = true;
  Get(t, "s", "a", &present);
  Check(!present, "a rolled back write is gone");

  Check(InTx(t, {{"a", "1"}, {"b", "2"}}), "commit");
  Check(Get(t, "s", "a") == "1" && Get(t, "s", "b") == "2", "a committed write is read outside a transaction");
  Check(t->begin(t->user) == 0 && t->del(t->user, "s", B("a"), 1) == 0 && t->commit(t->user) == 0, "delete");
  Get(t, "s", "a", &present);
  Check(!present, "a deleted key is absent");
  Check(t->begin(t->user) == 0 && t->del(t->user, "s", B("never"), 5) == 0 && t->commit(t->user) == 0, "deleting an absent key is not an error");

  Check(InTx(t, {{"b", "replaced"}}), "overwrite");
  Check(Get(t, "s", "b") == "replaced" && Scan(t, "s", "").size() == 1, "a put on an existing key replaces it");
  Check(Get(t, "other", "b").empty(), "spaces are separate");
  Check(InTx(t, {{"b", "elsewhere"}}, "other") && Get(t, "other", "b") == "elsewhere" && Get(t, "s", "b") == "replaced", "the same key in two spaces");
}

void BytesAndEmpties() {
  crescent::SyncSqliteStore store;
  Check(store.Open(base::FilePath()), "open");
  const crescent_store* t = store.table();
  const std::string nul_key("a\0b", 3), high_key("\xff\xfe", 2), nul_value("v\0w\0", 4);
  Check(InTx(t, {{nul_key, nul_value}, {high_key, "high"}, {"", "empty key"}, {"empty", ""}}), "binary keys, an empty key and an empty value");
  Check(Get(t, "s", nul_key) == nul_value, "a key and a value with NUL bytes round trip");
  Check(Get(t, "s", high_key) == "high", "a key of high bytes");
  Check(Get(t, "s", "") == "empty key", "the empty key");
  bool present = false;
  int rv = -1;
  Check(Get(t, "s", "empty", &present, &rv).empty() && present && rv == 0, "an empty value is present (data not null), as in the in-memory store");
  Get(t, "s", "missing", &present, &rv);
  Check(!present && rv == 0, "an absent key: data null, and not an error");
  crescent_buffer out = {};
  Check(t->get(t->user, "s", B("empty"), 5, &out) == 0 && out.data && out.size == 0, "an empty value has size 0");
  free(out.data);
}

void Scans() {
  crescent::SyncSqliteStore store;
  Check(store.Open(base::FilePath()), "open");
  const crescent_store* t = store.table();
  Check(InTx(t, {{"ab", "1"}, {"aa", "2"}, {"b", "3"}, {"a", "4"}, {"ac", "5"}, {"\xff\xff", "x"}, {"\xff\xfe", "y"}, {"\xff", "z"}, {"\xfe", "w"}}), "seed");
  auto keys = [](const std::vector<std::pair<std::string, std::string>>& rows) {
    std::string out;
    for (const auto& row : rows) {
      out += row.first + "|";
    }
    return out;
  };
  Check(keys(Scan(t, "s", "a")) == "a|aa|ab|ac|", "a prefix scan is ascending and inclusive of the prefix itself");
  Check(keys(Scan(t, "s", "aa")) == "aa|", "a longer prefix");
  Check(keys(Scan(t, "s", "c")).empty(), "a prefix nothing has");
  Check(Scan(t, "s", "").size() == 9, "the empty prefix is every key");
  Check(keys(Scan(t, "s", "\xff")) == "\xff|\xff\xfe|\xff\xff|", "a prefix of 0xFF bytes has no successor to bound the range: still exact");
  Check(keys(Scan(t, "s", "\xff\xff")) == "\xff\xff|", "a prefix ending in 0xFF");
  Check(keys(Scan(t, "s", "\xfe")) == "\xfe|", "the prefix before 0xFF does not take its neighbours");
  Check(Scan(t, "nowhere", "").empty(), "an unknown space is empty");
  Check(Scan(t, "s", "a")[1].second == "2", "values come with their keys");

  Seen seen;
  seen.stop_after = 2;
  const int rv = t->scan(t->user, "s", B("a"), 1, &Collect, &seen);
  Check(rv != 0 && seen.rows.size() == 2, "a visitor that says stop stops the scan and the scan reports it");

  // 3000 keys, in order, with the numeric keys the core uses.
  std::vector<std::pair<std::string, std::string>> many;
  for (int i = 3000; i > 0; --i) {
    char key[17];
    snprintf(key, sizeof key, "%016x", i);
    many.emplace_back(key, std::to_string(i));
  }
  Check(InTx(t, many, "many"), "3000 writes in one transaction");
  const auto all = Scan(t, "many", "");
  bool ordered = all.size() == 3000;
  for (size_t i = 1; i < all.size(); ++i) {
    ordered = ordered && all[i - 1].first < all[i].first;
  }
  Check(ordered && all.front().second == "1" && all.back().second == "3000", "3000 keys come back in key order");
}

void LargeValue() {
  crescent::SyncSqliteStore store;
  Check(store.Open(base::FilePath()), "open");
  const crescent_store* t = store.table();
  std::string big(20 * 1024 * 1024, 'x');
  big[12345] = '\0';
  big.back() = 'z';
  Check(InTx(t, {{"snapshot", big}}), "a 20 MiB value (a snapshot is up to 24 MiB)");
  Check(Get(t, "s", "snapshot") == big, "and it reads back byte for byte");
}

void FilesAndReopen() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "temp dir");
  const base::FilePath path = dir.GetPath().AppendASCII("hub.sqlite");
  {
    crescent::SyncSqliteStore store;
    Check(store.Open(path), "open a file");
    Check(InTx(store.table(), {{"k", "committed"}}), "write");
    Check(store.table()->begin(store.table()->user) == 0 && Put(store.table(), "s", "k", "never committed") == 0, "an open transaction at close");
    // the store goes out of scope here with the transaction open: it must be rolled back, not committed
  }
  {
    crescent::SyncSqliteStore store;
    Check(store.Open(path), "reopen");
    Check(Get(store.table(), "s", "k") == "committed", "what was committed survives a reopen, and what was not does not");
    int mode = 0;
    base::GetPosixFilePermissions(path, &mode);
    Check(mode == (base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER), "the database file is owner-only");
    base::FilePath wal(path.value() + "-wal");
    if (base::PathExists(wal)) {
      base::GetPosixFilePermissions(wal, &mode);
      Check(mode == (base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER), "and so is its journal");
    }
  }
}

// A crash is a process that ends without closing anything. The child commits one transaction, begins another, and is gone; the parent opens the file after.
void Crash(const base::FilePath& path) {
  const pid_t child = fork();
  if (child == 0) {
    crescent::SyncSqliteStore* store = new crescent::SyncSqliteStore();
    if (!store->Open(path) || !InTx(store->table(), {{"durable", "yes"}})) {
      _exit(10);
    }
    if (store->table()->begin(store->table()->user) != 0 || Put(store->table(), "s", "torn", "no") != 0) {
      _exit(11);
    }
    _exit(0);  // no destructors, no close, no commit: as a kill or a power cut leaves it
  }
  int status = 0;
  waitpid(child, &status, 0);
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the child ran");
  crescent::SyncSqliteStore store;
  Check(store.Open(path), "the file opens after the crash");
  Check(Get(store.table(), "s", "durable") == "yes", "a committed transaction survives the crash");
  bool present = true;
  Get(store.table(), "s", "torn", &present);
  Check(!present, "an uncommitted one does not");
}

int TryOpen(const std::string& binary, const base::FilePath& path) {
  const std::string command = "'" + binary + "' --try-open='" + path.value() + "' >/dev/null 2>&1";
  const int status = system(command.c_str());
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void OneProcessAtATime(const std::string& binary) {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "temp dir");
  const base::FilePath path = dir.GetPath().AppendASCII("locked.sqlite");
  {
    crescent::SyncSqliteStore first;
    Check(first.Open(path), "the first opens");
    crescent::SyncSqliteStore second;
    Check(!second.Open(path), "a second connection in the process is refused");
    const int other = TryOpen(binary, path);
    Check(other == 3, "another process is refused while the first holds the file (exit " + std::to_string(other) + ")");
    Check(InTx(first.table(), {{"k", "v"}}), "and the first is unharmed");
  }
  Check(TryOpen(binary, path) == 0, "once the first has closed, another process opens it");
  Crash(path);
}

void RefusesWhatIsNotADatabase() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "temp dir");
  const base::FilePath garbage = dir.GetPath().AppendASCII("garbage.sqlite");
  Check(base::WriteFile(garbage, std::string(8192, 'q')), "write a file that is not a database");
  crescent::SyncSqliteStore store;
  Check(!store.Open(garbage) && !store.is_open(), "a file that is not a database is refused");
  Check(!store.Open(dir.GetPath()), "a directory is refused");
  Check(!store.Open(dir.GetPath().AppendASCII("no/such/dir/x.sqlite")), "a path in a directory that does not exist is refused");
  Check(store.table()->begin(store.table()->user) != 0 && Put(store.table(), "s", "a", "b") != 0, "a store that did not open refuses every call");
  int rv = 0;
  Scan(store.table(), "s", "", &rv);
  Check(rv != 0, "including a scan");
  Check(store.Open(dir.GetPath().AppendASCII("fine.sqlite")) && store.is_open(), "and can be opened properly afterwards");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch("try-open")) {  // a second process, for the one-process-at-a-time check
    crescent::SyncSqliteStore store;
    return store.Open(command_line->GetSwitchValuePath("try-open")) ? 0 : 3;
  }
  Transactions();
  BytesAndEmpties();
  Scans();
  LargeValue();
  FilesAndReopen();
  OneProcessAtATime(command_line->GetProgram().value());
  RefusesWhatIsNotADatabase();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
