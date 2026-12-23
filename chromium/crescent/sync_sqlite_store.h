// Copyright 2026 Crescent Authors. MIT License.
// The sync core's transactional key-value store (crescent_store, native/core/sync/crescent_sync.h) on Chromium's SQLite: one table of (space, key, value), a
// transaction the core opens and commits, WAL with a full sync at commit so a command the core acknowledged survives a crash or power loss, and one process at a
// time (exclusive locking: a second browser on the same file fails to open instead of writing next to the first).
//
// Not thread-safe: the owner calls it from one thread at a time. It keeps no sequence of its own, so it can be opened on one thread and used on another.
#ifndef CRESCENT_SYNC_SQLITE_STORE_H_
#define CRESCENT_SYNC_SQLITE_STORE_H_

#include "base/files/file_path.h"
#include "base/memory/raw_ptr_exclusion.h"
#include <native/core/sync/crescent_sync.h>

struct sqlite3;
struct sqlite3_stmt;

namespace crescent {

class SyncSqliteStore {
 public:
  SyncSqliteStore();
  SyncSqliteStore(const SyncSqliteStore&) = delete;
  SyncSqliteStore& operator=(const SyncSqliteStore&) = delete;
  ~SyncSqliteStore();

  // Opens (creating) the database file with owner-only permissions, or a private in-memory database when `path` is empty. False: unusable (another process
  // holds it, the file is not a database, the disk refuses); table() must not be handed to the core then.
  bool Open(const base::FilePath& path) { return Open(path, Access::kCreate); }
  // For a store that is judged before it is used (crescent/secrets_store.cc). Neither of the other two makes a file or a table, or changes the journal mode.
  enum class Access {
    kCreate,    // what Open(path) does
    kExisting,  // read and write a file that is there. What a crash left in a log or a journal beside it is folded in, as by any opening
    // Look at the file alone: no byte of it changes, nothing is made beside it, and no lock is taken. A log or a journal beside it is not read, so the caller makes sure that
    // there is none, and that nothing writes meanwhile.
    kReadOnly,
  };
  bool Open(const base::FilePath& path, Access access);
  // There is no table in it: it was made, and its first write never ended. False also when that cannot be read.
  bool IsEmpty();
  void Close();
  bool is_open() const { return db_ != nullptr; }
  // Folds the write-ahead log into the database and truncates it (PRAGMA wal_checkpoint(TRUNCATE)): after a purge, so that what it removed is not left in the log. Not inside a transaction.
  // False when the log could not be truncated (a reader holds it, or the store is not open).
  bool TruncateLog();

  // Valid for the life of this object; the core keeps the pointer.
  const crescent_store* table() const { return &table_; }

 private:
  struct Callbacks;
  bool Exec(const char* sql);
  sqlite3_stmt* Prepare(sqlite3_stmt** slot, const char* sql);
  void Finalize();

  // Handles owned by SQLite, not by Chromium's allocator.
  RAW_PTR_EXCLUSION sqlite3* db_ = nullptr;
  bool in_transaction_ = false;
  RAW_PTR_EXCLUSION sqlite3_stmt* put_ = nullptr;
  RAW_PTR_EXCLUSION sqlite3_stmt* get_ = nullptr;
  RAW_PTR_EXCLUSION sqlite3_stmt* del_ = nullptr;
  crescent_store table_;
};

}  // namespace crescent

#endif  // CRESCENT_SYNC_SQLITE_STORE_H_
